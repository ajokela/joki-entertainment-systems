/*
 * JES Phase 0 Rev 0.5 — AP Memory APS6404L-3SQR-SN (8 MB QSPI PSRAM) Driver
 *
 * Uses RP2350B QMI CS1n (GPIO8) mapped to XIP M1 (0x11000000 cached / 0x15000000 uncached).
 * All QMI direct-mode transitions run from SRAM (__no_inline_not_in_flash_func) with
 * interrupts disabled so XIP flash fetches never collide with direct-mode register access.
 */

#include "jes_psram.h"
#include "jes_board_rev04.h"

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/xip_cache.h"

#include <string.h>

static void __no_inline_not_in_flash_func(qmi_direct_wait_idle)(void) {
    while ((qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) != 0u) {
        tight_loop_contents();
    }
}

static uint8_t __no_inline_not_in_flash_func(qmi_direct_xfer_byte)(uint8_t tx) {
    qmi_hw->direct_tx = tx;
    qmi_direct_wait_idle();
    return (uint8_t)(qmi_hw->direct_rx & 0xFFu);
}

static void __no_inline_not_in_flash_func(aps6404l_probe_and_configure)(
    uint32_t clk_sys_hz,
    uint8_t *out_mfid,
    uint8_t *out_kgd
) {
    /* Ensure any in-flight QMI XIP fetches complete before entering direct mode */
    qmi_direct_wait_idle();

    /* Direct mode at conservative slow clock (~4 MHz @ 120 MHz sys) for SPI ID probe */
    qmi_hw->direct_csr = (30u << QMI_DIRECT_CSR_CLKDIV_LSB) | QMI_DIRECT_CSR_EN_BITS;
    qmi_direct_wait_idle();

    /* 1. Exit QPI mode (0xF5) in case of warm reset while PSRAM was already in QPI */
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    qmi_hw->direct_tx = QMI_DIRECT_TX_OE_BITS |
                        (2u << QMI_DIRECT_TX_IWIDTH_LSB) | /* Quad width */
                        0xF5u;
    qmi_direct_wait_idle();
    (void)qmi_hw->direct_rx;
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    qmi_direct_wait_idle();
    busy_wait_at_least_cycles(32u); /* >= 250 ns t_CPH between 0xF5 and 0x66 */

    /* 2. Reset Enable (0x66) + Reset (0x99) in 1-bit SPI mode */
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    (void)qmi_direct_xfer_byte(0x66u);
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    qmi_direct_wait_idle();
    busy_wait_at_least_cycles(32u); /* >= 250 ns t_CPH between 0x66 and 0x99 */

    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    (void)qmi_direct_xfer_byte(0x99u);
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    qmi_direct_wait_idle();

    /* AP Memory APS6404L-3SQR-SN datasheet t_RST: wait >= 150 us (> 100 us reset recovery)
     * before asserting CS1n for 0x9F Read ID! Use inline SRAM cycle loop (NEVER call Flash
     * functions while QMI_DIRECT_CSR_EN_BITS is active!). */
    uint32_t rst_wait_cycles = (clk_sys_hz / 6666u) + 64u;
    busy_wait_at_least_cycles(rst_wait_cycles);

    /* 3. Read ID (0x9F + 3 dummy address bytes -> MFID, KGD) */
    qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    (void)qmi_direct_xfer_byte(0x9Fu);
    (void)qmi_direct_xfer_byte(0x00u);
    (void)qmi_direct_xfer_byte(0x00u);
    (void)qmi_direct_xfer_byte(0x00u);
    uint8_t mfid = qmi_direct_xfer_byte(0x00u);
    uint8_t kgd  = qmi_direct_xfer_byte(0x00u);
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    qmi_direct_wait_idle();

    *out_mfid = mfid;
    *out_kgd  = kgd;

    if (mfid == 0x0Du && kgd == 0x5Du) {
        /* 4. Enter QPI Mode (0x35) */
        qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
        (void)qmi_direct_xfer_byte(0x35u);
        qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
        qmi_direct_wait_idle();

        /* 5. Configure QMI M1 Timing for APS6404L-3SQR-SN (133 MHz max, 1024B page, 8us tCEM):
         *    Target SCK <= 66 MHz -> clkdiv = ceil(clk_sys / 66 MHz), min 2 (60 MHz @ 120 MHz) */
        uint32_t clkdiv = (clk_sys_hz + 65999999u) / 66000000u;
        if (clkdiv < 2u) clkdiv = 2u;
        if (clkdiv > 255u) clkdiv = 255u;

        /* max_select in units of 64 clk_sys cycles: keep <= 6.5 us (< 8 us tCEM) */
        uint32_t max_sel = (uint32_t)(((uint64_t)clk_sys_hz * 65u) / (10000000ull * 64ull));
        if (max_sel < 1u) max_sel = 1u;
        if (max_sel > 63u) max_sel = 63u;

        /* min_deselect >= 50 ns (tCPH >= 18 ns on APS6404L; 50 ns gives ample margin) */
        uint32_t min_desel = (uint32_t)(((uint64_t)clk_sys_hz * 50u + 999999999ull) / 1000000000ull);
        if (min_desel < 2u) min_desel = 2u;
        if (min_desel > 31u) min_desel = 31u;

        uint32_t rxdelay = (clkdiv <= 2u) ? 2u : 1u;

        qmi_hw->m[1].timing =
            (1u << QMI_M1_TIMING_COOLDOWN_LSB) |
            (QMI_M1_TIMING_PAGEBREAK_VALUE_1024 << QMI_M1_TIMING_PAGEBREAK_LSB) |
            (1u << QMI_M1_TIMING_SELECT_SETUP_LSB) |
            (1u << QMI_M1_TIMING_SELECT_HOLD_LSB) |
            (max_sel << QMI_M1_TIMING_MAX_SELECT_LSB) |
            (min_desel << QMI_M1_TIMING_MIN_DESELECT_LSB) |
            (rxdelay << QMI_M1_TIMING_RXDELAY_LSB) |
            (clkdiv << QMI_M1_TIMING_CLKDIV_LSB);

        /* QPI Fast Read Quad (0xEB): 8-bit cmd (Q), 24-bit addr (Q), 6 wait cycles = 24 bits (Q), data (Q) */
        qmi_hw->m[1].rfmt =
            (QMI_M1_RFMT_PREFIX_WIDTH_VALUE_Q << QMI_M1_RFMT_PREFIX_WIDTH_LSB) |
            (QMI_M1_RFMT_ADDR_WIDTH_VALUE_Q   << QMI_M1_RFMT_ADDR_WIDTH_LSB)   |
            (QMI_M1_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M1_RFMT_SUFFIX_WIDTH_LSB) |
            (QMI_M1_RFMT_DUMMY_WIDTH_VALUE_Q  << QMI_M1_RFMT_DUMMY_WIDTH_LSB)  |
            (QMI_M1_RFMT_DATA_WIDTH_VALUE_Q   << QMI_M1_RFMT_DATA_WIDTH_LSB)   |
            (QMI_M1_RFMT_PREFIX_LEN_VALUE_8   << QMI_M1_RFMT_PREFIX_LEN_LSB)   |
            (QMI_M1_RFMT_DUMMY_LEN_VALUE_24   << QMI_M1_RFMT_DUMMY_LEN_LSB);
        qmi_hw->m[1].rcmd = (0xEBu << QMI_M1_RCMD_PREFIX_LSB);

        /* QPI Quad Write (0x38): 8-bit cmd (Q), 24-bit addr (Q), 0 dummy, data (Q) */
        qmi_hw->m[1].wfmt =
            (QMI_M1_WFMT_PREFIX_WIDTH_VALUE_Q << QMI_M1_WFMT_PREFIX_WIDTH_LSB) |
            (QMI_M1_WFMT_ADDR_WIDTH_VALUE_Q   << QMI_M1_WFMT_ADDR_WIDTH_LSB)   |
            (QMI_M1_WFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M1_WFMT_SUFFIX_WIDTH_LSB) |
            (QMI_M1_WFMT_DUMMY_WIDTH_VALUE_Q  << QMI_M1_WFMT_DUMMY_WIDTH_LSB)  |
            (QMI_M1_WFMT_DATA_WIDTH_VALUE_Q   << QMI_M1_WFMT_DATA_WIDTH_LSB)   |
            (QMI_M1_WFMT_PREFIX_LEN_VALUE_8   << QMI_M1_WFMT_PREFIX_LEN_LSB);
        qmi_hw->m[1].wcmd = (0x38u << QMI_M1_WCMD_PREFIX_LSB);

        /* Enable CPU/DMA writes to XIP M1 (0x11000000 / 0x15000000) */
        hw_set_bits(&xip_ctrl_hw->ctrl, XIP_CTRL_WRITABLE_M1_BITS);
    }

    /* Exit QMI direct mode back to normal XIP operation */
    qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_EN_BITS;
}

