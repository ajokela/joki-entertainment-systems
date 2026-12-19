/*
 * End-to-End Console Firmware Verification Suite (Rev 0.4)
 *   1. MCP23S17 POR-safe initialization & strict break-before-make 65C02 <-> Z80 arbitration
 *   2. AP2171WG-7 J_ACC overcurrent detection & instant VBUS shutoff
 *   3. Full J_ACC USB-C Host Client <-> SMS/NES Cart Dock <-> jes_chipset.c ROM + SRAM integration
 */

#include "jes_board_rev04.h"
#include "jes_selftest.h"
#include "jacc_cart_bridge.h"
#include "jes_chipset.h"
#include "cpu_65c02.h"
#include "cpu_z80.h"
#include "dock_hw.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * 1. Mock MCP23S17 with Continuous Hardware Contention Monitor
 * ============================================================================ */
typedef struct {
    uint8_t regs[32];
    uint32_t olata_writes;
    uint32_t deadtime_us;
    bool inject_acc_fault;
} mock_mcp_t;

static void mock_mcp_spi(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    mock_mcp_t *m = (mock_mcp_t *)ctx;
    assert(len == 3u);
    if (tx[0] == MCP23S17_OP_WRITE) {
        uint8_t reg = tx[1], val = tx[2];
        m->regs[reg & 31u] = val;
        if (reg == MCP23S17_REG_OLATA) {
            m->olata_writes++;
            /* CRITICAL HARDWARE INVARIANT: W65C02S BE and Z80 BUSRQ_N NEVER both HIGH! */
            assert((val & (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N)) !=
                   (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N));
        }
    } else if (tx[0] == MCP23S17_OP_READ) {
        uint8_t reg = tx[1];
        if (reg == MCP23S17_REG_GPIOA) {
            uint8_t gpa = m->regs[MCP23S17_REG_OLATA] & 0x7Fu;
            if (!m->inject_acc_fault) gpa |= MCP_BIT_ACC_FAULT_N; /* Active-low ~FLG */
            rx[2] = gpa;
        } else {
            rx[2] = m->regs[reg & 31u];
        }
    }
}

static void mock_delay(uint32_t us, void *ctx) {
    mock_mcp_t *m = (mock_mcp_t *)ctx;
    m->deadtime_us += us;
}

static void test_mcp23s17_arbiter(void) {
    mock_mcp_t hw;
    memset(&hw, 0, sizeof(hw));
    jes_mcp23s17_t mcp;

    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    assert(hw.regs[MCP23S17_REG_IODIRA] == MCP_BIT_ACC_FAULT_N);
    assert(hw.regs[MCP23S17_REG_OLATA] == 0x00u);

    /* Alternate 65C02 <-> Z80 100 times (simulating Dual-CPU Co-Op scanlines) */
    jes_mcp_pulse_reset(&mcp, 5000u);
    assert(hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_CPU_RESB);
    for (int i = 0; i < 100; i++) {
        jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
        assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_BE_6502 | MCP_BIT_LED_6502)) ==
               (MCP_BIT_BE_6502 | MCP_BIT_LED_6502));
        jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
        assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80)) ==
               (MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80));
    }
    assert(hw.deadtime_us >= 5000u + 199u);

    /* Test J_ACC VBUS enable + AP2171WG-7 overcurrent auto-shutoff */
    jes_mcp_set_acc_vbus(&mcp, true);
    assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_ACC_VBUS_EN | MCP_BIT_LED_ACC)) ==
           (MCP_BIT_ACC_VBUS_EN | MCP_BIT_LED_ACC));
    assert(!jes_mcp_poll_acc_fault(&mcp));

    hw.inject_acc_fault = true;
    assert(jes_mcp_poll_acc_fault(&mcp));
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) == 0u);
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_LED_ACC) == 0u);

    printf("  [PASS] MCP23S17 arbiter: %u SPI OLATA writes, 0 dual-CPU overlaps, AP2171 fault cutoff OK.\n",
           hw.olata_writes);
}

/* ============================================================================
 * 2. In-Memory USB-C Pipe connecting Console J_ACC Client <-> Real SMS Dock
 * ============================================================================ */
