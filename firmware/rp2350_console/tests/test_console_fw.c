/*
 * End-to-End Console Firmware Verification Suite (Rev 0.7)
 *   1. MCP23S17 POR-safe initialization & strict break-before-make 65C02 <-> Z80 arbitration
 *   2. AP2171WG-7 J_ACC overcurrent detection & instant VBUS shutoff
 *   3. Full J_ACC USB-C Host Client <-> SMS/NES Cart Dock <-> jes_chipset.c ROM + SRAM integration
 *   4. Separate NMI lines: Z84C00 on U10 GPB6 (one pulse per request), W65C02S on GPIO23
 */

#include "jes_board_rev04.h"
#include "jes_bios_rom.h"
#include "jes_hid_kbd.h"
#include "jes_selftest.h"
#include "jes_hdmi_audio.h"
#include "jes_hdmi_lines.h"
#include "esp32_ipc_client.h"
#include "jes_esp_ipc.h"
#include "jacc_cart_bridge.h"
#include "jes_chipset.h"
#include "jes_osd.h"
#include "jes_pace.h"
#include "cpu_65c02.h"
#include "cpu_z80.h"
#include "dock_hw.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * 1. Mock MCP23S17 + Silicon-Accurate Z84C00 ~BUSACK Contention Monitor (Rev 0.7)
 * ============================================================================ */
#define MOCK_GPB6 0x40u /* U10 pin 7 -> Z80_NMI_N -> U1B pin 17. Written out here to check the bit in the board header */

typedef struct {
    uint8_t  regs[32];
    uint32_t olata_writes;
    uint32_t olatb_writes;
    uint8_t  olatb_prev;        /* OLATB before the last write to it */
    uint32_t z80_nmi_falls;     /* Falling edges on Z80_NMI_N: the Z84C00 takes one NMI for each */
    bool     z80_nmi_low;       /* Z80_NMI_N right now */
    uint32_t deadtime_us;
    uint32_t z80_clks;
    uint32_t z80_clks_since_busrq;
    uint32_t busack_delay_clks; /* Required Z80_CLK edges before ~BUSACK asserts LOW (default 6) */
    bool     z80_in_busack_hiz;
    uint32_t z80_reset_clks;    /* Z80_CLK cycles since ~RESET went low. The Z84C00 needs 3 */
    bool     z80_floating_op;   /* The Z80 has read an opcode while nobody was driving D0..7, and will run it */
    bool     z80_m1_low;
    bool     cc1_rd_attached;
    bool     cc2_rd_attached;
    bool     inject_acc_fault;
} mock_mcp_t;

static void mock_mcp_reset_hw(mock_mcp_t *m) {
    memset(m, 0, sizeof(*m));
    m->regs[MCP23S17_REG_IODIRA] = 0xFFu; /* Real power-on state: every pin is an input, every latch bit is 0 */
    m->regs[MCP23S17_REG_IODIRB] = 0xFFu;
    m->busack_delay_clks = 6u; /* Authentic Zilog Z84C00 worst-case M-cycle latency */
}

static void mock_pulse_z80_clk(uint32_t cycles, void *ctx) {
    mock_mcp_t *m = (mock_mcp_t *)ctx;
    /* CRITICAL HARDWARE INVARIANT: Never clock Z80_CLK for ~BUSACK while BE_6502 == 1! */
    uint8_t olata = m->regs[MCP23S17_REG_OLATA];
    uint8_t olatb = m->regs[MCP23S17_REG_OLATB];
    m->z80_clks += cycles;
    if ((olatb & MCP_BITB_Z80_RESB) == 0u) {
        m->z80_reset_clks += cycles;
        if (m->z80_reset_clks >= 3u) m->z80_floating_op = false; /* Starts again at $0000 */
    }
    if ((olatb & MCP_BITB_Z80_RESB) != 0u && (olata & MCP_BIT_Z80_BUSRQ_N) == 0u) {
        assert((olata & MCP_BIT_BE_6502) == 0u);
        m->z80_clks_since_busrq += cycles;
        if (m->z80_clks_since_busrq >= m->busack_delay_clks && !m->z80_in_busack_hiz) {
            /* ~BUSREQ is only honoured at the end of an M-cycle (Zilog UM0080). The Z80 has read one more byte by
             * then, and these clocks come with D0..7 floating. */
            m->z80_floating_op   = true;
            m->z80_in_busack_hiz = true;
        }
    }
}

static void mock_mcp_spi(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    mock_mcp_t *m = (mock_mcp_t *)ctx;
    assert(len == 3u);
    if (tx[0] == MCP23S17_OP_WRITE) {
        uint8_t reg = tx[1], val = tx[2];
        if (reg == MCP23S17_REG_OLATB) {
            m->olatb_writes++;
            m->olatb_prev = m->regs[MCP23S17_REG_OLATB];
        }
        m->regs[reg & 31u] = val;
        if (reg == MCP23S17_REG_OLATB || reg == MCP23S17_REG_IODIRB) {
            /* Open-drain invariant on GPB3 (ESP_RST_N): NEVER drive GPB3 push-pull HIGH! */
            uint8_t iodirb = m->regs[MCP23S17_REG_IODIRB];
            uint8_t olatb  = m->regs[MCP23S17_REG_OLATB];
            if ((iodirb & MCP_BITB_ESP_RST_N) == 0u) {
                assert((olatb & MCP_BITB_ESP_RST_N) == 0u);
            }
            /*Per Zilog UM0080, ~RESET=0 exits ~BUSACK and drives ~WR (BUS_RW_N) HIGH! */
            if (reg == MCP23S17_REG_OLATB && ((m->olatb_prev ^ olatb) & MCP_BITB_Z80_RESB) != 0u) {
                if ((olatb & MCP_BITB_Z80_RESB) != 0u) assert(m->z80_reset_clks >= 3u);
                else                                   m->z80_reset_clks = 0u;
            }
            if ((olatb & MCP_BITB_Z80_RESB) == 0u) {
                m->z80_in_busack_hiz = false;
                m->z80_clks_since_busrq = 0u;
                assert((m->regs[MCP23S17_REG_OLATA] & MCP_BIT_BE_6502) == 0u);
            }
            /* Z80_NMI_N (GPB6) is low only as an output with latch 0. As an input it is pulled up by R72. */
            bool nmi_low = ((iodirb | olatb) & MOCK_GPB6) == 0u;
            if (nmi_low && !m->z80_nmi_low) m->z80_nmi_falls++;
            m->z80_nmi_low = nmi_low;
        }
        if (reg == MCP23S17_REG_OLATA) {
            m->olata_writes++;
            /* CRITICAL HARDWARE INVARIANT 1: W65C02S BE and Z80 BUSRQ_N NEVER both HIGH! */
            assert((val & (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N)) !=
                   (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N));
            if (val & MCP_BIT_Z80_BUSRQ_N) {
                m->z80_in_busack_hiz = false;
                m->z80_clks_since_busrq = 0u;
            }
            /* CRITICAL HARDWARE INVARIANT 2 (J01-CRIT-HW2): BE_6502 NEVER asserted unless Z84C00
             * has Z80_RESB==1 AND was clocked into verified ~BUSACK==0 High-Z! */
            if (val & MCP_BIT_BE_6502) {
                assert((m->regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB) != 0u);
                assert(m->z80_in_busack_hiz);
            }
        }
    } else if (tx[0] == MCP23S17_OP_READ) {
        uint8_t reg = tx[1];
        if (reg == MCP23S17_REG_GPIOA) {
            uint8_t gpa = m->regs[MCP23S17_REG_OLATA] & 0x7Fu;
            if (!m->inject_acc_fault) gpa |= MCP_BIT_ACC_FAULT_N; /* Active-low ~FLG */
            rx[2] = gpa;
        } else if (reg == MCP23S17_REG_GPIOB) {
            uint8_t gpb = (uint8_t)(m->regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB);
            if (!m->z80_in_busack_hiz) gpb |= MCP_BITB_Z80_BUSAK_N;
            if (!m->z80_m1_low)        gpb |= MCP_BITB_Z80_M1_N;
            if ((m->regs[MCP23S17_REG_IODIRB] & MCP_BITB_ESP_RST_N) != 0u) gpb |= MCP_BITB_ESP_RST_N;
            if (!m->cc1_rd_attached)   gpb |= MCP_BITB_ACC_CC1_SENSE;
            if (!m->cc2_rd_attached)   gpb |= MCP_BITB_ACC_CC2_SENSE;
            if (!m->z80_nmi_low)       gpb |= MOCK_GPB6;
            rx[2] = gpb;
        } else {
            rx[2] = m->regs[reg & 31u];
        }
    }
}

static void mock_delay(uint32_t us, void *ctx) {
    mock_mcp_t *m = (mock_mcp_t *)ctx;
    m->deadtime_us += us;
}

/* Port B between two Z80 NMIs: GPB6 is an output at 1, GPB3 is an input with latch 0 (open drain), GPB7 is unused */
static void check_z80_nmi_idle(const mock_mcp_t *hw) {
    assert((hw->regs[MCP23S17_REG_IODIRB] & 0xC8u) == 0x88u);
    assert((hw->regs[MCP23S17_REG_OLATB] & 0xC8u) == 0x40u);
    assert(!hw->z80_nmi_low);
}

/* A pending Z80 NMI gives exactly one low-then-high pulse on GPB6 and changes nothing else */
static void check_one_z80_nmi(mock_mcp_t *hw, jes_mcp23s17_t *mcp, jes_system_t *sys) {
    const uint8_t  olata  = hw->regs[MCP23S17_REG_OLATA];
    const uint8_t  olatb  = hw->regs[MCP23S17_REG_OLATB];
    const uint8_t  iodirb = hw->regs[MCP23S17_REG_IODIRB];
    const uint32_t falls  = hw->z80_nmi_falls;
    const uint32_t writes = hw->olatb_writes;

    check_z80_nmi_idle(hw);
    assert(sys->z80_nmi_pending);
    jes_hw_z80_send_pending_nmi(mcp, sys);
    assert(!sys->z80_nmi_pending);
    assert(hw->z80_nmi_falls == falls + 1u);
    assert(hw->olatb_writes == writes + 2u);
    assert(hw->olatb_prev == (uint8_t)(olatb & ~MOCK_GPB6)); /* First write: only GPB6 goes low */
    assert(hw->regs[MCP23S17_REG_OLATB] == olatb);           /* Second write: high again */
    assert(hw->regs[MCP23S17_REG_OLATA] == olata && hw->regs[MCP23S17_REG_IODIRB] == iodirb);
    check_z80_nmi_idle(hw);

    /* The request is used up. Nothing more goes out until the next one. */
    for (int i = 0; i < 10; i++) jes_hw_z80_send_pending_nmi(mcp, sys);
    assert(hw->z80_nmi_falls == falls + 1u && hw->olatb_writes == writes + 2u);
}

static void test_mcp23s17_arbiter(void) {
    mock_mcp_t hw;
    mock_mcp_reset_hw(&hw);
    jes_mcp23s17_t mcp;

    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);
    assert(hw.regs[MCP23S17_REG_IODIRA] == MCP_BIT_ACC_FAULT_N);
    assert(hw.regs[MCP23S17_REG_IODIRB] == MCP_IODIRB_DEFAULT);
    assert(hw.regs[MCP23S17_REG_OLATA] == 0x00u);
    assert(hw.regs[MCP23S17_REG_OLATB] == MCP_BITB_Z80_NMI_N); /* Z80 in reset, its ~NMI high */

    /* Alternate 65C02 <-> Z80 100 times (simulating Dual-CPU Co-Op scanlines) */
    jes_mcp_pulse_reset(&mcp, 5000u);
    assert(hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_CPU_RESB);
    assert(hw.regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB);
    assert(mcp.z80_busack_confirmed && hw.z80_in_busack_hiz);
    for (int i = 0; i < 100; i++) {
        jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
        assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_BE_6502 | MCP_BIT_LED_6502)) ==
               (MCP_BIT_BE_6502 | MCP_BIT_LED_6502));
        jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
        assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80)) ==
               (MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80));
    }
    assert(hw.deadtime_us >= 5000u + 199u);
    assert(mcp.z80_busack_clocks >= 16u * 100u);

    /* Test delayed ~BUSACK (requiring 20 clocks: 16 initial + 4 polled) */
    hw.busack_delay_clks = 20u;
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
    assert(mcp.z80_busack_confirmed && hw.z80_clks_since_busrq == 20u);

    /* Test independent Z80 reset (GPB0) while 65C02 owns bus: CPU_RESB stays 1! */
    hw.busack_delay_clks = 6u;
    jes_mcp_pulse_z80_reset(&mcp, 100u);
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_CPU_RESB) != 0u);
    assert(mcp.owner == JES_BUS_OWNER_65C02 && mcp.z80_busack_confirmed);

    /* Test open-drain ESP32 warm reset on GPB3 */
    jes_mcp_pulse_esp_reset(&mcp, 5000u);
    assert((hw.regs[MCP23S17_REG_IODIRB] & MCP_BITB_ESP_RST_N) != 0u);

    /* Test J_ACC VBUS enable + AP2171WG-7 overcurrent auto-shutoff */
    jes_mcp_set_acc_vbus(&mcp, true);
    assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_ACC_VBUS_EN | MCP_BIT_LED_ACC)) ==
           (MCP_BIT_ACC_VBUS_EN | MCP_BIT_LED_ACC));
    assert(!jes_mcp_poll_acc_fault(&mcp));

    hw.inject_acc_fault = true;
    assert(jes_mcp_poll_acc_fault(&mcp));
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) == 0u);
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_LED_ACC) == 0u);

    printf("  [PASS] MCP23S17 Rev 0.7 arbiter: %u OLATA writes, ~BUSACK verified (%u clks), 0 overlaps, fault cutoff OK.\n",
           hw.olata_writes, mcp.z80_busack_clocks);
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
    uint8_t mute_cmd; /* No answer to this command, as when the cable comes loose */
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
            if (p->mute_cmd != 0u && p->req_buf[4] == p->mute_cmd) p->rsp_len = 0u;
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

/* Virtual SMS cartridge supporting both Standard Sega (32KB + 8KB SRAM) and Codemasters (128KB) */
static uint8_t  g_sms_rom[131072];
static uint32_t g_sms_rom_len = 32768u;
static bool     g_sms_is_codemasters = false;
static uint8_t  g_sms_cm_slot[3] = { 0, 1, 0 };
static uint8_t  g_sms_sram[8192];
static uint8_t  g_sms_ram_ctrl = 0;
static bool     g_sms_pwr = false;