bool jes_psram_selftest(void) {
    /* Test across all 8 MB in 1 MB strides via uncached XIP alias so cache never masks errors */
    volatile uint32_t *base = (volatile uint32_t *)JES_PSRAM_UNCACHED_BASE;
    static const uint32_t k_offsets[] = {
        0x000000u, 0x0003FCu, 0x000400u, /* Straddle 1024-byte pagebreak boundary */
        0x100000u, 0x200000u, 0x400000u, 0x7FFFFCu
    };
    const size_t n = sizeof(k_offsets) / sizeof(k_offsets[0]);

    for (size_t i = 0; i < n; i++) {
        uint32_t idx = k_offsets[i] >> 2;
        uint32_t pat = 0xA55A0000u ^ (uint32_t)(i * 0x13579BDFu) ^ k_offsets[i];
        base[idx] = pat;
    }
    __asm__ volatile ("dsb" ::: "memory");
    for (size_t i = 0; i < n; i++) {
        uint32_t idx = k_offsets[i] >> 2;
        uint32_t pat = 0xA55A0000u ^ (uint32_t)(i * 0x13579BDFu) ^ k_offsets[i];
        if (base[idx] != pat) return false;
        base[idx] = 0u;
    }
    return true;
}

bool jes_psram_init(uint32_t clk_sys_hz, jes_psram_info_t *out_info) {
    jes_psram_info_t info;
    memset(&info, 0, sizeof(info));

    /* CRITICAL: Configure GPIO8 directly as hardware XIP_CS1 (never gpio_init) */
    gpio_set_function(JES_PIN_PSRAM_CS_N, GPIO_FUNC_XIP_CS1);

    uint32_t irq = save_and_disable_interrupts();
    xip_cache_clean_all();
    aps6404l_probe_and_configure(clk_sys_hz, &info.mfid, &info.kgd);
    xip_cache_invalidate_all();
    restore_interrupts(irq);

    info.present = (info.mfid == 0x0Du && info.kgd == 0x5Du);
    if (info.present) {
        info.size_bytes = JES_PSRAM_SIZE;
        info.memtest_ok = jes_psram_selftest();
    }

    if (out_info) *out_info = info;
    return info.present && info.memtest_ok;
}