typedef struct {
    jes_dock_proto_t dock;
    uint8_t req_buf[JES_DOCK_HEADER_LEN + JES_DOCK_MAX_PAYLOAD + JES_DOCK_CRC_LEN];
    size_t  req_len;
    uint8_t rsp_buf[JES_DOCK_HEADER_LEN + JES_DOCK_MAX_PAYLOAD + JES_DOCK_CRC_LEN];
    size_t  rsp_len;
    size_t  rsp_pos;
} pipe_ctx_t;

static size_t pipe_write(const uint8_t *data, size_t len, void *ctx) {
    pipe_ctx_t *p = (pipe_ctx_t *)ctx;
    memcpy(p->req_buf + p->req_len, data, len);
    p->req_len += len;
    if (p->req_len >= JES_DOCK_HEADER_LEN) {
        uint16_t plen = (uint16_t)p->req_buf[6] | ((uint16_t)p->req_buf[7] << 8);
        if (p->req_len == JES_DOCK_HEADER_LEN + plen + JES_DOCK_CRC_LEN) {
            p->rsp_len = jes_dock_proto_handle_frame(
                &p->dock, p->req_buf, p->req_len, p->rsp_buf, sizeof(p->rsp_buf));
            p->rsp_pos = 0;
            p->req_len = 0;
        }
    }
    return len;
}

static size_t pipe_read(uint8_t *dst, size_t len, uint32_t timeout_ms, void *ctx) {
    (void)timeout_ms;
    pipe_ctx_t *p = (pipe_ctx_t *)ctx;
    size_t avail = p->rsp_len - p->rsp_pos;
    if (len > avail) len = avail;
    memcpy(dst, p->rsp_buf + p->rsp_pos, len);
    p->rsp_pos += len;
    return len;
}

/* Minimal virtual SMS cartridge backed by real sdcard/roms/SMS Emerald Hill Runner.sms */
static uint8_t g_sms_rom[32768];
static uint8_t g_sms_sram[8192];
static uint8_t g_sms_ram_ctrl = 0;
static bool    g_sms_pwr = false;

static jes_dock_type_t s_type(void) { return JES_DOCK_TYPE_SMS_50PIN; }
static void s_init(void) {}
static bool s_pwr(bool e) { g_sms_pwr = e; return true; }
static bool s_ispwr(void) { return g_sms_pwr; }
static bool s_flt(void) { return false; }
static bool s_btn(void) { return false; }
static void s_leds(bool a, bool e) { (void)a; (void)e; }
static void s_dly(uint32_t u) { (void)u; }
static void s_rst(void) { g_sms_ram_ctrl = 0; }
static uint8_t s_sense(void) { return 0x0Eu; }
static uint8_t s_rd(uint16_t a) {
    if (a >= 0x8000u && a < 0xC000u && (g_sms_ram_ctrl & 0x08u)) return g_sms_sram[a & 0x1FFFu];
    return g_sms_rom[a & 0x7FFFu];
}
static void s_wr(uint16_t a, uint8_t v) {
    if (a == 0xFFFCu) { g_sms_ram_ctrl = v; return; }
    if (a >= 0x8000u && a < 0xC000u && (g_sms_ram_ctrl & 0x08u)) g_sms_sram[a & 0x1FFFu] = v;
}

static const jes_dock_hal_t g_sms_hal = {
    .get_dock_type = s_type, .init = s_init, .power_set = s_pwr, .is_powered = s_ispwr,
    .is_fault = s_flt, .button_pressed = s_btn, .set_leds = s_leds, .delay_us = s_dly,
    .sms_mem_read = s_rd, .sms_mem_write = s_wr, .sms_reset_pulse = s_rst, .sms_sense_pins = s_sense,
};