static jes_dock_type_t s_type(void) { return JES_DOCK_TYPE_SMS_50PIN; }
static void s_init(void) {}
static bool s_pwr(bool e) { g_sms_pwr = e; return true; }
static bool s_ispwr(void) { return g_sms_pwr; }
static bool s_flt(void) { return false; }
static bool s_btn(void) { return false; }
static void s_leds(bool a, bool e) { (void)a; (void)e; }
static void s_dly(uint32_t u) { (void)u; }
static void s_rst(void) {
    g_sms_ram_ctrl = 0;
    g_sms_cm_slot[0] = 0;
    g_sms_cm_slot[1] = 1;
    g_sms_cm_slot[2] = 0;
}
static uint8_t s_sense(void) { return 0x0Eu; }
static uint8_t s_rd(uint16_t a) {
    if (g_sms_is_codemasters) {
        if (a >= 0xC000u) return 0xFFu;
        uint32_t b = g_sms_cm_slot[(a >> 14) & 3u];
        return g_sms_rom[(b * 16384u + (a & 0x3FFFu)) % g_sms_rom_len];
    }
    if (a >= 0x8000u && a < 0xC000u && (g_sms_ram_ctrl & 0x08u)) return g_sms_sram[a & 0x1FFFu];
    return g_sms_rom[a % g_sms_rom_len];
}
static void s_wr(uint16_t a, uint8_t v) {
    if (g_sms_is_codemasters) {
        if (a < 0x4000u)      g_sms_cm_slot[0] = (uint8_t)(v & 0x3Fu);
        else if (a < 0x8000u) g_sms_cm_slot[1] = (uint8_t)(v & 0x3Fu);
        else if (a < 0xC000u) g_sms_cm_slot[2] = (uint8_t)(v & 0x3Fu);
        return;
    }
    if (a == 0xFFFCu) { g_sms_ram_ctrl = v; return; }
    if (a >= 0x8000u && a < 0xC000u && (g_sms_ram_ctrl & 0x08u)) g_sms_sram[a & 0x1FFFu] = v;
}

static const jes_dock_hal_t g_sms_hal = {
    .get_dock_type = s_type, .init = s_init, .power_set = s_pwr, .is_powered = s_ispwr,
    .is_fault = s_flt, .button_pressed = s_btn, .set_leds = s_leds, .delay_us = s_dly,
    .sms_mem_read = s_rd, .sms_mem_write = s_wr, .sms_reset_pulse = s_rst, .sms_sense_pins = s_sense,
};

static void test_jacc_end_to_end_cart_launch(void) {
    g_sms_is_codemasters = false;
    g_sms_rom_len = 32768u;
    FILE *f = fopen("sdcard/roms/SMS Emerald Hill Runner.sms", "rb");
    assert(f != NULL);
    assert(fread(g_sms_rom, 1, 32768u, f) == 32768u);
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
    static uint8_t staging[131072];
    jes_system_t sys;
    jes_init(&sys, prg_arena, chr_arena);

    assert(jacc_load_inserted_cartridge(&client, &sys, staging, sizeof(staging)));
    assert(!g_sms_pwr); /* Dock powered cart cleanly OFF after staging into PSRAM! */
    assert(sys.cpu_mode == JES_CPU_MODE_SMS);
    assert(sys.mapper_id == 0u);
    assert(sys.prg_rom_size == 32768u);
    assert(memcmp(sys.prg_rom, g_sms_rom, 32768u) == 0);
    assert(memcmp(sys.wram, "JES-LIVE-SAVE-V1", 16) == 0);

    /* When the save cannot be read, the game must not start: it would begin blank, and write that into the cartridge */
    pipe.mute_cmd = JES_DOCK_CMD_READ_SRAM;
    jacc_client_init(&client, txrx);
    assert(!jacc_load_inserted_cartridge(&client, &sys, staging, sizeof(staging)) && client.staged && !g_sms_pwr);
    /* And without a cartridge, the program that is running stays whole */
    pipe.mute_cmd = JES_DOCK_CMD_PROBE_CART;
    jacc_client_init(&client, txrx);
    assert(!jacc_load_inserted_cartridge(&client, &sys, staging, sizeof(staging)) && !client.staged && !g_sms_pwr);
    pipe.mute_cmd = 0u;
    jacc_client_init(&client, txrx);
    assert(jacc_load_inserted_cartridge(&client, &sys, staging, sizeof(staging)));
    assert(memcmp(sys.wram, "JES-LIVE-SAVE-V1", 16) == 0);

    /* Simulate player progress in WRAM and sync back to physical cartridge SRAM! */
    memcpy(sys.wram, "LEVEL-9-HIGHSCOR", 16);
    assert(jacc_sync_sram_to_cartridge(&client, &sys));
    assert(!g_sms_pwr);
    assert(memcmp(g_sms_sram, "LEVEL-9-HIGHSCOR", 16) == 0);

    /* CRITICAL REGRESSION TEST (J01-CRIT-FW6): Hot-swap Cartridge A -> Cartridge B while powered off!
     * Attempting to flush Cartridge A's WRAM MUST detect header_crc32 mismatch, abort, power OFF,
     * and leave Cartridge B's battery SRAM 100% untouched! */
    g_sms_rom[0x0100u] ^= 0xFFu; /* Different cartridge ROM -> different header_crc32 */
    memcpy(g_sms_sram, "CART-B-PRECIOUS!", 16);
    memcpy(sys.wram,   "CORRUPT-OVERWRT!", 16);
    assert(!jacc_sync_sram_to_cartridge(&client, &sys));
    assert(!g_sms_pwr);
    assert(memcmp(g_sms_sram, "CART-B-PRECIOUS!", 16) == 0);

    /* Test Codemasters 128 KB SMS Cartridge launch via J_ACC -> jes_chipset ($0000/$4000/$8000 banking!) */
    g_sms_is_codemasters = true;
    g_sms_rom_len = 131072u;
    for (uint32_t b = 0; b < 8u; b++) {
        memset(g_sms_rom + b * 16384u, (int)(0xA0u + b), 16384u);
        g_sms_rom[b * 16384u + 0x0010u] = (uint8_t)(0x10u + b);
        g_sms_rom[b * 16384u + 0x0500u] = (uint8_t)(0x50u + b);
    }
    assert(jacc_load_inserted_cartridge(&client, &sys, staging, sizeof(staging)));
    assert(!g_sms_pwr);
    assert(sys.cpu_mode == JES_CPU_MODE_SMS);
    assert(sys.mapper_id == 1u); /* Codemasters mapper passed from dock -> jes_chipset! */
    assert(sys.prg_rom_size == 131072u);

    /* Switch all three 16KB Codemasters windows ($0000 -> bank 5, $4000 -> bank 6, $8000 -> bank 7) */
    jes_z80_mem_write(&sys, 0x0000u, 5u);
    jes_z80_mem_write(&sys, 0x4000u, 6u);
    jes_z80_mem_write(&sys, 0x8000u, 7u);
    assert(jes_z80_mem_read(&sys, 0x0010u) == 0x15u); /* Even $0000-$03FF switches on Codemasters! */
    assert(jes_z80_mem_read(&sys, 0x0500u) == 0x55u);
    assert(jes_z80_mem_read(&sys, 0x4500u) == 0x56u);
    assert(jes_z80_mem_read(&sys, 0x8500u) == 0x57u);

    printf("  [PASS] J_ACC Cart Bridge: SMS launch, swapped-cart CRC32 save guard & Codemasters banking OK!\n");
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
    if (s->hw->z80_floating_op) { /* The pull-ups on D0..7 make it 0xFF: RST 38h */
        s->hw->z80_floating_op = false;
        s->pcz80 = 0x0038u;
        return;
    }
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
    mock_mcp_reset_hw(&hw);
    jes_mcp23s17_t mcp;
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);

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
    check_z80_nmi_idle(&hw);
    assert(hw.z80_nmi_falls == 0u); /* An NMI during the self-test would send the Z80 to $0066 */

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

/* ============================================================================
 * 4. HDMI 1.4b Audio Data Island, BCH ECC, TERC4 & Ringbuffer Verification
 * ============================================================================ */
static int popcount16(uint16_t v) {
    int c = 0;
    while (v) { c += (v & 1); v >>= 1; }
    return c;
}

static void test_hdmi_audio_encoder(void) {
    /* 1. Verify HDMI 1.4b BCH LFSR against known hardware-verified vectors */
    uint8_t z3[3] = { 0x00u, 0x00u, 0x00u };
    uint8_t b01[1] = { 0x01u };
    uint8_t b80[1] = { 0x80u };
    assert(jes_hdmi_bch_ecc(z3, 3u) == 0x00u);
    assert(jes_hdmi_bch_ecc(b01, 1u) == 0xD9u);
    assert(jes_hdmi_bch_ecc(b80, 1u) == 0x83u);

    /* 2. Verify all 16 TERC4 symbols are unique and exact 5/5 DC-balanced */
    for (uint8_t i = 0; i < 16u; i++) {
        uint16_t s = jes_hdmi_terc4(i);
        assert((s & ~0x3FFu) == 0u);
        assert(popcount16(s) == 5);
        for (uint8_t j = 0; j < i; j++) {
            assert(s != jes_hdmi_terc4(j));
        }
    }

    /* 3. Verify ACR packet (N=6144, CTS=25200 -> exact 48 kHz @ 25.2 MHz pixel clock) */
    jes_hdmi_packet_t pkt;
    jes_hdmi_build_acr_packet(&pkt, JES_HDMI_ACR_N, JES_HDMI_ACR_CTS);
    assert(pkt.header[0] == 0x01u);
    assert(pkt.header[3] == jes_hdmi_bch_ecc(pkt.header, 3u));
    uint32_t got_cts = ((uint32_t)pkt.subpacket[0][1] << 16) |
                       ((uint32_t)pkt.subpacket[0][2] << 8)  | pkt.subpacket[0][3];
    uint32_t got_n   = ((uint32_t)pkt.subpacket[0][4] << 16) |
                       ((uint32_t)pkt.subpacket[0][5] << 8)  | pkt.subpacket[0][6];
    assert(got_cts == 25200u && got_n == 6144u);

    /* 4. Verify AVI & Audio InfoFrame CEA-861 checksums (sum of all bytes mod 256 == 0) */
    jes_hdmi_build_avi_infoframe(&pkt, true);
    uint32_t sum = pkt.header[0] + pkt.header[1] + pkt.header[2];
    for (int idx = 0; idx < pkt.header[2] + 1; idx++) {
        sum += pkt.subpacket[idx / 7][idx % 7];
    }
    assert((sum & 0xFFu) == 0u);

    jes_hdmi_build_audio_infoframe(&pkt);
    sum = pkt.header[0] + pkt.header[1] + pkt.header[2];
    for (int idx = 0; idx < pkt.header[2] + 1; idx++) {
        sum += pkt.subpacket[idx / 7][idx % 7];
    }
    assert((sum & 0xFFu) == 0u);
    assert(pkt.subpacket[0][1] == 0x11u && pkt.subpacket[0][2] == 0x0Du);

    /* 5. Verify Audio Sample Packet + Data Island 44-triplet encoding */
    int16_t pcm[8] = { 1000, -1000, 12345, -12345, 0, 32767, -32768, 42 };
    uint8_t iec_cnt = 0u;
    jes_hdmi_build_audio_sample_packet(&pkt, pcm, 4u, &iec_cnt);
    assert(pkt.header[0] == 0x02u);
    assert(pkt.header[1] == 0x0Fu); /* 4 stereo samples present */
    assert((pkt.header[2] & 0x10u) != 0u); /* B.0 set on IEC frame 0 */
    assert(iec_cnt == 4u);

    uint32_t triplets[44];
    assert(jes_hdmi_encode_data_island(&pkt, false, true, triplets) == 44u);
    /* Verify leading & trailing guard bands on Lanes 1 & 2 == 0x133 */
    assert(((triplets[8] >> 10) & 0x3FFu) == JES_HDMI_GB_DI_L12);
    assert(((triplets[8] >> 20) & 0x3FFu) == JES_HDMI_GB_DI_L12);
    assert(triplets[8] == triplets[9] && triplets[42] == triplets[43]);

    /* 6. Verify lock-free SPSC audio ringbuffer push/pop wrap-around */
    jes_hdmi_audio_ring_t ring;
    jes_hdmi_audio_ring_init(&ring);
    int16_t in_buf[512 * 2], out_buf[512 * 2];
    for (int i = 0; i < 512 * 2; i++) in_buf[i] = (int16_t)(i * 7 - 1000);
    for (int round = 0; round < 10; round++) {
        assert(jes_hdmi_audio_ring_push(&ring, in_buf, 512u) == 512u);
        assert(jes_hdmi_audio_ring_level(&ring) == 512u);
        assert(jes_hdmi_audio_ring_pop(&ring, out_buf, 512u) == 512u);
        assert(memcmp(in_buf, out_buf, sizeof(in_buf)) == 0);
        assert(jes_hdmi_audio_ring_level(&ring) == 0u);
    }

    printf("  [PASS] HDMI 1.4b Audio Data Island: BCH ECC, TERC4 5/5 balance, ACR/AVI/Audio packets & ring OK!\n");
}

/* ============================================================================
 * 5. Full RP2350B Master <-> ESP32 Slave SPI IPC Loopback Verification
 * ============================================================================ */
typedef struct {
    jes_esp_slave_t slave;
    uint8_t rom_bytes[32768];
    uint8_t ti85_bytes[131072];
    uint8_t sav_bytes[32768];
    uint32_t sav_valid_len;
    bool    bt_pairing;
    bool    corrupt_next_req;
    uint8_t open_idx;
} mock_esp_loopback_t;

static bool lb_scan_sd(void *ctx, uint8_t *cnt, bool *sd_ok) {
    (void)ctx;
    *cnt = 2u;
    *sd_ok = true;
    return true;
}
static bool lb_get_dir(void *ctx, uint8_t idx, jes_dir_entry_t *de) {
    (void)ctx;
    memset(de, 0, sizeof(*de));
    if (idx == 0u) {
        de->flags = JES_DIR_SMS;
        de->prg_banks8k = 4u;
        snprintf(de->title, sizeof(de->title), "SMS Emerald Hill Runner");
        return true;
    }
    if (idx == 1u) {
        de->flags = JES_DIR_TI85;
        de->prg_banks8k = 16u;
        snprintf(de->title, sizeof(de->title), "Slope 85");
        return true;
    }
    return false;
}
static bool lb_open_rom(void *ctx, uint8_t idx, uint32_t *sz, uint8_t *flags) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (idx == 0u) {
        lb->open_idx = 0u;
        *sz = sizeof(lb->rom_bytes);
        *flags = JES_DIR_SMS;
        return true;
    }
    if (idx == 1u) {
        lb->open_idx = 1u;
        *sz = sizeof(lb->ti85_bytes);
        *flags = JES_DIR_TI85;
        return true;
    }
    return false;
}
static uint16_t lb_read_rom(void *ctx, uint32_t off, uint8_t *dst, uint16_t len) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    const uint8_t *src = (lb->open_idx == 1u) ? lb->ti85_bytes : lb->rom_bytes;
    uint32_t cap = (lb->open_idx == 1u) ? (uint32_t)sizeof(lb->ti85_bytes) : (uint32_t)sizeof(lb->rom_bytes);
    if (off >= cap) return 0u;
    if (off + len > cap) len = (uint16_t)(cap - off);
    memcpy(dst, src + off, len);
    return len;
}
static int32_t lb_load_sav(void *ctx, uint8_t rom_idx, uint16_t off, uint8_t *dst, uint16_t len) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (rom_idx != 0u || off >= lb->sav_valid_len) return 0;
    if ((uint32_t)off + len > lb->sav_valid_len) len = (uint16_t)(lb->sav_valid_len - off);
    memcpy(dst, lb->sav_bytes + off, len);
    return len;
}
static uint16_t lb_write_sav(void *ctx, uint8_t rom_idx, uint16_t off, const uint8_t *src, uint16_t len) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (rom_idx != 0u || (uint32_t)off + len > sizeof(lb->sav_bytes)) return 0u;
    if (off == 0u) lb->sav_valid_len = 0u;
    memcpy(lb->sav_bytes + off, src, len);
    if ((uint32_t)off + len > lb->sav_valid_len) lb->sav_valid_len = (uint32_t)off + len;
    return len;
}
static bool lb_finish_sav(void *ctx, uint8_t rom_idx, uint32_t size, uint32_t crc) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    return rom_idx == 0u && size == lb->sav_valid_len && crc == jes_ipc_crc32(0u, lb->sav_bytes, size);
}
static bool lb_bt_pair(void *ctx, uint8_t mode, bool *out_pairing) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    lb->bt_pairing = (mode != 0u);
    *out_pairing = lb->bt_pairing;
    return true;
}

