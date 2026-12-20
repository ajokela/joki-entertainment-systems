/*
 * End-to-End Console Firmware Verification Suite (Rev 0.4)
 *   1. MCP23S17 POR-safe initialization & strict break-before-make 65C02 <-> Z80 arbitration
 *   2. AP2171WG-7 J_ACC overcurrent detection & instant VBUS shutoff
 *   3. Full J_ACC USB-C Host Client <-> SMS/NES Cart Dock <-> jes_chipset.c ROM + SRAM integration
 */

#include "jes_board_rev04.h"
#include "jes_hid_kbd.h"
#include "jes_selftest.h"
#include "jes_hdmi_audio.h"
#include "esp32_ipc_client.h"
#include "jes_esp_ipc.h"
#include "jacc_cart_bridge.h"
#include "jes_chipset.h"
#include "jes_osd.h"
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
    uint8_t sav_bytes[8192];
    bool    bt_pairing;
    bool    corrupt_next_req;
} mock_esp_loopback_t;

static bool lb_scan_sd(void *ctx, uint8_t *cnt, bool *sd_ok) {
    (void)ctx;
    *cnt = 1u;
    *sd_ok = true;
    return true;
}
static bool lb_get_dir(void *ctx, uint8_t idx, jes_dir_entry_t *de) {
    (void)ctx;
    if (idx != 0u) return false;
    memset(de, 0, sizeof(*de));
    de->flags = JES_DIR_SMS;
    de->prg_banks8k = 4u;
    snprintf(de->title, sizeof(de->title), "SMS Emerald Hill Runner");
    return true;
}
static bool lb_open_rom(void *ctx, uint8_t idx, uint32_t *sz, uint8_t *flags) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (idx != 0u) return false;
    *sz = sizeof(lb->rom_bytes);
    *flags = JES_DIR_SMS;
    return true;
}
static uint16_t lb_read_rom(void *ctx, uint32_t off, uint8_t *dst, uint16_t len) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (off >= sizeof(lb->rom_bytes)) return 0u;
    if (off + len > sizeof(lb->rom_bytes)) len = (uint16_t)(sizeof(lb->rom_bytes) - off);
    memcpy(dst, lb->rom_bytes + off, len);
    return len;
}
static uint16_t lb_load_sav(void *ctx, uint8_t rom_idx, uint16_t off, uint8_t *dst, uint16_t len) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (rom_idx != 0u || off + len > sizeof(lb->sav_bytes)) return 0u;
    memcpy(dst, lb->sav_bytes + off, len);
    return len;
}
static uint16_t lb_write_sav(void *ctx, uint8_t rom_idx, uint16_t off, const uint8_t *src, uint16_t len) {
    mock_esp_loopback_t *lb = (mock_esp_loopback_t *)ctx;
    if (rom_idx != 0u || off + len > sizeof(lb->sav_bytes)) return 0u;
    memcpy(lb->sav_bytes + off, src, len);
    return len;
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
        .load_sav = lb_load_sav, .write_sav = lb_write_sav,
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

    /* 2. CRC corruption rejection */
    lb.corrupt_next_req = true;
    bool pairing_out = false;
    assert(!esp_ipc_set_bt_pair(&client, 1u, &pairing_out));

    /* 3. BT_PAIR control (must NOT drop staged kbd_bytes!) */
    assert(esp_ipc_set_bt_pair(&client, 1u, &pairing_out) && pairing_out == true);
    assert(lb.slave.pads.kbd_count == 1u && lb.slave.pads.kbd_bytes[0] == 'X');
    assert(esp_ipc_set_bt_pair(&client, 0u, &pairing_out) && pairing_out == false);
    assert(esp_ipc_poll_pads(&client, &pads));
    assert(pads.kbd_seq == 2u && pads.kbd_count == 1u && pads.kbd_bytes[0] == 'X');
    assert(lb.slave.pads.kbd_count == 0u);

    /* 4. SCAN_SD + GET_DIR_ENTRY + multi-chunk READ_ROM -> jes_system_t */
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], stage[65536];
    jes_system_t sys;
    jes_init(&sys, prg, chr);
    assert(esp_ipc_scan_and_load_dir(&client, &sys));
    assert(sys.bios_rom_count == 1u);
    assert(strcmp(sys.rom_dir[0].title, "SMS Emerald Hill Runner") == 0);
    assert(esp_ipc_load_rom(&client, &sys, 0u, stage, sizeof(stage)));
    assert(sys.cpu_mode == JES_CPU_MODE_SMS);
    assert(memcmp(sys.prg_rom, lb.rom_bytes, sizeof(lb.rom_bytes)) == 0);

    /* 5. WRITE_SAV + LOAD_SAV 8 KB WRAM persistence */
    uint8_t wr_wram[8192], rd_wram[8192];
    for (size_t i = 0; i < sizeof(wr_wram); i++) wr_wram[i] = (uint8_t)((i * 37u) ^ 0x5Au);
    assert(esp_ipc_write_sav(&client, 0u, wr_wram));
    memset(rd_wram, 0, sizeof(rd_wram));
    assert(esp_ipc_load_sav(&client, 0u, rd_wram));
    assert(memcmp(wr_wram, rd_wram, sizeof(wr_wram)) == 0);

    printf("  [PASS] RP2350B <-> ESP32 SPI IPC Loopback: 1-shot pads, CRC guard, SD dir, 32KB ROM & 8KB .sav OK!\n");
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

    printf("  [PASS] Shared Hardware OSD: 7-item navigation, J_ACC action & RGB565 render OK!\n");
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

int main(void) {
    printf("=== JES Phase 0 Rev 0.5 Console Firmware Verification Suite ===\n");
    test_mcp23s17_arbiter();
    test_jacc_end_to_end_cart_launch();
    test_ic_bringup_selftest();
    test_hdmi_audio_encoder();
    test_esp32_spi_ipc_loopback();
    test_shared_osd();
    test_hid_kbd_translator();
    test_z80_sbc_dual_uart_and_terminal();
    test_ti85_z80_hardware_mode();
    printf("=== ALL CONSOLE FIRMWARE TESTS PASSED! ===\n");
    return 0;
}