static void test_jacc_end_to_end_cart_launch(void) {
    FILE *f = fopen("sdcard/roms/SMS Emerald Hill Runner.sms", "rb");
    assert(f != NULL);
    assert(fread(g_sms_rom, 1, sizeof(g_sms_rom), f) == sizeof(g_sms_rom));
    fclose(f);
    memcpy(g_sms_sram, "JES-LIVE-SAVE-V1", 16);

    pipe_ctx_t pipe;
    memset(&pipe, 0, sizeof(pipe));
    jes_dock_proto_init(&pipe.dock, &g_sms_hal);

    jacc_cart_client_t client;
    jacc_transport_t txrx = { pipe_write, pipe_read, &pipe };
    jacc_client_init(&client, txrx);

    static uint8_t prg_arena[JES_MAX_PRG_SIZE];
    static uint8_t chr_arena[JES_MAX_CHR_SIZE];
    static uint8_t staging[65536];
    jes_system_t sys;
    jes_init(&sys, prg_arena, chr_arena);

    assert(jacc_load_inserted_cartridge(&client, &sys, staging, sizeof(staging)));
    assert(!g_sms_pwr); /* Dock powered cart cleanly OFF after staging into PSRAM! */
    assert(sys.cpu_mode == JES_CPU_MODE_SMS);
    assert(sys.prg_rom_size == 32768u);
    assert(memcmp(sys.prg_rom, g_sms_rom, 32768u) == 0);
    assert(memcmp(sys.wram, "JES-LIVE-SAVE-V1", 16) == 0);

    /* Simulate player progress in WRAM and sync back to physical cartridge SRAM! */
    memcpy(sys.wram, "LEVEL-9-HIGHSCOR", 16);
    assert(jacc_sync_sram_to_cartridge(&client, &sys));
    assert(!g_sms_pwr);
    assert(memcmp(g_sms_sram, "LEVEL-9-HIGHSCOR", 16) == 0);

    printf("  [PASS] J_ACC USB-C Cart Bridge -> jes_chipset SMS launch & .sav writeback OK!\n");
}

/* ============================================================================
 * 3. Hardware IC Bring-Up Self-Test Verification (Exercises real 65C02 & Z80!)
 * ============================================================================ */
typedef struct {
    mock_mcp_t *hw;
    uint16_t pc65;
    uint8_t  a65;
    bool     reset65_done;
    uint16_t pcz80;
    uint8_t  az80;
} selftest_sim_ctx_t;

static void sim_on_reset(void *vctx) {
    selftest_sim_ctx_t *s = (selftest_sim_ctx_t *)vctx;
    s->reset65_done = false;
    s->pc65 = 0;
    s->a65  = 0;
    s->pcz80 = 0;
    s->az80  = 0;
}

static void sim_step_65c02(uint8_t (*rd)(uint16_t, void *),
                           void (*wr)(uint16_t, uint8_t, void *),
                           void *mctx, void *vctx) {
    selftest_sim_ctx_t *s = (selftest_sim_ctx_t *)vctx;
    /* Assert 65C02 actually owns the bus! */
    assert((s->hw->regs[MCP23S17_REG_OLATA] & MCP_BIT_BE_6502) != 0);
    assert((s->hw->regs[MCP23S17_REG_OLATA] & MCP_BIT_Z80_BUSRQ_N) == 0);
    if (!s->reset65_done) {
        s->pc65 = (uint16_t)rd(0xFFFCu, mctx) | ((uint16_t)rd(0xFFFDu, mctx) << 8);
        s->reset65_done = true;
        return;
    }
    uint8_t op = rd(s->pc65++, mctx);
    if (op == 0xA9u) { /* LDA #imm */
        s->a65 = rd(s->pc65++, mctx);
    } else if (op == 0x49u) { /* EOR #imm */
        s->a65 ^= rd(s->pc65++, mctx);
    } else if (op == 0x8Du) { /* STA abs */
        uint16_t addr = (uint16_t)rd(s->pc65, mctx) | ((uint16_t)rd((uint16_t)(s->pc65 + 1u), mctx) << 8);
        s->pc65 += 2u;
        wr(addr, s->a65, mctx);
    } else if (op == 0x4Cu) { /* JMP abs */
        s->pc65 = (uint16_t)rd(s->pc65, mctx) | ((uint16_t)rd((uint16_t)(s->pc65 + 1u), mctx) << 8);
    }
}