static void lb_spi_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    memset(rx, 0, len);
    (void)jes_esp_slave_prepare_tx(&lb->slave, rx, len);

    uint8_t rx_copy[JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 16u];
    assert(len <= sizeof(rx_copy));
    memcpy(rx_copy, tx, len);
    if (lb->corrupt_next_req) {
        rx_copy[4] ^= 0xFFu; /* Flip byte inside CRC-protected header */
        lb->corrupt_next_req = false;
    }
    jes_esp_slave_handle_rx(&lb->slave, rx_copy, len);
}

static void test_esp32_spi_ipc_loopback(void) {
    static mock_esp_loopback_t lb;
    memset(&lb, 0, sizeof(lb));

    FILE *f = fopen("sdcard/roms/SMS Emerald Hill Runner.sms", "rb");
    assert(f != NULL);
    assert(fread(lb.rom_bytes, 1, sizeof(lb.rom_bytes), f) == sizeof(lb.rom_bytes));
    fclose(f);

    jes_esp_backend_t be = {
        .scan_sd = lb_scan_sd, .get_dir_entry = lb_get_dir,
        .open_rom = lb_open_rom, .read_rom = lb_read_rom,
        .load_sav = lb_load_sav, .write_sav = lb_write_sav, .finish_sav = lb_finish_sav,
        .set_bt_pair = lb_bt_pair, .ctx = &lb,
    };
    jes_esp_slave_init(&lb.slave, be);
    lb.slave.pads.pad_buttons[0] = JES_BTN_CONNECTED | JES_BTN_A | JES_BTN_RIGHT;
    lb.slave.pads.bt_connected = 1u;
    lb.slave.pads.sys_flags = JES_IPC_SYS_SD_PRESENT | JES_IPC_SYS_HOME_COMBO;

    esp_ipc_client_t client;
    esp_ipc_transport_t io = { .spi_xfer = lb_spi_xfer, .delay_us = NULL, .ctx = &lb };
    esp_ipc_init(&client, io);

    /* 1. Fast 1-shot POLL_PADS (verify exact 22-byte payload + Bluetooth keyboard batch!) */
    _Static_assert(sizeof(jes_ipc_pad_state_t) == 22u, "POLL_PADS payload must fit 32B SPI frame");
    lb.slave.pads.sys_flags |= JES_IPC_SYS_KBD_PRESENT;
    lb.slave.pads.kbd_seq   = 1u;
    lb.slave.pads.kbd_mods  = JES_HID_MOD_LSHIFT;
    lb.slave.pads.kbd_count = 4u;
    memcpy(lb.slave.pads.kbd_bytes, "RUN\r", 4u);

    jes_ipc_pad_state_t pads;
    assert(esp_ipc_poll_pads(&client, &pads));
    assert(pads.bt_connected == 1u);
    assert(pads.pad_buttons[0] == (JES_BTN_CONNECTED | JES_BTN_A | JES_BTN_RIGHT));
    assert((pads.sys_flags & (JES_IPC_SYS_HOME_COMBO | JES_IPC_SYS_KBD_PRESENT)) ==
           (JES_IPC_SYS_HOME_COMBO | JES_IPC_SYS_KBD_PRESENT));
    assert(pads.kbd_seq == 1u && pads.kbd_count == 4u && memcmp(pads.kbd_bytes, "RUN\r", 4u) == 0);
    /* Slave MUST clear kbd_count after POLL_PADS completes so keys aren't duplicated */
    assert(lb.slave.pads.kbd_count == 0u);

    /* Ensure non-POLL commands (like BT_PAIR) do NOT discard staged kbd_bytes */
    lb.slave.pads.kbd_seq   = 2u;
    lb.slave.pads.kbd_count = 1u;
    lb.slave.pads.kbd_bytes[0] = 'X';

    /* 2. A damaged command must not be done. The console notices that there is no answer and sends it again. */
    lb.corrupt_next_req = true;
    bool pairing_out = false;
    assert(esp_ipc_set_bt_pair(&client, 1u, &pairing_out) && pairing_out == true && !lb.corrupt_next_req);

    /* 3. BT_PAIR control (must NOT drop staged kbd_bytes!) */
    assert(esp_ipc_set_bt_pair(&client, 1u, &pairing_out) && pairing_out == true);
    assert(lb.slave.pads.kbd_count == 1u && lb.slave.pads.kbd_bytes[0] == 'X');
    assert(esp_ipc_set_bt_pair(&client, 0u, &pairing_out) && pairing_out == false);
    assert(esp_ipc_poll_pads(&client, &pads));
    assert(pads.kbd_seq == 2u && pads.kbd_count == 1u && pads.kbd_bytes[0] == 'X');
    assert(lb.slave.pads.kbd_count == 0u);

    for (size_t i = 0; i < sizeof(lb.ti85_bytes); i++) {
        lb.ti85_bytes[i] = (uint8_t)((i * 13u) ^ 0xA5u);
    }

    /* 4. SCAN_SD + GET_DIR_ENTRY + multi-chunk READ_ROM (SMS + TI-85!) -> jes_system_t */
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], stage[131072];
    jes_system_t sys;
    jes_init(&sys, prg, chr);
    assert(esp_ipc_scan_and_load_dir(&client, &sys));
    assert(sys.bios_rom_count == 2u);
    assert(strcmp(sys.rom_dir[0].title, "SMS Emerald Hill Runner") == 0);
    assert(strcmp(sys.rom_dir[1].title, "Slope 85") == 0 && (sys.rom_dir[1].flags & JES_DIR_TI85) != 0u);
    assert(esp_ipc_load_rom(&client, &sys, 0u, stage, sizeof(stage)));
    assert(sys.cpu_mode == JES_CPU_MODE_SMS);
    assert(memcmp(sys.prg_rom, lb.rom_bytes, sizeof(lb.rom_bytes)) == 0);

    /* Stream 128 KB TI-85 ROM via JES_DIR_TI85 over SPI IPC */
    assert(esp_ipc_load_rom(&client, &sys, 1u, stage, sizeof(stage)));
    assert(sys.cpu_mode == JES_CPU_MODE_TI85 && sys.prg_rom_size == 131072u);
    assert(memcmp(sys.prg_rom, lb.ti85_bytes, sizeof(lb.ti85_bytes)) == 0);

    /* 5. WRITE_SAV + LOAD_SAV 8 KB & 32 KB SMS WRAM persistence */
    static uint8_t wr_wram[32768], rd_wram[32768];
    for (size_t i = 0; i < sizeof(wr_wram); i++) wr_wram[i] = (uint8_t)((i * 37u) ^ 0x5Au);
    assert(esp_ipc_write_sav(&client, 0u, wr_wram, 8192u));
    memset(rd_wram, 0, sizeof(rd_wram));
    /* Loading an 8 KB .sav with max_bytes = 32768 (SMS) must succeed cleanly at 8 KB EOF! */
    assert(esp_ipc_load_sav(&client, 0u, rd_wram, 32768u) == ESP_IPC_SAV_LOADED);
    assert(memcmp(wr_wram, rd_wram, 8192u) == 0);

    /* Full 32 KB Phantasy Star 2-page SMS .sav roundtrip */
    assert(esp_ipc_write_sav(&client, 0u, wr_wram, 32768u));
    memset(rd_wram, 0, sizeof(rd_wram));
    assert(esp_ipc_load_sav(&client, 0u, rd_wram, 32768u) == ESP_IPC_SAV_LOADED);
    assert(memcmp(wr_wram, rd_wram, 32768u) == 0);

    printf("  [PASS] RP2350B <-> ESP32 SPI IPC Loopback: 1-shot pads, CRC guard, SD dir, 32KB ROM & 8/32KB .sav OK!\n");
}

/* ============================================================================
 * 6. Shared Portable Hardware OSD Verification (jes_osd.c)
 * ============================================================================ */
static void test_shared_osd(void) {
    jes_osd_state_t osd;
    jes_osd_init(&osd, true);
    assert(jes_osd_item_count(&osd) == 7);
    osd.open = true;
    osd.dock_present = true;

    assert(jes_osd_handle_buttons(&osd, JES_BTN_DOWN) == JES_OSD_ACT_NONE);
    assert(osd.cursor == 1);
    assert(jes_osd_handle_buttons(&osd, 0u) == JES_OSD_ACT_NONE);
    assert(jes_osd_handle_buttons(&osd, JES_BTN_DOWN) == JES_OSD_ACT_NONE);
    assert(osd.cursor == 2);
    assert(jes_osd_handle_buttons(&osd, JES_BTN_A) == JES_OSD_ACT_LOAD_CART);

    static uint8_t prg[16384], chr[8192];
    static uint16_t fb16[JES_SCREEN_W * JES_SCREEN_H];
    jes_system_t sys;
    jes_init(&sys, prg, chr);
    jes_osd_render_rgb565(&osd, &sys, fb16);
    /* Verify banner separator line at y=28 and non-blank text pixels rendered in header */
    assert(fb16[28 * JES_SCREEN_W + 10] != 0u);
    int lit_header = 0;
    for (int y = 10; y < 17; y++) {
        for (int x = 16; x < 160; x++) {
            if (fb16[y * JES_SCREEN_W + x] != fb16[0]) lit_header++;
        }
    }
    assert(lit_header > 50);

    /* A problem with a save is written where the speed is otherwise, in another color, and it fits on the line */
    static uint16_t with_notice[JES_SCREEN_W * JES_SCREEN_H];
    osd.frame_us = 10000u;
    osd.active_rom_idx = 0;
    jes_osd_render_rgb565(&osd, &sys, fb16);
    osd.notice = "NOT SAVED: CHECK CARTRIDGE AND DOCK";
    osd.save_failed = true;
    jes_osd_render_rgb565(&osd, &sys, with_notice);
    int changed = 0, orange = 0, item = 0;
    for (int y = 51; y < 58; y++) {
        for (int x = 0; x < JES_SCREEN_W; x++) {
            if (with_notice[y * JES_SCREEN_W + x] != fb16[y * JES_SCREEN_W + x]) changed++;
            if (with_notice[y * JES_SCREEN_W + x] == 0xFDA4u) { orange++; assert(x < 16 + 35 * 6); }
        }
    }
    for (int y = 85; y < 92; y++) { /* RETURN TO ROM SELECTOR has become LEAVE WITHOUT SAVING */
        for (int x = 34; x < JES_SCREEN_W; x++) item += with_notice[y * JES_SCREEN_W + x] != fb16[y * JES_SCREEN_W + x];
    }
    assert(changed > 200 && orange > 200 && item > 50);

    printf("  [PASS] Shared Hardware OSD: 7-item navigation, J_ACC action, save warning & RGB565 render OK!\n");
}

/* ============================================================================
 * 7. Shared USB HID Keyboard -> ASCII & Typematic Repeat Verification
 * ============================================================================ */
static void test_hid_kbd_translator(void) {
    jes_hid_kbd_state_t st;
    jes_hid_kbd_events_t ev;
    jes_hid_kbd_init(&st);

    /* 'a' (usage 0x04) unshifted -> 'a' */
    uint8_t k_a[6] = { 0x04u, 0, 0, 0, 0, 0 };
    jes_hid_kbd_process_report(&st, 0u, k_a, 6u, 100u, &ev);
    assert(ev.ascii_count == 1u && ev.ascii[0] == 'a');

    /* Holding 'a' emits no duplicate edge, then typematic repeat fires at +450ms */
    jes_hid_kbd_process_report(&st, 0u, k_a, 6u, 200u, &ev);
    assert(ev.ascii_count == 0u);
    assert(jes_hid_kbd_poll_repeat(&st, 500u) == 0u);
    assert(jes_hid_kbd_poll_repeat(&st, 560u) == 'a');

    /* Shift + '1' (0x1E) -> '!' */
    uint8_t k_excl[6] = { 0x1Eu, 0, 0, 0, 0, 0 };
    jes_hid_kbd_process_report(&st, JES_HID_MOD_LSHIFT, k_excl, 6u, 600u, &ev);
    assert(ev.ascii_count == 1u && ev.ascii[0] == '!');

    /* Caps Lock toggle -> LED mask 0x02, then 'b' (0x05) -> 'B' */
    uint8_t k_caps[6] = { 0x39u, 0, 0, 0, 0, 0 };
    jes_hid_kbd_process_report(&st, 0u, k_caps, 6u, 650u, &ev);
    assert(ev.caps_led_changed && ev.led_mask == JES_HID_LED_CAPS_LOCK);
    uint8_t k_b[6] = { 0x05u, 0, 0, 0, 0, 0 };
    jes_hid_kbd_process_report(&st, 0u, k_b, 6u, 700u, &ev);
    assert(ev.ascii_count == 1u && ev.ascii[0] == 'B');

    /* Ctrl+C (0x06) -> 0x03 (BASIC Break!) */
    uint8_t k_c[6] = { 0x06u, 0, 0, 0, 0, 0 };
    jes_hid_kbd_process_report(&st, JES_HID_MOD_LCTRL, k_c, 6u, 750u, &ev);
    assert(ev.ascii_count == 1u && ev.ascii[0] == 0x03u);

    /* F9 theme, F11 OSD, F12 Reset + Arrow nav mask */
    uint8_t k_hot[6] = { 0x42u, 0x44u, 0x45u, 0x52u, 0x28u, 0 };
    jes_hid_kbd_process_report(&st, 0u, k_hot, 6u, 800u, &ev);
    assert(ev.theme_trigger && ev.home_trigger && ev.reset_trigger);
    assert((ev.nav_buttons & (JES_KBD_NAV_UP | JES_KBD_NAV_A)) == (JES_KBD_NAV_UP | JES_KBD_NAV_A));

    printf("  [PASS] USB HID Keyboard Translator: QWERTY, Shift, Caps LED, Ctrl+C, repeat & hotkeys OK!\n");
}

/* ============================================================================
 * 8. RetroShield Z80 SBC Mode (Intel 8251 + MC6850 ACIA + IM 1 + CRT Terminal)
 * ============================================================================ */
typedef struct {
    char   buf[8192];
    size_t len;
} uart_cap_t;

static void capture_uart_tx(uint8_t ch, void *ctx) {
    uart_cap_t *c = (uart_cap_t *)ctx;
    if (c->len + 1u < sizeof(c->buf)) {
        c->buf[c->len++] = (char)ch;
        c->buf[c->len]   = '\0';
    }
}

static void run_sbc_frames(jes_system_t *sys, cpu_z80_t *z80, int frames, const char *input) {
    size_t ipos = 0u;
    size_t ilen = input ? strlen(input) : 0u;
    uint32_t line[JES_SCREEN_W];
    for (int f = 0; f < frames; f++) {
        if (f >= 6 && ipos < ilen && (f & 1) == 0) {
            assert(jes_keyboard_push_ascii(sys, (uint8_t)input[ipos++]));
        }
        jes_begin_frame(sys);
        for (uint16_t y = 0; y < 262u; y++) {
            uint32_t z = 0u;
            while (z < 254u) z += cpu_z80_step(z80, sys);
            if (y < JES_SCREEN_H) jes_render_scanline(sys, y, line);
            jes_end_scanline(sys, y);
        }
    }
}

static void test_z80_sbc_dual_uart_and_terminal(void) {
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], rom_img[65536];
    jes_system_t sys;
    cpu_z80_t z80;
    uart_cap_t cap;

    /* A. Intel 8251 ($00/$01) + IM 1 RX Interrupts -> JES Z80 Monitor.z80 */
    FILE *f = fopen("sdcard/roms/JES Z80 Monitor.z80", "rb");
    assert(f != NULL);
    size_t rsz = fread(rom_img, 1, sizeof(rom_img), f);
    fclose(f);
    assert(rsz == 8192u);

    jes_init(&sys, prg, chr);
    memset(&cap, 0, sizeof(cap));
    sys.uart_tx_cb = capture_uart_tx;
    sys.uart_tx_user_data = &cap;
    sys.kbd_connected = true;
    assert(jes_load_z80_sbc_rom(&sys, rom_img, rsz));
    assert(sys.cpu_mode == JES_CPU_MODE_Z80_SBC && sys.sbc_rom_end == 0x2000u);
    cpu_z80_reset(&z80);

    run_sbc_frames(&sys, &z80, 120, "M\r");
    assert(strstr(cap.buf, "JES-01 Z80 SBC MONITOR") != NULL);
    assert(strstr(cap.buf, "56 KB flat RAM verified") != NULL);

    /* Verify P3 Amber CRT scanline renderer draws crisp foreground pixels */
    uint32_t row_px[JES_SCREEN_W];
    int fg_px = 0;
    for (uint16_t y = 8u; y < 96u; y++) {
        jes_render_scanline(&sys, y, row_px);
        for (int x = 2; x < 254; x++) {
            if (row_px[x] == 0xFFFFB830u) fg_px++;
        }
    }
    assert(fg_px > 200);

    /* B. Motorola MC6850 ACIA ($80/$81) + IM 1 RX Interrupts -> JES Z80 Tiny BASIC.z80 */
    f = fopen("sdcard/roms/JES Z80 Tiny BASIC.z80", "rb");
    assert(f != NULL);
    rsz = fread(rom_img, 1, sizeof(rom_img), f);
    fclose(f);
    assert(rsz == 16384u);

    jes_init(&sys, prg, chr);
    memset(&cap, 0, sizeof(cap));
    sys.uart_tx_cb = capture_uart_tx;
    sys.uart_tx_user_data = &cap;
    sys.kbd_connected = true;
    assert(jes_load_z80_sbc_rom(&sys, rom_img, rsz));
    assert(sys.cpu_mode == JES_CPU_MODE_Z80_SBC && sys.sbc_rom_end == 0x4000u);
    cpu_z80_reset(&z80);

    run_sbc_frames(&sys, &z80, 140, "10 PRINT 6*7\rRUN\r");
    assert(strstr(cap.buf, "JES-01 Z80 TINY BASIC") != NULL);
    assert(strstr(cap.buf, "\r\n42\r\n") != NULL);

    printf("  [PASS] RetroShield Z80 SBC: 8251 Monitor (56KB RAM) + MC6850 Tiny BASIC (6*7=42) + CRT OK!\n");

    /* C. Real Z80 CP/M 2.2 Disk Image (256 KB, Virtual FDC $10-$14) + All 5 .COM Languages! */
    static uint8_t cpm_img[262144];
    f = fopen("sdcard/roms/JES CP-M 2.2.z80", "rb");
    assert(f != NULL);
    rsz = fread(cpm_img, 1, sizeof(cpm_img), f);
    fclose(f);
    assert(rsz == 262144u);

    jes_init(&sys, prg, chr);
    memset(&cap, 0, sizeof(cap));
    sys.uart_tx_cb = capture_uart_tx;
    sys.uart_tx_user_data = &cap;
    sys.kbd_connected = true;
    assert(jes_load_z80_sbc_rom(&sys, cpm_img, rsz));
    assert(sys.cpu_mode == JES_CPU_MODE_Z80_SBC && sys.sbc_rom_end == 0u);
    cpu_z80_reset(&z80);

    run_sbc_frames(&sys, &z80, 260,
        "DIR\r"
        "HELLO\r"
        "FORTH\rDEMO\rBYE\r"
    );
    run_sbc_frames(&sys, &z80, 320,
        "LISP\r(DEMO)\r(BYE)\r"
    );
    run_sbc_frames(&sys, &z80, 260,
        "BASIC\rLOAD SINE.BAS\rRUN\rBYE\r"
    );
    run_sbc_frames(&sys, &z80, 160,
        "MON\rQ\r"
        "STAT\r"
    );
    if (!strstr(cap.buf, "JES-01 CP/M 2.2") ||
        !strstr(cap.buf, "Hello from real Z80 CP/M 2.2") ||
        !strstr(cap.buf, "144") ||
        !strstr(cap.buf, "720") ||
        !strstr(cap.buf, "(1 4 9 16 25)") ||
        !strstr(cap.buf, "JES-01 Z80 ASCII WAVE") ||
        !strstr(cap.buf, "JES-01 Z80 MONITOR (CP/M") ||
        !strstr(cap.buf, "TPA: 53K")) {
        fprintf(stderr, "CP/M TEST OUTPUT:\n%s\n", cap.buf);
        assert(false);
    }
    printf("  [PASS] JES CP/M 2.2 (256KB Drive A:): DIR + HELLO + FORTH(144) + LISP(720/MAP) + BASIC(SINE.BAS) + MON + STAT OK!\n");
}

/* 9. Texas Instruments TI-85 Z80 Hardware Mode (128KB Banked ROM, 32KB RAM, 240Hz IM1, 7x8 Keypad, 128x64 LCD) */
static void test_ti85_z80_hardware_mode(void) {
    static uint8_t prg[JES_MAX_PRG_SIZE];
    static uint8_t chr[JES_MAX_CHR_SIZE];
    static uint8_t rom[131072];
    static uint32_t scanline[JES_SCREEN_W];

    FILE *f = fopen("roms/z80_ti85/jes85_grapher_demo.85r", "rb");
    assert(f != NULL);
    size_t rsz = fread(rom, 1, sizeof(rom), f);
    fclose(f);
    assert(rsz == 131072u);

    jes_system_t sys;
    cpu_z80_t z80;
    jes_init(&sys, prg, chr);
    assert(jes_load_ti85_rom(&sys, rom, rsz));
    assert(sys.cpu_mode == JES_CPU_MODE_TI85);
    cpu_z80_reset(&z80);

    /* Boot 12 frames (48 IM 1 timer ticks @ 240 Hz) */
    for (int fr = 0; fr < 12; fr++) {
        jes_begin_frame(&sys);
        for (uint16_t y = 0; y < 262u; y++) {
            uint32_t ts = 0;
            while (ts < 382u) ts += cpu_z80_step(&z80, &sys);
            if (y < JES_SCREEN_H) jes_render_scanline(&sys, y, scanline);
            jes_end_scanline(&sys, y);
        }
    }

    /* Verify Page-3 ROM bank verification ("JS85" LUT), LCD ON, active curve 0, and non-blank LCD */
    assert(sys.wram[0] == 'J' && sys.wram[1] == 'S');
    assert(sys.wram[2] == 1u); /* Port $05 ROM Page 3 signature verified! */
    assert(sys.wram[3] == 0u); /* Initial curve: F1:SIN */
    assert(sys.ti85_lcd_on);
    assert(sys.ti85_lcd_base == 0x3Cu);
    assert(sys.ti85_contrast == 0x16u);

    /* Snapshot LCD pixels for Mode 0 */
    uint8_t lcd_snap0[1024];
    uint32_t lit_px0 = 0;
    memcpy(lcd_snap0, &sys.wram[0x7C00], 1024u);
    for (int i = 0; i < 1024; i++) {
        for (int b = 0; b < 8; b++) if (lcd_snap0[i] & (1u << b)) lit_px0++;
    }
    assert(lit_px0 > 400u && lit_px0 < 4000u);

    /* Press F2 (col 3, row 6) via TI-85 7x8 matrix keypad -> switches plotted curve to Y2=COS(2X)! */
    jes_ti85_set_key(&sys, 3u, 6u, true);
    for (int fr = 0; fr < 20; fr++) {
        jes_begin_frame(&sys);
        for (uint16_t y = 0; y < 262u; y++) {
            uint32_t ts = 0;
            while (ts < 382u) ts += cpu_z80_step(&z80, &sys);
            jes_end_scanline(&sys, y);
        }
    }
    jes_ti85_clear_keys(&sys);
    assert(sys.wram[3] == 1u); /* Curve switched to F2:COS via Port $01 keypad matrix! */
    assert(memcmp(lcd_snap0, &sys.wram[0x7C00], 1024u) != 0);

    /* Verify 2x olive-green LCD scanline produces distinct ink & background tones */
    uint32_t fg_col = 0, bg_col = 0;
    int distinct = 0;
    for (uint16_t y = 24u; y < 152u; y++) {
        jes_render_scanline(&sys, y, scanline);
        for (int x = 0; x < 256; x++) {
            if (bg_col == 0u) bg_col = scanline[x];
            else if (scanline[x] != bg_col) { fg_col = scanline[x]; distinct = 1; }
        }
    }
    assert(distinct == 1 && fg_col != bg_col);

    /* Verify Port $07 link port idle read (0xC3) and [ON] key active-low bit 3 on Port $03 */
    assert(jes_z80_io_read(&sys, 0x07u) == 0xC3u);
    jes_ti85_set_on(&sys, true);
    assert((jes_z80_io_read(&sys, 0x03u) & 0x08u) == 0u);
    jes_ti85_set_on(&sys, false);
    assert((jes_z80_io_read(&sys, 0x03u) & 0x08u) == 0x08u);

    printf("  [PASS] TI-85 Z80 Hardware Mode: 128KB Port $05 paging + 240Hz IM1 + 7x8 keypad (F2) + 2x 128x64 LCD (%u px) OK!\n",
           lit_px0);
}

/* ============================================================================
 * 10. Rev 0.6 Red-Team Regression Tests:
 *     - Physical W65C02S nmi_delay -> >=2-cycle /NMIB hold & k_jes_bios_rom WAI wakeup
 *     - Physical Z84C00 hardware ~M1 INTACK vs IN, SMS IRQs, /NMI pulse & CPU_WHOAMI
 *     - J_ACC Cold-Socket USB-C CC1/CC2 Rd Attach Debouncing & Latched Overcurrent Cutoff
 * ============================================================================ */
static void test_rev06_physical_cpu_signals_and_jacc_cold_socket(void) {
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE];
    jes_system_t sys;

    /* A. Physical W65C02S VBlank nmi_delay pipeline & >= 2 PHI2 cycle /NMIB hold (J01-CRIT-FW3) */
    jes_init(&sys, prg, chr);
    jes_load_bios(&sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));
    cpu_65c02_t c65;
    cpu_65c02_reset(&c65, &sys);

    /* Step k_jes_bios_rom (fills 16KB starfield/UI tilemaps) until it enables VBlank NMI and halts in WAI */
    for (int step = 0; step < 300000 && !c65.wai; step++) {
        cpu_65c02_step(&c65, &sys);
    }
    assert(c65.wai);
    assert((sys.irq_enable & 0x80u) != 0u);

    /* Trigger scanline 241 VBlank entry -> sets sys.nmi_delay = 4 (NOT sys.nmi_pending!) */
    jes_end_scanline(&sys, 241u);
    assert(sys.nmi_delay == 4u && !sys.nmi_pending);

    uint8_t nmi_hold = 0u;
    int low_cycles = 0;
    /* Cycles 1..3: nmi_delay decrements 4->3->2->1 (NMIB stays HIGH) */
    for (int c = 0; c < 3; c++) {
        assert(!jes_hw_65c02_step_nmi(&sys, &nmi_hold));
    }
    /* Cycle 4: nmi_delay reaches 0 -> asserts /NMIB LOW for 3 full PHI2 cycles (>= 2 WDC min!) */
    for (int c = 0; c < 3; c++) {
        assert(jes_hw_65c02_step_nmi(&sys, &nmi_hold));
        low_cycles++;
    }
    assert(low_cycles == 3);
    /* Cycle 7: /NMIB cleanly releases back HIGH. The bus loop makes this call only while the count is not 0! */
    assert(nmi_hold != 0u);
    assert(!jes_hw_65c02_step_nmi(&sys, &nmi_hold));
    assert(nmi_hold == 0u);

    /* B. Physical Z84C00 ~M1 INTACK vs IN, SMS VDP IRQs, /NMI pulse & CPU_WHOAMI (J01-CRIT-FW4) */
    mock_mcp_t hw;
    mock_mcp_reset_hw(&hw);
    jes_mcp23s17_t mcp;
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);

    jes_init(&sys, prg, chr);
    sys.cpu_mode = JES_CPU_MODE_SMS;
    sys.sms_vdp_status = 0x80u; /* SMS VBlank IRQ flag set */
    sys.irq_line_low   = true;
    sys.z80_int_pending = true;

    /* SMS irq_line_low MUST assert Z80 /INT low! */
    assert(jes_hw_z80_irq_low(&sys));

    /* Hardware INTACK (~M1 == 0 on port 0xBF, e.g. PC & 0xFF == 0xBF right after 0xED IM 1!):
     * MUST return 0xFF, clear z80_int_pending, and NEVER perform a side-effecting VDP status read! */
    hw.z80_m1_low = true;
    assert(jes_hw_z80_handle_iorq_read(&mcp, &sys, 0x00BFu) == 0xFFu);
    assert(!sys.z80_int_pending);
    assert((sys.sms_vdp_status & 0x80u) != 0u); /* VDP status NOT corrupted by INTACK! */

    /* Hardware IN A, ($BF) (~M1 == 1): MUST read & clear SMS VDP status flag! */
    hw.z80_m1_low = false;
    assert((jes_hw_z80_handle_iorq_read(&mcp, &sys, 0x00BFu) & 0x80u) != 0u);
    assert((sys.sms_vdp_status & 0x80u) == 0u);

    /* Z80 ~NMI (Pause button): MUST pulse LOW once on U10 GPB6 and release HIGH (never latch forever!) */
    sys.pad_buttons[0] = JES_BTN_START;
    jes_begin_frame(&sys);
    check_one_z80_nmi(&hw, &mcp, &sys);

    /* CPU_WHOAMI (Port $37) while z80_bus_active == true MUST return 0x80 (Z80), not 0x00 (65C02)! */
    sys.cpu_mode = JES_CPU_MODE_DUAL_COOP;
    sys.native_unlocked = true;
    sys.z80_bus_active = true;
    assert(jes_z80_io_read(&sys, 0x0037u) == 0x80u);
    sys.z80_bus_active = false;

    /* C. J_ACC Cold-Socket CC1/CC2 Rd Attach Gating & Latched Fault Cutoff (J01-CRIT-HW7) */
    mock_mcp_reset_hw(&hw);
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    /* Open socket or external 5V USB-C charger (CC1=1, CC2=1) -> VBUS stays strictly OFF! */
    for (int i = 0; i < 10; i++) {
        assert(!jes_mcp_service_acc_port(&mcp));
        assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) == 0u);
    }
    /* Transient 1-tick CC glitch must NOT enable VBUS */
    hw.cc1_rd_attached = true;
    assert(!jes_mcp_service_acc_port(&mcp));
    hw.cc1_rd_attached = false;
    assert(!jes_mcp_service_acc_port(&mcp));
    assert(!mcp.acc_vbus_en);

    /* Genuine 5.1k Rd sink attach on CC2 -> enables VBUS after JES_ACC_DEBOUNCE_TICKS (3 polls) */
    hw.cc2_rd_attached = true;
    assert(!jes_mcp_service_acc_port(&mcp));
    assert(!jes_mcp_service_acc_port(&mcp));
    assert(jes_mcp_service_acc_port(&mcp));
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) != 0u);

    /* Overcurrent ~FLG fault -> cuts VBUS on the VERY FIRST poll and latches off until unplugged! */
    hw.inject_acc_fault = true;
    assert(!jes_mcp_service_acc_port(&mcp));
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) == 0u);
    hw.inject_acc_fault = false; /* AP2171 ~FLG clears once EN=0, but shorted sink is still plugged in! */
    for (int i = 0; i < 5; i++) {
        assert(!jes_mcp_service_acc_port(&mcp));
    }

    /* Unplugging faulty cable (CC1=1, CC2=1 for 3 ticks) clears fault latch; re-plugging works cleanly */
    hw.cc2_rd_attached = false;
    for (int i = 0; i < 3; i++) assert(!jes_mcp_service_acc_port(&mcp));
    assert(!mcp.acc_fault_latched);

    hw.cc1_rd_attached = true;
    assert(!jes_mcp_service_acc_port(&mcp));
    assert(!jes_mcp_service_acc_port(&mcp));
    assert(jes_mcp_service_acc_port(&mcp));

    /* Clean unplug cuts VBUS back to cold-socket 0V */
    hw.cc1_rd_attached = false;
    assert(jes_mcp_service_acc_port(&mcp));
    assert(jes_mcp_service_acc_port(&mcp));
    assert(!jes_mcp_service_acc_port(&mcp));
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) == 0u);

    printf("  [PASS] Rev 0.6 Hardware Signals: W65C02S nmi_delay/WAI, Z80 ~M1 INTACK/SMS IRQ/NMI/WHOAMI & J_ACC CC Rd cold-socket OK!\n");
}