static void sim_step_z80(uint8_t (*rd)(uint16_t, void *),
                         void (*wr)(uint16_t, uint8_t, void *),
                         uint8_t (*iord)(uint8_t, void *),
                         void (*iowr)(uint8_t, uint8_t, void *),
                         void *mctx, void *vctx) {
    (void)iord;
    selftest_sim_ctx_t *s = (selftest_sim_ctx_t *)vctx;
    /* Assert Z80 actually owns the bus! */
    assert((s->hw->regs[MCP23S17_REG_OLATA] & MCP_BIT_Z80_BUSRQ_N) != 0);
    assert((s->hw->regs[MCP23S17_REG_OLATA] & MCP_BIT_BE_6502) == 0);
    uint8_t op = rd(s->pcz80++, mctx);
    if (op == 0x3Eu) { /* LD A, imm */
        s->az80 = rd(s->pcz80++, mctx);
    } else if (op == 0x2Fu) { /* CPL */
        s->az80 = (uint8_t)~s->az80;
    } else if (op == 0x32u) { /* LD (nn), A */
        uint16_t addr = (uint16_t)rd(s->pcz80, mctx) | ((uint16_t)rd((uint16_t)(s->pcz80 + 1u), mctx) << 8);
        s->pcz80 += 2u;
        wr(addr, s->az80, mctx);
    } else if (op == 0xD3u) { /* OUT (n), A */
        uint8_t port = rd(s->pcz80++, mctx);
        iowr(port, s->az80, mctx);
    } else if (op == 0x18u) { /* JR d */
        int8_t d = (int8_t)rd(s->pcz80++, mctx);
        s->pcz80 = (uint16_t)(s->pcz80 + d);
    }
}

static void test_ic_bringup_selftest(void) {
    mock_mcp_t hw;
    memset(&hw, 0, sizeof(hw));
    jes_mcp23s17_t mcp;
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);

    selftest_sim_ctx_t sctx;
    memset(&sctx, 0, sizeof(sctx));
    sctx.hw = &hw;

    jes_selftest_hal_t hal = {
        .ctx = &sctx,
        .step_65c02_cycle = sim_step_65c02,
        .step_z80_cycle   = sim_step_z80,
        .on_cpu_reset     = sim_on_reset,
    };
    jes_selftest_report_t rep;
    assert(jes_selftest_run(&mcp, &hal, &rep));
    assert(rep.mcp_spi_ok && rep.ap2171_vbus_ok);
    assert(rep.cpu_65c02_ok && rep.w65c02_observed_val == 0x5Au);
    assert(rep.cpu_z80_3v3_ok && rep.z80_observed_mem_val == 0xC3u);
    assert(rep.z80_io_ok && rep.z80_observed_io_val == 0xC3u);

    /* Also verify exact same machine-code bytes execute cleanly on real cpu_65c02.c & cpu_z80.c! */
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], bios_img[32768];
    jes_system_t sys;
    jes_init(&sys, prg, chr);
    static const uint8_t rom65[] = { 0xA9, 0xA5, 0x49, 0xFF, 0x8D, 0x00, 0x02, 0x4C, 0x07, 0x80 };
    memset(bios_img, 0xEA, sizeof(bios_img));
    memcpy(bios_img, rom65, sizeof(rom65));
    bios_img[0x7FFCu] = 0x00u; bios_img[0x7FFDu] = 0x80u;
    jes_load_bios(&sys, bios_img, sizeof(bios_img));
    cpu_65c02_t c65;
    cpu_65c02_reset(&c65, &sys);
    for (int i = 0; i < 16; i++) cpu_65c02_step(&c65, &sys);
    assert(sys.low_ram[0x0200u] == 0x5Au);

    static const uint8_t romz80[] = { 0x3E, 0x3C, 0x2F, 0x32, 0x00, 0xC0, 0xD3, 0x7F, 0x18, 0xFE };
    jes_init(&sys, prg, chr);
    memset(prg, 0x00, 32768u);
    memcpy(prg, romz80, sizeof(romz80));
    sys.prg_rom_size = 32768u;
    sys.cpu_mode = JES_CPU_MODE_Z80_SOLO;
    cpu_z80_t cz;
    cpu_z80_reset(&cz);
    for (int i = 0; i < 16; i++) cpu_z80_step(&cz, &sys);
    assert(sys.z80_ram[0x0000u] == 0xC3u);

    printf("  [PASS] Bring-up IC Self-Test: U10 MCP23S17, U11 AP2171, U1A W65C02S (0x5A), U1B Z80 (0xC3) OK!\n");
}

int main(void) {
    printf("=== JES Phase 0 Rev 0.5 Console Firmware Verification Suite ===\n");
    test_mcp23s17_arbiter();
    test_jacc_end_to_end_cart_launch();
    test_ic_bringup_selftest();
    printf("=== ALL CONSOLE FIRMWARE TESTS PASSED! ===\n");
    return 0;
}