/* ============================================================================
 * 11. FW-NEW-1 & FW-NEW-4 Red-Team Regression Tests:
 *     - Pin-Level Z84C00 Multi-T-State M-Cycle Boundary Completion (no mid-read
 *       D0..D7 tri-stating, no double read-strobe, exact tstate_overrun accounting)
 *     - Active Bus-Servicing ~BUSREQ -> ~BUSACK Drain during Mode 2 Co-Op switches
 *     - Exclusive Core 0 MCP23S17 OLATA/OLATB J_ACC + Dual-CPU Bus Interleaving
 * ============================================================================ */
typedef enum {
    VZ80_MC_M1_READ  = 0, /* 4T: T1, T2, T3 (latch D0..7 on T3 rise/fall), T4 (refresh filtered) */
    VZ80_MC_MEM_READ = 1, /* 3T: T1, T2, T3 (latch D0..7 on T3 fall) */
    VZ80_MC_MEM_WR   = 2, /* 3T: T1, T2 (/WR falls at T2 fall), T3 (write strobe active) */
    VZ80_MC_IO_READ  = 3, /* 4T: T1, T2, TW, T3 (side-effecting port read, latch on T3 fall) */
} vz80_mcycle_kind_t;

typedef struct {
    vz80_mcycle_kind_t kind;
    uint16_t           addr;
    uint8_t            wr_val;
    uint8_t            latched_val;
} vz80_mcycle_desc_t;

typedef struct {
    mock_mcp_t          *hw;
    jes_mcp23s17_t      *mcp;
    jes_system_t        *sys;
    jes_z80_bus_state_t  bus;
    vz80_mcycle_desc_t   prog[16];
    uint32_t             prog_len;
    uint32_t             mc_idx;
    uint32_t             sub_t;       /* 0=before T1, 1=T1, 2=T2, ... */
    bool                 busrq_latched;
    /* Simulated physical RP2350B <-> Z84C00 wires */
    uint16_t             pin_addr;
    uint8_t              pin_z80_data;
    uint8_t              rp_data_out;
    bool                 rp_data_oe;
    bool                 pin_mreq_qual_n;
    bool                 pin_iorq_n;
    bool                 pin_wr_n;
    uint32_t             total_tstates;
} vz80_pin_harness_t;

static void vz80_on_clk_rise(vz80_pin_harness_t *h) {
    if (h->hw->z80_in_busack_hiz) {
        h->pin_mreq_qual_n = true;
        h->pin_iorq_n      = true;
        h->pin_wr_n        = true;
        h->hw->z80_m1_low  = false;
        return;
    }

    vz80_mcycle_desc_t *mc = &h->prog[h->mc_idx % h->prog_len];
    uint32_t total_t = (mc->kind == VZ80_MC_M1_READ || mc->kind == VZ80_MC_IO_READ) ? 4u : 3u;
    h->sub_t++;
    h->pin_addr = mc->addr;

    /* Z84C00 samples ~BUSREQ on the rising edge of the final T-state of the active M-cycle */
    bool busrq_low = (h->hw->regs[MCP23S17_REG_OLATA] & MCP_BIT_Z80_BUSRQ_N) == 0u;
    if (h->sub_t == total_t && busrq_low) {
        h->busrq_latched = true;
    }

    if (mc->kind == VZ80_MC_M1_READ) {
        h->hw->z80_m1_low  = (h->sub_t <= 2u);
        /* M1: /MREQ & /RD low during T2; U8+U9 filters T3-low/T4 DRAM refresh to HIGH! */
        h->pin_mreq_qual_n = !(h->sub_t == 2u);
        h->pin_iorq_n      = true;
        h->pin_wr_n        = true;
        if (h->sub_t == 3u) {
            /* Z84C00 samples M1 opcode on T3 rising edge BEFORE /RD rises! */
            assert(h->rp_data_oe);
            mc->latched_val = h->rp_data_out;
        }
    } else if (mc->kind == VZ80_MC_MEM_READ) {
        h->hw->z80_m1_low  = false;
        h->pin_mreq_qual_n = !(h->sub_t == 2u || h->sub_t == 3u);
        h->pin_iorq_n      = true;
        h->pin_wr_n        = true;
    } else if (mc->kind == VZ80_MC_MEM_WR) {
        h->hw->z80_m1_low  = false;
        /* Z80_MREQ_QUAL_N = /MREQ | (/RD & /WR): goes LOW once /WR falls at T2 fall -> active in T3! */
        h->pin_mreq_qual_n = !(h->sub_t == 3u);
        h->pin_iorq_n      = true;
        h->pin_wr_n        = !(h->sub_t == 3u);
        h->pin_z80_data    = mc->wr_val;
    } else { /* VZ80_MC_IO_READ (4T: T1, T2, TW=3, T3=4) */
        h->hw->z80_m1_low  = false;
        h->pin_mreq_qual_n = true;
        h->pin_iorq_n      = !(h->sub_t >= 2u && h->sub_t <= 4u);
        h->pin_wr_n        = true;
    }
}

static void vz80_on_clk_fall(vz80_pin_harness_t *h) {
    if (h->hw->z80_in_busack_hiz) {
        return;
    }

    vz80_mcycle_desc_t *mc = &h->prog[h->mc_idx % h->prog_len];
    uint32_t total_t = (mc->kind == VZ80_MC_M1_READ || mc->kind == VZ80_MC_IO_READ) ? 4u : 3u;

    /* Z84C00 latches MEM_READ / IO_READ data on the FALLING edge of the final T-state! */
    if ((mc->kind == VZ80_MC_MEM_READ && h->sub_t == 3u) ||
        (mc->kind == VZ80_MC_IO_READ  && h->sub_t == 4u)) {
        /* CRITICAL FW-NEW-1 INVARIANT: RP2350B MUST STILL be driving D0..7 at T3 falling edge! */
        assert(h->rp_data_oe);
        mc->latched_val = h->rp_data_out;
    }

    /* Post-falling-edge Z84C00 strobe transitions */
    if (mc->kind == VZ80_MC_M1_READ) {
        h->pin_mreq_qual_n = !(h->sub_t == 1u || h->sub_t == 2u);
    } else if (mc->kind == VZ80_MC_MEM_READ) {
        h->pin_mreq_qual_n = !(h->sub_t == 1u || h->sub_t == 2u);
    } else if (mc->kind == VZ80_MC_MEM_WR) {
        /* At T2 fall, /WR falls -> Z80_MREQ_QUAL_N goes LOW; at T3 fall, /WR & /MREQ rise! */
        h->pin_mreq_qual_n = !(h->sub_t == 2u);
        h->pin_wr_n        = !(h->sub_t == 2u);
    } else { /* VZ80_MC_IO_READ */
        h->pin_iorq_n      = !(h->sub_t == 2u || h->sub_t == 3u);
    }

    if (h->sub_t == total_t) {
        h->pin_mreq_qual_n = true;
        h->pin_iorq_n      = true;
        h->pin_wr_n        = true;
        h->hw->z80_m1_low  = false;
        h->sub_t           = 0u;
        h->mc_idx++;
        if (h->busrq_latched) {
            h->busrq_latched         = false;
            h->hw->z80_in_busack_hiz = true;
        }
    }
}

static bool vz80_step_one_tstate(vz80_pin_harness_t *h, bool check_low_idle) {
    jes_hw_z80_send_pending_nmi(h->mcp, h->sys); /* Same first step as hw_step_z80_bus_tstate() */

    h->total_tstates++;
    h->hw->z80_clks++;
    vz80_on_clk_rise(h);

    bool mreq_n = h->pin_mreq_qual_n;
    bool iorq_n = h->pin_iorq_n;
    bool wr_n   = h->pin_wr_n;

    if ((!mreq_n && h->bus.prev_mreq_n) ||
        (!iorq_n && h->bus.prev_iorq_n) ||
        (mreq_n && iorq_n && (!h->bus.prev_mreq_n || !h->bus.prev_iorq_n || h->bus.driving_data))) {
        uint8_t wdat = 0u;
        if (jes_hw_z80_is_write_edge(&h->bus, mreq_n, iorq_n, wr_n)) {
            h->rp_data_oe = false;
            wdat = h->pin_z80_data;
        }
        jes_hw_z80_on_clk_high(&h->bus, h->mcp, h->sys, mreq_n, iorq_n, wr_n, h->pin_addr, wdat);
        if (h->bus.driving_data) {
            h->rp_data_out = h->bus.latched_read;
            h->rp_data_oe  = true;
        } else {
            h->rp_data_oe  = false;
        }
    }

    vz80_on_clk_fall(h);

    if (!check_low_idle) {
        return false;
    }
    if (jes_hw_z80_on_clk_low_check_idle(&h->bus, h->pin_mreq_qual_n, h->pin_iorq_n)) {
        h->rp_data_oe = false;
        return true;
    }
    return false;
}

static void vz80_drain_service_cb(void *ctx) {
    vz80_pin_harness_t *h = (vz80_pin_harness_t *)ctx;
    bool prev = h->sys->z80_bus_active;
    h->sys->z80_bus_active = true;
    (void)vz80_step_one_tstate(h, true);
    h->sys->z80_bus_active = prev;
}

static void vz80_run_slice(vz80_pin_harness_t *h, uint32_t requested_tstates) {
    jes_mcp_set_bus_owner(h->mcp, JES_BUS_OWNER_Z80);
    uint32_t target = jes_hw_z80_budget_for_slice(&h->bus, requested_tstates);
    if (target == 0u) return;

    h->sys->z80_bus_active = true;
    uint32_t t = 0u;
    while (true) {
        bool near_end = ((t + 1u) >= target) || h->bus.driving_data;
        bool idle = vz80_step_one_tstate(h, near_end);
        t++;
        if (t >= target && (idle || t >= (target + 16u))) {
            break;
        }
    }
    jes_hw_z80_record_slice_end(&h->bus, target, t);
    if (!h->bus.driving_data) {
        h->rp_data_oe = false;
    }
    h->sys->z80_bus_active = false;
}

static void test_z80_mcycle_boundary_and_coop_interleave(void) {
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE];
    jes_system_t sys;
    jes_init(&sys, prg, chr);
    sys.cpu_mode = JES_CPU_MODE_SMS;
    prg[0x0010] = 0xEDu;
    prg[0x0100] = 0xA5u;
    sys.sms_vdp_status = 0x80u; /* Clear-on-read SMS VDP VBlank flag! */

    mock_mcp_t hw;
    mock_mcp_reset_hw(&hw);
    jes_mcp23s17_t mcp;
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);

    vz80_pin_harness_t h;
    memset(&h, 0, sizeof(h));
    h.hw  = &hw;
    h.mcp = &mcp;
    h.sys = &sys;
    jes_z80_bus_state_reset(&h.bus);
    h.pin_mreq_qual_n = true;
    h.pin_iorq_n      = true;
    h.pin_wr_n        = true;
    jes_mcp_set_z80_service_cb(&mcp, vz80_drain_service_cb, &h);
    jes_mcp_pulse_reset(&mcp, 100u);

    /* Program: 4T M1($0010)->0xED, 3T MEM_RD($0100)->0xA5, 4T IO_RD($00BF)->0x80, 3T MEM_WR($C004)<-0x5C */
    h.prog[0] = (vz80_mcycle_desc_t){ VZ80_MC_M1_READ,  0x0010u, 0x00u, 0x00u };
    h.prog[1] = (vz80_mcycle_desc_t){ VZ80_MC_MEM_READ, 0x0100u, 0x00u, 0x00u };
    h.prog[2] = (vz80_mcycle_desc_t){ VZ80_MC_IO_READ,  0x00BFu, 0x00u, 0x00u };
    h.prog[3] = (vz80_mcycle_desc_t){ VZ80_MC_MEM_WR,   0xC004u, 0x5Cu, 0x00u };
    h.prog_len = 4u;

    /* A. Slice right through the middle of every M-cycle (budget = 2 T-states per call x 7 = 14 T-states!):
     *    Old code truncated D0..D7 mid-read (latching Hi-Z) AND double-read VDP status port $BF (returning 0x00)! */
    for (int slice = 0; slice < 7; slice++) {
        vz80_run_slice(&h, 2u);
        assert(!h.rp_data_oe); /* Cleanly idle at every completed M-cycle boundary! */
    }
    assert(h.total_tstates == 14u);
    assert(h.bus.tstate_overrun == 0u);
    assert(h.prog[0].latched_val == 0xEDu);
    assert(h.prog[1].latched_val == 0xA5u);
    assert(h.prog[2].latched_val == 0x80u); /* Side-effecting port $BF read ONCE -> got 0x80, not 0x00! */
    assert(sys.z80_ram[0x0004] == 0x5Cu);

    /* B. Mode 2 Co-Op ~BUSREQ Drain Mid-M-Cycle (FW-NEW-1):
     *    Advance Z84C00 manually into T1 of MEM_READ($0100), then switch Z80 -> 65C02!
     *    jes_mcp_set_bus_owner MUST drain T2 & T3 via vz80_drain_service_cb with valid D0..7 (0xA5)
     *    until Z84C00 asserts ~BUSACK=0, BEFORE asserting BE_6502=1! */
    prg[0x0100] = 0x3Cu;
    h.mc_idx = 1u; /* VZ80_MC_MEM_READ($0100) */
    h.sub_t  = 0u;
    h.prog[1].latched_val = 0x00u;
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
    (void)vz80_step_one_tstate(&h, false); /* Enters T1 of MEM_READ($0100): /MREQ & /RD now LOW! */
    assert(!h.pin_mreq_qual_n && h.sub_t == 1u);

    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
    assert(h.prog[1].latched_val == 0x3Cu); /* In-flight read completed with 0x3C, NOT Hi-Z garbage! */
    assert(hw.z80_in_busack_hiz && mcp.z80_busack_confirmed);
    assert(!h.rp_data_oe);
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_BE_6502) != 0u);

    /* Also test ~BUSREQ drain starting at T1 of an in-flight MEM_WRITE($C004 <- 0x99)! */
    h.mc_idx = 3u; /* VZ80_MC_MEM_WR($C004) */
    h.sub_t  = 0u;
    h.prog[3].wr_val = 0x99u;
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
    (void)vz80_step_one_tstate(&h, false); /* Enters T1 of MEM_WR($C004) */
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
    assert(sys.z80_ram[0x0004] == 0x99u); /* In-flight write committed cleanly before ~BUSACK=0! */
    assert(hw.z80_in_busack_hiz && mcp.z80_busack_confirmed);

    /* C. FW-NEW-4: Core 0 Interleaved J_ACC Cold-Socket Service + Dual-CPU Co-Op Bus Switching:
     *    Verify ACC_VBUS_EN | LED_ACC and BE_6502 / Z80_BUSRQ_N / CPU_RESB NEVER clobber each other! */
    hw.cc1_rd_attached = true;
    for (int frame = 0; frame < 6; frame++) {
        bool vbus = jes_mcp_service_acc_port(&mcp);
        assert(vbus == (frame >= 2));
        for (int s = 0; s < 8; s++) {
            jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
            uint8_t oa65 = hw.regs[MCP23S17_REG_OLATA];
            assert((oa65 & MCP_BIT_CPU_RESB) != 0u);
            assert((oa65 & MCP_BIT_BE_6502) != 0u);
            assert(((oa65 & MCP_BIT_ACC_VBUS_EN) != 0u) == vbus);

            jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
            uint8_t oaz8 = hw.regs[MCP23S17_REG_OLATA];
            assert((oaz8 & MCP_BIT_CPU_RESB) != 0u);
            assert((oaz8 & MCP_BIT_Z80_BUSRQ_N) != 0u);
            assert(((oaz8 & MCP_BIT_ACC_VBUS_EN) != 0u) == vbus);
        }
    }
    /* Inject ~FLG fault while 65C02 owns bus -> cuts ACC_VBUS_EN without disturbing BE_6502 or CPU_RESB! */
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
    hw.inject_acc_fault = true;
    assert(!jes_mcp_service_acc_port(&mcp));
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_ACC_VBUS_EN) == 0u);
    assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_BE_6502 | MCP_BIT_CPU_RESB)) ==
           (MCP_BIT_BE_6502 | MCP_BIT_CPU_RESB));

    /* D. Z80 ~NMI in the middle of a MEM_READ and again during its ~BUSREQ drain: one pulse per request, the read
     *    still gets its data, and the bus owner and both resets stay as they are */
    assert(hw.z80_nmi_falls == 0u); /* None of the slices, drains and bus switches above gave an NMI */
    h.mc_idx = 1u; /* VZ80_MC_MEM_READ($0100) */
    h.sub_t  = 0u;
    h.prog[1].latched_val = 0x00u;
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
    (void)vz80_step_one_tstate(&h, false); /* T1 */
    sys.z80_nmi_pending = true;
    (void)vz80_step_one_tstate(&h, false); /* T2 */
    assert(hw.z80_nmi_falls == 1u && !sys.z80_nmi_pending);
    check_z80_nmi_idle(&hw);
    assert(h.sub_t == 2u && !h.pin_mreq_qual_n && h.rp_data_oe);

    sys.z80_nmi_pending = true;
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02); /* T3 is clocked by the drain */
    assert(hw.z80_nmi_falls == 2u && !sys.z80_nmi_pending);
    check_z80_nmi_idle(&hw);
    assert(h.prog[1].latched_val == 0x3Cu);
    assert(hw.z80_in_busack_hiz && mcp.z80_busack_confirmed);
    assert((hw.regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB) != 0u);
    assert((hw.regs[MCP23S17_REG_OLATA] & (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N | MCP_BIT_CPU_RESB)) ==
           (MCP_BIT_BE_6502 | MCP_BIT_CPU_RESB));

    printf("  [PASS] FW-NEW-1 & FW-NEW-4: Z80 M-cycle boundary hold, ~BUSREQ active drain & Core 0 MCP interleave OK!\n");
}

/* ============================================================================
 * 12. Rev 0.7: Separate NMI Lines
 *     - Z80_NMI_N (U10 GPB6 -> U1B pin 17, 10k pull-up R72) never goes low by accident: not at power-on, not when
 *       only the RP2350B restarts, not in any reset or bus-owner function
 *     - Each request (SMS Pause button, co-op port $4136) gives exactly one pulse
 *     - CPU_NMIB (GPIO23) now goes to the W65C02S alone and is released again after every NMI by the W65C02S code
 * ============================================================================ */

/* One PHI2 cycle of the NMI part of run_physical_65c02_cycles(), with the same condition. Returns the CPU_NMIB level. */
static bool sim_65c02_nmi_cycle(jes_system_t *sys, uint8_t *nmi_hold, bool level) {
    if ((sys->nmi_delay | *nmi_hold | (uint8_t)sys->nmi_pending) != 0u) {
        return !jes_hw_65c02_step_nmi(sys, nmi_hold);
    }
    return level;
}

static void test_separate_nmi_lines(void) {
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE];
    static const jes_bus_owner_t owners[3] = { JES_BUS_OWNER_NONE, JES_BUS_OWNER_65C02, JES_BUS_OWNER_Z80 };
    jes_system_t sys;
    jes_init(&sys, prg, chr);

    /* A. Power-on: the latch is 1 before the pin becomes an output, so the line never falls */
    mock_mcp_t hw;
    mock_mcp_reset_hw(&hw);
    jes_mcp23s17_t mcp;
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);
    assert(hw.regs[MCP23S17_REG_IODIRB] == 0xBEu); /* GPB0 and GPB6 are the only outputs */
    assert(hw.regs[MCP23S17_REG_OLATB] == 0x40u);  /* Z80 in reset, ESP32 reset latch 0, Z80 ~NMI high */
    assert(hw.z80_nmi_falls == 0u);
    check_z80_nmi_idle(&hw);

    /* An NMI while the Z80 is in reset must not release the reset */
    sys.z80_nmi_pending = true;
    check_one_z80_nmi(&hw, &mcp, &sys);
    assert((hw.regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB) == 0u);

    /* B. No reset or bus-owner function touches the line, with any bus owner */
    const uint32_t falls = hw.z80_nmi_falls;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            jes_mcp_set_bus_owner(&mcp, owners[i]); check_z80_nmi_idle(&hw);
            jes_mcp_set_bus_owner(&mcp, owners[j]); check_z80_nmi_idle(&hw);
        }
        jes_mcp_set_bus_owner(&mcp, owners[i]);     check_z80_nmi_idle(&hw);
        jes_mcp_pulse_reset(&mcp, 100u);            check_z80_nmi_idle(&hw);
        jes_mcp_pulse_w65c02_reset(&mcp, 100u);     check_z80_nmi_idle(&hw);
        jes_mcp_pulse_z80_reset(&mcp, 100u);        check_z80_nmi_idle(&hw);
        jes_mcp_pulse_esp_reset(&mcp, 100u);        check_z80_nmi_idle(&hw);
        jes_mcp_set_acc_vbus(&mcp, true);           check_z80_nmi_idle(&hw);
        jes_mcp_set_acc_vbus(&mcp, false);          check_z80_nmi_idle(&hw);
        (void)jes_mcp_service_acc_port(&mcp);       check_z80_nmi_idle(&hw);
        assert(mcp.owner == owners[i]);

        /* One pulse per request, and the bus keeps its owner */
        sys.z80_nmi_pending = true;
        check_one_z80_nmi(&hw, &mcp, &sys);
        assert(mcp.owner == owners[i]);
    }
    assert(jes_mcp_park_z80_busack(&mcp));          check_z80_nmi_idle(&hw);
    assert(hw.z80_nmi_falls == falls + 3u); /* The three requests and nothing else */

    /* Only the RP2350B restarts, U10 keeps its registers: still no edge */
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);
    check_z80_nmi_idle(&hw);
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80); /* Straight out of reset */
    check_z80_nmi_idle(&hw);
    assert((hw.regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB) != 0u);
    assert(hw.z80_nmi_falls == falls + 3u);

    /* C. SMS Pause button: one NMI per press, none while it is held or let go */
    sys.cpu_mode = JES_CPU_MODE_SMS;
    for (int press = 0; press < 3; press++) {
        sys.pad_buttons[0] = JES_BTN_START;
        jes_begin_frame(&sys);
        check_one_z80_nmi(&hw, &mcp, &sys);
        for (int frame = 0; frame < 5; frame++) {
            jes_begin_frame(&sys);
            assert(!sys.z80_nmi_pending);
        }
        sys.pad_buttons[0] = 0u;
        jes_begin_frame(&sys);
        assert(!sys.z80_nmi_pending);
    }

    /* D. Co-op port $4136: bit 1 is the Z80 NMI, bits 0 (INT) and 2 (reset) are not */
    sys.cpu_mode = JES_CPU_MODE_DUAL_COOP;
    sys.native_unlocked = true;
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
    jes_bus_write(&sys, 0x4136u, 0x05u);
    assert(!sys.z80_nmi_pending);
    for (int i = 0; i < 3; i++) {
        jes_bus_write(&sys, 0x4136u, 0x02u);
        check_one_z80_nmi(&hw, &mcp, &sys);
    }

    /* E. CPU_NMIB: 3 cycles low per NMI, then high again although the bus loop stops calling the helper */
    jes_init(&sys, prg, chr);
    uint8_t nmi_hold = 0u;
    bool level = true;
    int nmib_falls = 0, nmib_low = 0;
    sys.ppu_ctrl = 0x80u;
    jes_end_scanline(&sys, 241u); /* VBlank NMI, through nmi_delay */
    assert(sys.nmi_delay == 4u);
    for (int n = 1; n <= 3; n++) {
        for (int c = 0; c < 20; c++) {
            bool next = sim_65c02_nmi_cycle(&sys, &nmi_hold, level);
            if (level && !next) nmib_falls++;
            if (!next) nmib_low++;
            level = next;
        }
        assert(level && nmib_falls == n && nmib_low == 3 * n);
        /* NMI switched off and on again while the VBlank flag is set: one more NMI at once, without nmi_delay */
        jes_bus_write(&sys, 0x2000u, 0x00u);
        jes_bus_write(&sys, 0x2000u, 0x80u);
        assert(sys.nmi_pending && sys.nmi_delay == 0u);
    }

    printf("  [PASS] Rev 0.7 NMI lines: Z80 ~NMI on U10 GPB6 (%u pulses, one per request), W65C02S ~NMI on GPIO23 released OK!\n",
           hw.z80_nmi_falls);
}

/* ============================================================================
 * 13. The Z80 starts every program at its first byte
 *     After ~RESET the Z84C00 reads one opcode before it honours ~BUSREQ. If that read is not served from memory, the
 *     program goes on at $0001 with a wrong first instruction. However the Z80 gets the bus for the first time after a
 *     reset, its first opcode read has to happen in the bus loop.
 * ============================================================================ */
static void check_z80_owns_fresh_start(const mock_mcp_t *hw, const jes_mcp23s17_t *mcp) {
    assert(mcp->owner == JES_BUS_OWNER_Z80 && !mcp->z80_busack_confirmed);
    assert((hw->regs[MCP23S17_REG_OLATA] & (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_6502 | MCP_BIT_LED_Z80)) ==
           (MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80));
    assert((hw->regs[MCP23S17_REG_OLATB] & MCP_BITB_Z80_RESB) != 0u);
    assert(!hw->z80_floating_op && !hw->z80_in_busack_hiz);
    check_z80_nmi_idle(hw);
}

static void test_z80_first_opcode_after_reset(void) {
    mock_mcp_t hw;
    mock_mcp_reset_hw(&hw);
    jes_mcp23s17_t mcp;
    jes_mcp_init(&mcp, mock_mcp_spi, mock_delay, &hw);
    jes_mcp_set_z80_clock_cb(&mcp, mock_pulse_z80_clk);

    /* A. First use after power-on, without any reset pulse before it */
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
    check_z80_owns_fresh_start(&hw, &mcp);

    /* B. The Z80 owns the bus and both CPUs are reset: SMS, Z80 computer, TI-85, soft reset */
    jes_mcp_pulse_reset(&mcp, 5000u);
    check_z80_owns_fresh_start(&hw, &mcp);
    assert((hw.regs[MCP23S17_REG_OLATA] & MCP_BIT_CPU_RESB) != 0u);

    /* C. The Z80 owns the bus and only it is reset */
    jes_mcp_pulse_z80_reset(&mcp, 50u);
    check_z80_owns_fresh_start(&hw, &mcp);

    /* D. Both CPUs are reset for the 65C02, which gets a parked Z80. The Z80 comes later (co-op games, self-test). */
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_65C02);
    jes_mcp_pulse_reset(&mcp, 5000u);
    assert(mcp.owner == JES_BUS_OWNER_65C02 && mcp.z80_busack_confirmed && hw.z80_in_busack_hiz);
    jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
    check_z80_owns_fresh_start(&hw, &mcp);

    /* E. The same with a reset of the Z80 alone, once with the 65C02 on the bus and once with nobody */
    static const jes_bus_owner_t before[2] = { JES_BUS_OWNER_65C02, JES_BUS_OWNER_NONE };
    for (int i = 0; i < 2; i++) {
        jes_mcp_set_bus_owner(&mcp, before[i]);
        jes_mcp_pulse_z80_reset(&mcp, 50u);
        assert(mcp.owner == before[i]);
        jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
        check_z80_owns_fresh_start(&hw, &mcp);
    }

    /* F. A Z80 that is running already is never reset by a change of the bus owner */
    const uint32_t olatb_writes = hw.olatb_writes;
    for (int i = 0; i < 20; i++) {
        jes_mcp_set_bus_owner(&mcp, (i & 1) ? JES_BUS_OWNER_NONE : JES_BUS_OWNER_65C02);
        jes_mcp_set_bus_owner(&mcp, JES_BUS_OWNER_Z80);
    }
    assert(hw.olatb_writes == olatb_writes);

    printf("  [PASS] Z80 start: first opcode read is served from memory after every kind of reset, no reset while it runs OK!\n");
}

/* ============================================================================
 * 14. HDMI lines: the DMA list plays a correct picture and sound without the CPU
 *     A model of the two DMA channels, the 8-word HSTX FIFO and the HSTX command expander plays the real list. Every
 *     pixel clock is compared with what 640x480p60 asks for.
 * ============================================================================ */
enum { DMA_WORDS = 1, DMA_WORDS_IRQ, DMA_PIXELS, DMA_RESTART };
#define SIM_FIFO      0xF1F0u
#define SIM_PIXEL     0x40000000u /* Marks an RGB565 pixel. TMDS symbols are 30 bits. */
/* Time in 1/5040 us: one 144 MHz clock is 35, one 25.2 MHz pixel is 200 */
#define T_CLK         (5040 / (int)JES_SYS_MHZ)
#define T_PIXEL       200
_Static_assert(5040 % JES_SYS_MHZ == 0, "choose another unit of time");
#define DMA_SWITCH    (30 * T_CLK) /* Loading the next block. About 15 clocks are expected, so this is pessimistic. */
#define DMA_LATENCY   (8 * T_CLK)  /* From a free place in the FIFO to the write that fills it */

typedef struct {
    jes_hdmi_lines_t *l;
    uintptr_t loader;          /* Read address of the loader channel */
    uintptr_t restart_reg;
    bool      irq;
    uint32_t  irq_wait;        /* Blocks until the handler gets to run */
    /* HSTX expander */
    uint32_t  cmd, left;
    bool      want_data;
    uint32_t *out;             /* Symbols of the current line */
    uint32_t  out_n, out_max;
    /* FIFO timing */
    int64_t   t_push, t_need, pop[8], min_slack;
    uint32_t  n_words;
    bool      first_of_block;
} hstx_sim_t;

static void hstx_sim_emit(hstx_sim_t *h, uint32_t sym, uint32_t n) {
    while (n--) { assert(h->out_n < h->out_max); h->out[h->out_n++] = sym; h->t_need += T_PIXEL; }
}

static void hstx_sim_word(hstx_sim_t *h, uint32_t w) {
    /* When could the DMA write this word, and when does the output need it? */
    int64_t t = h->t_push + 2 * T_CLK + (h->first_of_block ? DMA_SWITCH : 0);
    int64_t room = h->pop[h->n_words % 8u] + DMA_LATENCY;
    if (h->n_words >= 8u && room > t) t = room;
    if (h->n_words < 2u) h->t_need = t; /* The very first command waits for its data, before there is a picture */
    else if (h->t_need - t < h->min_slack) h->min_slack = h->t_need - t;
    h->pop[h->n_words % 8u] = h->t_need;
    h->t_push = t;
    h->n_words++;
    h->first_of_block = false;

    if (!h->want_data) {
        h->cmd = w & 0xF000u;
        h->left = w & 0x0FFFu;
        assert((w >> 16) == 0u);
        assert(h->cmd == JES_HSTX_NOP || h->left != 0u);
        h->want_data = (h->cmd != JES_HSTX_NOP);
    } else if (h->cmd == JES_HSTX_RAW_REPEAT) {
        hstx_sim_emit(h, w, h->left);
        h->want_data = false;
    } else if (h->cmd == JES_HSTX_RAW) {
        hstx_sim_emit(h, w, 1u);
        h->want_data = (--h->left != 0u);
    } else {
        assert(h->cmd == JES_HSTX_TMDS && h->left >= 2u);
        hstx_sim_emit(h, SIM_PIXEL | (w & 0xFFFFu), 1u);
        hstx_sim_emit(h, SIM_PIXEL | (w >> 16), 1u);
        h->left -= 2u;
        h->want_data = (h->left != 0u);
    }
}

static uint32_t rnd32(void) {
    static uint32_t x = 2463534242u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x;
}

/* Play one block. Returns true at the end of a line. */
static bool hstx_sim_block(hstx_sim_t *h) {
    const jes_hdmi_seg_t *s = (const jes_hdmi_seg_t *)h->loader;
    h->loader += sizeof(*s);
    if (s->ctrl == DMA_RESTART) {
        assert(s->count == 1u && s->write_addr == (uintptr_t)&h->restart_reg);
        h->loader = *(const uintptr_t *)s->read_addr;
        assert(h->loader == (uintptr_t)&h->l->seg[0]);
        h->t_push += DMA_SWITCH;
        s = (const jes_hdmi_seg_t *)h->loader;
        h->loader += sizeof(*s);
    }
    /* The channel holds its own copy of the block now, but reads the data while it plays. The handler may run right here:
     * at any block, up to 28 lines after its interrupt. */
    const uint32_t slot_seg = (uint32_t)(((uintptr_t)s - (uintptr_t)&h->l->seg[0]) / sizeof(*s));
    const jes_hdmi_seg_t playing = *s;
    s = &playing;
    if (h->irq && h->irq_wait-- == 0u) {
        h->irq = false;
        jes_hdmi_lines_refill(h->l, h->loader);
    }
    assert(s->write_addr == SIM_FIFO && s->count != 0u);
    h->first_of_block = true;
    if (s->ctrl == DMA_PIXELS) {
        const uint16_t *p = (const uint16_t *)s->read_addr;
        for (uint32_t i = 0; i < s->count; i++) hstx_sim_word(h, p[i] * 0x10001u); /* The bus copies the halfword */
    } else {
        const uint32_t *w = (const uint32_t *)s->read_addr;
        for (uint32_t i = 0; i < s->count; i++) hstx_sim_word(h, w[i]);
    }
    if (s->ctrl == DMA_WORDS_IRQ && !h->irq) {
        h->irq = true;
        h->irq_wait = rnd32() % ((JES_HDMI_SLOTS - JES_HDMI_IRQ_LINES) * JES_HDMI_SEGS);
    }
    return slot_seg % JES_HDMI_SEGS == JES_HDMI_SEGS - 1u;
}

static uint32_t sync_symbol(uint32_t line, uint32_t x) {
    bool hsync = x >= 16u && x < 112u;      /* Both are low when active */
    bool vsync = line >= 10u && line < 12u;
    static const uint32_t ctrl[4] = { 0x354u, 0x0ABu, 0x154u, 0x2ABu };
    return ctrl[(vsync ? 0u : 2u) | (hsync ? 0u : 1u)] | (0x354u << 10) | (0x354u << 20);
}

static void check_island_words(const uint32_t *sym, jes_hdmi_packet_t *pkt, bool hsync) {
    uint32_t want[44];
    jes_hdmi_encode_data_island(pkt, hsync, true, want);
    assert(memcmp(sym, want, sizeof(want)) == 0);
}

static void test_hdmi_dma_lines(void) {
    static uint16_t fb[JES_SCREEN_H][JES_SCREEN_W] __attribute__((aligned(4)));
    static jes_hdmi_audio_ring_t ring;
    static jes_hdmi_lines_t l;

    /* A. The fast encoder gives the same words as the normal one: random samples, a whole 192-frame block, ring wrap */
    jes_hdmi_audio_tables_init();
    jes_hdmi_audio_ring_init(&ring);
    uint8_t iec = 0u;
    uint32_t island[44], want[44];
    assert(!jes_hdmi_audio_ring_pop_island(&ring, island));
    for (int i = 0; i < 20000; i++) {
        int16_t pcm[4];
        for (int k = 0; k < 4; k++) pcm[k] = (i < 8) ? (int16_t)(((i >> 1) & 1) ? 0x7FFF : -0x8000) : (int16_t)rnd32();
        jes_hdmi_packet_t pkt;
        jes_hdmi_build_audio_sample_packet(&pkt, pcm, 2u, &iec);
        jes_hdmi_encode_data_island(&pkt, false, true, want);
        assert(jes_hdmi_audio_ring_push(&ring, pcm, 1u) == 1u);
        assert(!jes_hdmi_audio_ring_pop_island(&ring, island)); /* One sample is not enough */
        assert(jes_hdmi_audio_ring_push(&ring, &pcm[2], 1u) == 1u);
        assert(jes_hdmi_audio_ring_pop_island(&ring, island));
        assert(memcmp(island, want, sizeof(want)) == 0);
        assert(jes_hdmi_audio_ring_level(&ring) == 0u && ring.iec_frame_cnt == iec);
    }

    /* B. Play frames. The interrupt is up to 28 lines late, the 4:3 setting and the frame buffer change now and then. */
    for (uint32_t i = 0; i < JES_SCREEN_H * JES_SCREEN_W; i++) fb[0][i] = (uint16_t)rnd32();
    jes_hdmi_audio_ring_init(&ring);
    static int16_t sent[1 << 17][2]; /* Every sample that went into the ring */
    uint32_t n_sent = 0u, n_heard = 0u;
    iec = 0u;

    hstx_sim_t h;
    memset(&h, 0, sizeof(h));
    h.l = &l;
    h.min_slack = INT64_MAX;
    h.loader = (uintptr_t)&l.seg[0];
    const jes_hdmi_dma_t dma = {
        .ctrl_words = DMA_WORDS, .ctrl_words_irq = DMA_WORDS_IRQ, .ctrl_pixels = DMA_PIXELS, .ctrl_restart = DMA_RESTART,
        .fifo_addr = SIM_FIFO, .restart_addr = (uintptr_t)&h.restart_reg,
    };
    jes_hdmi_lines_init(&l, &dma, &fb[0][0], &ring);
    assert(l.frames == 0u && l.next_line == JES_HDMI_SLOTS);

    enum { FRAMES = 24 };
    static uint32_t line_sym[800u + 28u];
    uint32_t islands = 0u, wide_lines = 0u, rows_checked = 0u;
    uint32_t gaps = 0u, last_island = 0u - 1000u;
    int64_t early = 0, late = 0;
    bool prev_wide = false;
    /* The last block of a line also holds the first 28 clocks of the next one. Line 0 has none before it. */
    for (uint32_t x = 0; x < 28u; x++) line_sym[x] = sync_symbol(0u, x);
    h.out = line_sym;
    h.out_n = 28u;
    h.out_max = 828u;
    for (uint32_t n = 0; n < FRAMES * 525u; n++) {
        const uint32_t line = n % 525u;
        if (line % 16u == 0u) { /* Core 0 adds sound, 800 samples in a frame. None in frames 8 and 9. */
            uint32_t frame = n / 525u, add = (frame == 8u || frame == 9u) ? 0u : (line == 512u) ? 32u : 24u;
            if (line == 0u && (frame == 0u || frame == 10u)) add = 256u; /* The main loop fills an empty ring up to this */
            for (uint32_t i = 0; i < add; i++) {
                sent[n_sent][0] = (int16_t)rnd32(); sent[n_sent][1] = (int16_t)rnd32();
                assert(jes_hdmi_audio_ring_push(&ring, sent[n_sent], 1u) == 1u);
                n_sent++;
            }
        }
        if (rnd32() % 700u == 0u) l.wide_4_3 = !l.wide_4_3;

        while (!hstx_sim_block(&h)) {}
        assert(!h.want_data);
        assert(h.out_n == h.out_max);
        const uint32_t *got = line_sym;
        for (uint32_t x = 0; x < 28u; x++) assert(got[x] == sync_symbol(line, x));

        bool vis = line >= 45u, isl = (got[28] >> 10) != (sync_symbol(line, 28u) >> 10);
        assert(!(isl && line >= 10u && line < 12u));
        if (isl) {
            jes_hdmi_packet_t pkt;
            assert(n_heard + 2u <= n_sent);
            jes_hdmi_build_audio_sample_packet(&pkt, sent[n_heard], 2u, &iec);
            check_island_words(&got[28], &pkt, false);
            n_heard += 2u;
            islands++;
            /* How early or late, in 1/32 lines, compared with an even flow. The gap in frame 8 and 9 starts a new flow. */
            int64_t d = (int64_t)n * 32 - (int64_t)n_heard * 21;
            if (n - last_island > 100u) {
                gaps++;
                early = late = d;
            }
            if (d < early) early = d;
            if (d > late) late = d;
            assert(late - early < 5 * 32);
            last_island = n;
        }
        for (uint32_t x = isl ? 72u : 28u; x < (vis ? 150u : 160u); x++) {
            assert(got[x] == sync_symbol(line, x));
        }
        if (!vis) {
            uint32_t x = 160u;
            if (line < 3u) {
                jes_hdmi_packet_t pkt;
                if (line == 0u)      jes_hdmi_build_acr_packet(&pkt, 6144u, 25200u);
                else if (line == 1u) jes_hdmi_build_avi_infoframe(&pkt, true);
                else                 jes_hdmi_build_audio_infoframe(&pkt);
                for (; x < 176u; x++) assert(got[x] == sync_symbol(line, x));
                check_island_words(&got[x], &pkt, true);
                x += 44u;
            }
            for (; x < 800u; x++) assert(got[x] == sync_symbol(line, x));
        } else {
            for (uint32_t x = 150u; x < 158u; x++) assert(got[x] == (0x2ABu | (0x0ABu << 10) | (0x354u << 20)));
            for (uint32_t x = 158u; x < 160u; x++) assert(got[x] == (0x2CCu | (0x133u << 10) | (0x2CCu << 20)));
            const uint16_t *src = fb[(line - 45u) / 2u];
            static const uint8_t five[5] = { 0, 0, 0, 1, 1 };
            bool is11 = true, is43 = true;
            for (uint32_t x = 0; x < 640u; x++) {
                uint32_t a = (x < 64u || x >= 576u) ? 0u : src[(x - 64u) / 2u];
                uint32_t b = src[x / 5u * 2u + five[x % 5u]];
                if (got[160u + x] != (SIM_PIXEL | a)) is11 = false;
                if (got[160u + x] != (SIM_PIXEL | b)) is43 = false;
            }
            assert(is11 != is43);
            if ((line - 45u) & 1u) { assert(is43 == prev_wide); rows_checked++; }
            prev_wide = is43;
            wide_lines += is43;
        }
        if (line == 524u && n > 525u * 2u) { /* New picture between two frames */
            for (uint32_t i = 0; i < 4000u; i++) fb[0][rnd32() % (JES_SCREEN_H * JES_SCREEN_W)] = (uint16_t)rnd32();
        }

        memcpy(line_sym, &line_sym[800], 28u * sizeof(line_sym[0]));
        h.out_n = 28u;
    }
    assert(l.frames >= FRAMES - 1u && l.frames <= FRAMES + 1u);
    assert(wide_lines > 1000u && rows_checked > 1000u);
    assert(h.min_slack > 0); /* The FIFO never ran empty */

    /* C. Two flows of sound, before and after the gap, with 800 samples in every frame */
    assert(gaps == 2u);
    assert(islands > (FRAMES - 3u) * 400u && islands <= FRAMES * 400u);

    printf("  [PASS] HDMI lines: %u frames clock by clock, %u sound packets, interrupt up to 28 lines late, FIFO reserve %d clocks OK!\n",
           (unsigned)FRAMES, islands, (int)(h.min_slack / T_CLK));
}

/* The same list with the 80-column terminal. It comes and goes at any time, in the steps of jes_hstx_show_terminal(). Every
 * frame must be of one kind from top to bottom, and nothing of the terminal may be seen as a picture. */
static void term_types(jes_term80_t *t, uint32_t n) {
    while (n--) (void)jes_term80_putc(t, (rnd32() % 60u == 0u) ? (uint8_t)'\n' : (uint8_t)(' ' + rnd32() % 95u));
}

static void test_hdmi_terminal_lines(void) {
    static uint16_t fb[JES_SCREEN_H][JES_SCREEN_W] __attribute__((aligned(4)));
    static jes_hdmi_audio_ring_t ring;
    static jes_hdmi_lines_t l;
    static jes_term80_t term;
    enum { PICTURE, TO_TERMINAL, TERMINAL, TO_BLACK, TO_PICTURE } step = PICTURE;

    for (uint32_t i = 0; i < JES_SCREEN_H * JES_SCREEN_W; i++) fb[0][i] = (uint16_t)(rnd32() | 1u);
    jes_term80_init(&term, 0u, NULL, NULL);
    term_types(&term, 3000u);
    jes_hdmi_audio_ring_init(&ring);
    hstx_sim_t h;
    memset(&h, 0, sizeof(h));
    h.l = &l;
    h.min_slack = INT64_MAX;
    h.loader = (uintptr_t)&l.seg[0];
    const jes_hdmi_dma_t dma = {
        .ctrl_words = DMA_WORDS, .ctrl_words_irq = DMA_WORDS_IRQ, .ctrl_pixels = DMA_PIXELS, .ctrl_restart = DMA_RESTART,
        .fifo_addr = SIM_FIFO, .restart_addr = (uintptr_t)&h.restart_reg,
    };
    jes_hdmi_lines_init(&l, &dma, &fb[0][0], &ring);

    enum { FRAMES = 90 };
    static uint32_t line_sym[800u + 28u];
    uint32_t before = 0u, kinds[3] = { 0u, 0u, 0u }, last_kind = JES_HDMI_PICTURE, shown = JES_HDMI_PICTURE, changes = 0u;
    bool redraw = false;
    for (uint32_t x = 0; x < 28u; x++) line_sym[x] = sync_symbol(0u, x);
    h.out = line_sym;
    h.out_n = 28u;
    h.out_max = 828u;
    for (uint32_t n = 0; n < FRAMES * 525u; n++) {
        const uint32_t line = n % 525u;
        /* Core 0 */
        const bool new_frames = l.frames - before >= 2u;
        if (step == PICTURE && rnd32() % 2000u == 0u) {
            l.terminal = &term;
            l.show = JES_HDMI_TERMINAL;
            before = l.frames;
            step = TO_TERMINAL;
        } else if (step == TO_TERMINAL && new_frames) {
            memset(fb[JES_HDMI_TERMINAL_ROWS], 0, sizeof(fb) - JES_HDMI_TERMINAL_ROWS * sizeof(fb[0]));
            step = TERMINAL;
        } else if (step == TERMINAL && rnd32() % 2000u == 0u) {
            l.show = JES_HDMI_BLACK;
            before = l.frames;
            step = TO_BLACK;
        } else if (step == TO_BLACK && new_frames) {
            l.terminal = NULL;
            memset(fb, 0, JES_HDMI_TERMINAL_ROWS * sizeof(fb[0]));
            l.show = JES_HDMI_PICTURE;
            before = l.frames;
            step = TO_PICTURE;
        } else if (step == TO_PICTURE && new_frames) {
            step = PICTURE;
            redraw = true;
        }
        if (line == 2u) { /* Nothing visible is prepared now, so the lines can be compared with these */
            term_types(&term, rnd32() % 200u);
            jes_term80_frame(&term);
            if (redraw) for (uint32_t i = 0; i < JES_SCREEN_H * JES_SCREEN_W; i++) fb[0][i] = (uint16_t)(rnd32() | 1u);
            redraw = false;
            if (rnd32() % 4u == 0u) l.wide_4_3 = !l.wide_4_3;
        }

        while (!hstx_sim_block(&h)) {}
        assert(!h.want_data && h.out_n == h.out_max);
        for (uint32_t x = 0; x < ((line >= 45u) ? 150u : 160u); x++) assert(line_sym[x] == sync_symbol(line, x));
        if (line >= 45u) {
            const uint32_t y = line - 45u;
            const uint32_t *got = &line_sym[160];
            uint32_t text[320];
            static const uint8_t five[5] = { 0, 0, 0, 1, 1 };
            bool black = true, terminal = true, is11 = true, is43 = true;
            for (uint32_t x = 150u; x < 158u; x++) assert(line_sym[x] == (0x2ABu | (0x0ABu << 10) | (0x354u << 20)));
            for (uint32_t x = 158u; x < 160u; x++) assert(line_sym[x] == (0x2CCu | (0x133u << 10) | (0x2CCu << 20)));
            jes_term80_draw(&term, y, text);
            const uint16_t *src = fb[y / 2u];
            for (uint32_t x = 0; x < 640u; x++) {
                assert((got[x] & SIM_PIXEL) != 0u);
                const uint32_t p = got[x] & 0xFFFFu;
                if (p != 0u) black = false;
                if (p != ((text[x / 2u] >> ((x & 1u) * 16u)) & 0xFFFFu)) terminal = false;
                if (p != ((x < 64u || x >= 576u) ? 0u : src[(x - 64u) / 2u])) is11 = false;
                if (p != src[x / 5u * 2u + five[x % 5u]]) is43 = false;
            }
            /* What this frame has to be: the handler decides that when it prepares line 0 */
            if (y == 0u) {
                shown = l.showing;
                kinds[shown]++;
                changes += shown != last_kind;
                assert(shown == last_kind || shown == (last_kind + 1u) % 3u); /* Picture, terminal, black, picture */
                last_kind = shown;
            }
            assert((shown == JES_HDMI_TERMINAL) ? terminal : (shown == JES_HDMI_BLACK) ? black : (is11 || is43));
        }
        memcpy(line_sym, &line_sym[800], 28u * sizeof(line_sym[0]));
        h.out_n = 28u;
    }
    assert(kinds[JES_HDMI_PICTURE] > 10u && kinds[JES_HDMI_TERMINAL] > 10u && kinds[JES_HDMI_BLACK] >= 5u && changes > 15u);
    assert(h.min_slack > 0);
    printf("  [PASS] HDMI terminal: %u frames with 80 columns, %u with a picture, %u black, %u changes, FIFO reserve %d clocks OK!\n",
           kinds[JES_HDMI_TERMINAL], kinds[JES_HDMI_PICTURE], kinds[JES_HDMI_BLACK], changes, (int)(h.min_slack / T_CLK));
}

/* ============================================================================
 * 15. Self-test result: every terminal that opens the USB serial port gets it, and the menu shows it
 *     TinyUSB throws away everything that is written before that, which is why printing it once is not enough.
 * ============================================================================ */
static void test_selftest_result_is_seen(void) {
    jes_selftest_report_t rep = {
        .mcp_spi_ok = true, .ap2171_vbus_ok = true, .cpu_65c02_ok = true, .cpu_z80_3v3_ok = true, .z80_io_ok = true,
        .w65c02_observed_val = 0x5Au, .z80_observed_mem_val = 0xC3u, .z80_observed_io_val = 0xC3u,
    };
    jes_psram_info_t ram = { .present = true, .memtest_ok = true, .mfid = 0x0Du, .kgd = 0x5Du, .size_bytes = JES_PSRAM_SIZE };
    char text[JES_SELFTEST_TEXT_SIZE], line[JES_SELFTEST_LINE_SIZE];

    /* The line that docs/flashing-and-bringup.md tells you to look for */
    assert(jes_selftest_describe(&rep, &ram, text, line));
    assert(strcmp(text, "[JES SELFTEST] PASS | U5_PSRAM=1(ID=0D/5D) U10_MCP=1 U11_AP2171=1 "
                        "U1A_65C02=1(0x5A) U1B_Z80_3V3=1(0xC3) Z80_IO=1(0xC3)\r\n") == 0);
    assert(strcmp(line, "SELF-TEST: OK") == 0);

    rep.cpu_z80_3v3_ok = false;
    rep.z80_observed_mem_val = 0x00u;
    assert(!jes_selftest_describe(&rep, &ram, text, line));
    assert(strstr(text, "[JES SELFTEST] CHECK | ") == text && strstr(text, "U1B_Z80_3V3=0(0x00)") != NULL);
    assert(strcmp(line, "CHECK: Z80") == 0);

    /* Everything broken: the longest texts still fit, and the menu line still fits on the screen */
    memset(&rep, 0, sizeof(rep));
    ram = (jes_psram_info_t){ .mfid = 0xFFu, .kgd = 0xFFu };
    assert(!jes_selftest_describe(&rep, &ram, text, line));
    assert(strstr(text, "[JES ERROR] U5 APS6404L QSPI PSRAM init failed (MFID=0xFF KGD=0xFF memtest=0)\r\n") == text);
    assert(strcmp(strrchr(text, ' '), " Z80_IO=0(0x00)\r\n") == 0);
    assert(strcmp(line, "CHECK: PSRAM U10 U11 65C02 Z80 Z80-IO") == 0);
    assert(16u + 6u * strlen(line) <= JES_SCREEN_W);

    /* The terminal opens late, reads slowly, closes, and opens again */
    char got[2u * JES_SELFTEST_TEXT_SIZE] = "";
    size_t n = 0u;
    jes_greeting_t g = { .text = text };
    for (uint32_t ms = 0u; ms < 60000u; ms++) {
        bool open = (ms >= 20000u && ms < 30000u) || (ms >= 30100u && ms < 30205u) || ms >= 45000u;
        if (ms == 30000u) { assert(strcmp(got, text) == 0); n = 0u; } /* All of it, once */
        if (ms == 30205u) { assert(n == 0u); }                       /* Closed before it was ready to read */
        uint32_t room = (ms % 7u == 0u) ? ms % 65u : 0u;
        uint32_t len = jes_greeting_next(&g, open, ms, room);
        assert(len <= room && (open || len == 0u));
        memcpy(&got[n], &text[g.sent], len);
        n += len;
        got[n] = '\0';
        g.sent += len;
    }
    assert(strcmp(got, text) == 0);

    /* The menu shows the line on the console, and nothing changes in the simulator */
    static uint8_t prg[16384], chr[8192];
    static uint32_t before[JES_SCREEN_W * JES_SCREEN_H], after[JES_SCREEN_W * JES_SCREEN_H];
    jes_system_t sys;
    jes_init(&sys, prg, chr);
    for (int hw = 0; hw < 2; hw++) {
        jes_osd_state_t osd;
        jes_osd_init(&osd, hw == 1);
        jes_osd_render_argb(&osd, &sys, before);
        osd.status = line;
        jes_osd_render_argb(&osd, &sys, after);
        int changed = 0;
        for (int i = 0; i < JES_SCREEN_W * JES_SCREEN_H; i++) {
            if (before[i] == after[i]) continue;
            int y = i / JES_SCREEN_W;
            assert(y >= 192 && y < 215); /* Between the last item and the line above the footer */
            changed++;
        }
        assert(hw ? changed > 200 : changed == 0);
    }

    printf("  [PASS] Self-test result: sent to every terminal that opens the port, and shown in the menu OK!\n");
}

/* ============================================================================
 * 16. A game that needs too much time gets fewer processor cycles, not fewer frames
 * ============================================================================ */
static uint32_t pace_frame(jes_pace_t *p, uint32_t other_us, uint32_t ns_65c02, uint32_t ns_z80, uint32_t *cycles) {
    uint64_t ns = 0u;
    *cycles = 0u;
    for (int y = 0; y < 262; y++) {
        uint32_t a = jes_pace_cycles(p, 0u, 227u), b = jes_pace_cycles(p, 1u, 254u);
        ns += (uint64_t)a * ns_65c02 + (uint64_t)b * ns_z80;
        *cycles += a;
    }
    return other_us + (uint32_t)(ns / 1000u);
}

static void test_pace(void) {
    jes_pace_t p;
    uint32_t cycles, us = 0u, late = 0u, lowest = UINT32_MAX;
    jes_pace_init(&p);

    /* Enough time: all cycles, for ever */
    for (int f = 0; f < 200; f++) {
        us = pace_frame(&p, 2000u, 225u, 0u, &cycles);
        assert(cycles == 227u * 262u);
        jes_pace_frame(&p, us, true);
    }

    /* Both processors: 24 ms of work in a frame of 16.7 ms. Two frames are late, then no more. */
    for (int f = 0; f < 600; f++) {
        us = pace_frame(&p, 2500u, 230u, 165u, &cycles);
        jes_pace_frame(&p, us, true);
        if (us > JES_FRAME_US) late = (uint32_t)f + 1u;
        if (f > 60 && cycles < lowest) lowest = cycles;
    }
    assert(late >= 1u && late <= 4u);
    assert(us <= JES_FRAME_US && us > JES_FRAME_US - 1000u); /* and no time is wasted */
    assert(lowest * 100u / (227u * 262u) >= 55u);

    /* Some frames have more work than others: up to 6 % between them. The speed must not run up and down with them. */
    late = 0u;
    for (int f = 0; f < 3000; f++) {
        us = pace_frame(&p, 2500u, 230u, 165u, &cycles);
        us += us * ((uint32_t)f * 7919u % 61u) / 1000u;
        jes_pace_frame(&p, us, true);
        if (us > JES_FRAME_US) late++;
    }
    assert(late <= 3000u * 5u / 100u);

    /* The game needs less again: back to all cycles within 5 seconds */
    for (int f = 0; f < 300; f++) {
        us = pace_frame(&p, 2500u, 200u, 0u, &cycles);
        jes_pace_frame(&p, us, true);
        assert(us <= JES_FRAME_US);
    }
    assert(cycles == 227u * 262u);

    /* A program that counts cycles gets all of them at once, whatever it takes */
    p.speed = JES_PACE_FULL / 2u;
    jes_pace_frame(&p, 30000u, false);
    (void)pace_frame(&p, 0u, 1u, 1u, &cycles);
    assert(cycles == 227u * 262u);

    /* The menu shows it. The three signs of the line that are easy to forget in the font must not come out as a gap. */
    {
        static uint32_t fb[JES_SCREEN_W * JES_SCREEN_H];
        static jes_system_t sys;
        static uint8_t prg[32768], chr[8192];
        jes_init(&sys, prg, chr);
        jes_osd_state_t osd;
        jes_osd_init(&osd, true);
        osd.frame_us = 16340u;
        osd.cpu_percent = 54u;
        jes_osd_render_argb(&osd, &sys, fb);
        const char *line = "SPEED 100%  CPU 54%  TIME USED 98%";
        for (int i = 0; line[i] != 0; i++) {
            int lit = 0;
            for (int y = 51; y < 58; y++) {
                for (int x = 16 + 6 * i; x < 21 + 6 * i; x++) lit += fb[y * JES_SCREEN_W + x] == 0xFF98B4D0u;
            }
            assert((lit != 0) == (line[i] != ' '));
        }
    }

    /* A frame that takes for ever (memory card, debugger) does not stop the processor */
    for (int f = 0; f < 50; f++) jes_pace_frame(&p, UINT32_MAX, true);
    (void)pace_frame(&p, 0u, 1u, 1u, &cycles);
    assert(cycles >= 227u * 262u / 4u - 1u);
    printf("  [PASS] Speed: 60 frames per second when the time is short, all cycles for NES and Master System OK!\n");
}

int main(void) {
    printf("=== JES-01 Rev 0.7 Console Firmware Verification Suite ===\n");
    test_mcp23s17_arbiter();
    test_jacc_end_to_end_cart_launch();
    test_ic_bringup_selftest();
    test_hdmi_audio_encoder();
    test_esp32_spi_ipc_loopback();
    test_shared_osd();
    test_hid_kbd_translator();
    test_z80_sbc_dual_uart_and_terminal();
    test_ti85_z80_hardware_mode();
    test_rev06_physical_cpu_signals_and_jacc_cold_socket();
    test_z80_mcycle_boundary_and_coop_interleave();
    test_separate_nmi_lines();
    test_z80_first_opcode_after_reset();
    test_hdmi_dma_lines();
    test_hdmi_terminal_lines();
    test_selftest_result_is_seen();
    test_pace();
    printf("=== ALL CONSOLE FIRMWARE TESTS PASSED! ===\n");
    return 0;
}
