/*
 * RP2350B Hardware Abstraction Layer for:
 *   - JES NES 72-Pin USB-C Cart Dock (-DJES_DOCK_TARGET_NES=1)
 *   - JES SMS 50-Pin USB-C Cart Dock (-DJES_DOCK_TARGET_SMS=1)
 */

#include "dock_hw.h"
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"

#if defined(JES_DOCK_TARGET_NES)
#include "nes_bus.pio.h"
#elif defined(JES_DOCK_TARGET_SMS)
#include "sms_bus.pio.h"
#else
#error "Define JES_DOCK_TARGET_NES=1 or JES_DOCK_TARGET_SMS=1"
#endif

/*
 * With U2 (AP2171WG-7) off, +5V_CART drains through one 1k resistor: R21 on the NES dock, R22 on the
 * SMS dock. Worst case (44.6 uF + 20%, 1.01k) it takes 130 ms to fall from 5.5 V to 0.5 V; after
 * 150 ms 0.34 V is left.
 */
#define CART_DRAIN_MS       150u
/* U2 takes 4 to 15 ms to report an overload on ~FLG */
#define CART_FAULT_WAIT_MS  20u

static bool g_powered = false;

static void delay_us_impl(uint32_t us) {
    busy_wait_us_32(us);
}

#if defined(JES_DOCK_TARGET_NES)

static uint32_t g_sm_latch = 0;
static uint32_t g_sm_m2    = 0;
static uint     g_off_m2   = 0;
static bool     g_m2_pio_running = false;
static uint8_t  g_prg_lo = 0xFF, g_prg_hi = 0xFF;
static uint8_t  g_chr_lo = 0xFF, g_chr_hi = 0xFF;

/*
 * The SN74LV8T574PW data sheet has no Ioff (partial power-down) rating, so nothing may feed them
 * through their inputs while they have no supply. LBUS0..7 and LCLK0..3 are held low from before
 * +5V_CART switches off until it is back up and checked.
 */
static void nes_park_latches_low(void) {
    pio_sm_set_enabled(pio0, g_sm_latch, false);
    for (uint u = 0; u < 8; u++) {
        gpio_init(NES_PIN_LBUS_BASE + u);
        gpio_set_dir(NES_PIN_LBUS_BASE + u, GPIO_OUT);
        gpio_put(NES_PIN_LBUS_BASE + u, 0);
    }
    for (uint u = 0; u < 4; u++) {
        gpio_init(NES_PIN_LCLK_CHR_L + u);
        gpio_set_dir(NES_PIN_LCLK_CHR_L + u, GPIO_OUT);
        gpio_put(NES_PIN_LCLK_CHR_L + u, 0);
    }
}

static void nes_unpark_latches_pio(void) {
    for (uint u = 0; u < 8; u++) pio_gpio_init(pio0, NES_PIN_LBUS_BASE + u);
    for (uint u = 0; u < 4; u++) pio_gpio_init(pio0, NES_PIN_LCLK_CHR_L + u);
    pio_sm_set_consecutive_pindirs(pio0, g_sm_latch, NES_PIN_LBUS_BASE, 8, true);
    pio_sm_set_consecutive_pindirs(pio0, g_sm_latch, NES_PIN_LCLK_CHR_L, 4, true);
    pio_sm_clear_fifos(pio0, g_sm_latch);
    pio_sm_set_enabled(pio0, g_sm_latch, true);
}

static inline void nes_set_prg_data_dir(bool out) {
    if (out) {
        gpio_put(NES_PIN_PRG_DIR, 1); /* A->B (3.3V -> 5V) */
        busy_wait_at_least_cycles(4u); /* SN74LXC8T245 lets go of the 3.3V side within 19ns */
        for (uint u = 0; u < 8; u++) gpio_set_dir(NES_PIN_PRG_D_BASE + u, GPIO_OUT);
    } else {
        for (uint u = 0; u < 8; u++) gpio_set_dir(NES_PIN_PRG_D_BASE + u, GPIO_IN);
        gpio_put(NES_PIN_PRG_DIR, 0); /* B->A (5V -> 3.3V) */
    }
}

static inline void nes_set_chr_data_dir(bool out) {
    if (out) {
        gpio_put(NES_PIN_CHR_DIR, 1);
        busy_wait_at_least_cycles(4u);
        for (uint u = 0; u < 8; u++) gpio_set_dir(NES_PIN_CHR_D_BASE + u, GPIO_OUT);
    } else {
        for (uint u = 0; u < 8; u++) gpio_set_dir(NES_PIN_CHR_D_BASE + u, GPIO_IN);
        gpio_put(NES_PIN_CHR_DIR, 0);
    }
}

static inline void nes_latch_byte(uint8_t idx, uint8_t val) {
    uint32_t word = (uint32_t)val | ((uint32_t)(idx & 3u) << 8);
    pio_sm_put_blocking(pio0, g_sm_latch, word);
    while (!pio_sm_is_tx_fifo_empty(pio0, g_sm_latch)) {
        tight_loop_contents();
    }
    /* Worst-case idx=3 takes 10 PIO clocks (20 clk_sys = 133.3 ns @ 150 MHz); wait >= 28 cycles (186.7 ns) */
    busy_wait_at_least_cycles(28u);
}

static inline void nes_set_prg_addr(uint16_t addr) {
    uint8_t lo = (uint8_t)(addr & 0xFFu);
    uint8_t hi = (uint8_t)((addr >> 8) & 0x7Fu); /* A8..A14; bit 7 = CIC_TO_PAK=0 */
    if (lo != g_prg_lo) { nes_latch_byte(2, lo); g_prg_lo = lo; }
    if (hi != g_prg_hi) { nes_latch_byte(3, hi); g_prg_hi = hi; }
}

static inline void nes_set_chr_addr(uint16_t addr) {
    uint8_t lo = (uint8_t)(addr & 0xFFu);
    uint8_t a13 = (uint8_t)((addr >> 13) & 1u);
    uint8_t na13 = (uint8_t)(a13 ^ 1u);
    /* U9 bit0..5 = CHR_A8..13, bit6 = CHR_/A13, bit7 = CIC_RST (0) */
    uint8_t hi = (uint8_t)(((addr >> 8) & 0x3Fu) | (na13 << 6));
    if (lo != g_chr_lo) { nes_latch_byte(0, lo); g_chr_lo = lo; }
    if (hi != g_chr_hi) { nes_latch_byte(1, hi); g_chr_hi = hi; }
}

static inline void nes_m2_pio_stop(void) {
    if (!g_m2_pio_running) return;
    pio_sm_set_enabled(pio0, g_sm_m2, false);
    gpio_put(NES_PIN_M2, 0);
    gpio_set_dir(NES_PIN_M2, GPIO_OUT);
    gpio_set_function(NES_PIN_M2, GPIO_FUNC_SIO);
    gpio_put(NES_PIN_M2, 0);
    busy_wait_at_least_cycles(24u);
    g_m2_pio_running = false;
}

static void nes_m2_pio_start(void) {
    if (!g_powered || g_m2_pio_running) return;
    /* Park bus in benign read-idle state (A14=0, A13=0, /ROMSEL=1, PRG_RW=1) so free-running
     * 1.789773 MHz M2 keeps MMC5/multicart watchdogs alive without selecting ROM or $6000 WRAM! */
    nes_set_prg_data_dir(false);
    gpio_put(NES_PIN_PRG_RW, 1);
    gpio_put(NES_PIN_PRG_CE_N, 1);
    nes_set_prg_addr(0x0000u);
    pio_sm_set_consecutive_pindirs(pio0, g_sm_m2, NES_PIN_M2, 1, true);
    pio_gpio_init(pio0, NES_PIN_M2);
    pio_sm_exec(pio0, g_sm_m2, pio_encode_jmp(g_off_m2));
    pio_sm_set_enabled(pio0, g_sm_m2, true);
    g_m2_pio_running = true;
}

static jes_dock_type_t nes_get_type(void) { return JES_DOCK_TYPE_NES_72PIN; }

static void nes_init_hw(void) {
    /* Safe boot state: power OFF, all buffers Hi-Z */
    gpio_init(NES_PIN_CART_PWR_EN); gpio_set_dir(NES_PIN_CART_PWR_EN, GPIO_OUT); gpio_put(NES_PIN_CART_PWR_EN, 0);
    /* Level before direction: after a quick reset +5V_CART is still up, so the buffers must not switch on even briefly */
    gpio_init(NES_PIN_CART_OE_N);   gpio_put(NES_PIN_CART_OE_N, 1);   gpio_set_dir(NES_PIN_CART_OE_N, GPIO_OUT);
    gpio_init(NES_PIN_CART_FAULT_N); gpio_set_dir(NES_PIN_CART_FAULT_N, GPIO_IN); gpio_pull_up(NES_PIN_CART_FAULT_N);
    gpio_init(NES_PIN_BTN_ACTION_N); gpio_set_dir(NES_PIN_BTN_ACTION_N, GPIO_IN); gpio_pull_up(NES_PIN_BTN_ACTION_N);
    gpio_init(NES_PIN_LED_ACT);     gpio_set_dir(NES_PIN_LED_ACT, GPIO_OUT);     gpio_put(NES_PIN_LED_ACT, 0);
    gpio_init(NES_PIN_LED_ERR);     gpio_set_dir(NES_PIN_LED_ERR, GPIO_OUT);     gpio_put(NES_PIN_LED_ERR, 0);

    gpio_init(NES_PIN_CHR_DIR); gpio_set_dir(NES_PIN_CHR_DIR, GPIO_OUT); gpio_put(NES_PIN_CHR_DIR, 0);
    gpio_init(NES_PIN_PRG_DIR); gpio_set_dir(NES_PIN_PRG_DIR, GPIO_OUT); gpio_put(NES_PIN_PRG_DIR, 0);

    for (uint u = 0; u < 8; u++) {
        gpio_init(NES_PIN_CHR_D_BASE + u); gpio_set_dir(NES_PIN_CHR_D_BASE + u, GPIO_IN);
        gpio_init(NES_PIN_PRG_D_BASE + u); gpio_set_dir(NES_PIN_PRG_D_BASE + u, GPIO_IN);
    }
    for (uint u = NES_PIN_CTRL_BASE; u < NES_PIN_CTRL_BASE + 8; u++) {
        gpio_init(u); gpio_set_dir(u, GPIO_OUT); gpio_put(u, 1);
    }
    gpio_put(NES_PIN_M2, 0);
    gpio_put(NES_PIN_CLK, 0);
    gpio_put(NES_PIN_CIC_CLK, 0);

    for (uint u = NES_PIN_IRQ_N; u <= NES_PIN_CIC_MB; u++) {
        gpio_init(u); gpio_set_dir(u, GPIO_IN);
    }

    /* Configure PIO0 SM0 for ultra-fast 74LV8T574 latch writes, then park LOW while +5V_CART=0V */
    uint off = pio_add_program(pio0, &nes_latch_write_program);
    g_sm_latch = pio_claim_unused_sm(pio0, true);
    pio_sm_config c = nes_latch_write_program_get_default_config(off);
    sm_config_set_out_pins(&c, NES_PIN_LBUS_BASE, 8);
    sm_config_set_sideset_pins(&c, NES_PIN_LCLK_CHR_L);
    sm_config_set_clkdiv(&c, 2.0f); /* 75 MHz PIO clock -> ~13.3ns setup/hold */
    pio_sm_init(pio0, g_sm_latch, off, &c);
    nes_park_latches_low();

    /* Configure PIO0 SM1 for 1.789773 MHz 62.5%-duty M2 keepalive clock between USB frames */
    g_off_m2 = pio_add_program(pio0, &nes_m2_clock_program);
    g_sm_m2 = pio_claim_unused_sm(pio0, true);
    pio_sm_config cm2 = nes_m2_clock_program_get_default_config(g_off_m2);
    sm_config_set_sideset_pins(&cm2, NES_PIN_M2);
    float m2_div = (float)clock_get_hz(clk_sys) / (16.0f * 1789773.0f);
    sm_config_set_clkdiv(&cm2, m2_div);
    pio_sm_init(pio0, g_sm_m2, g_off_m2, &cm2);
    pio_sm_set_enabled(pio0, g_sm_m2, false);
    g_m2_pio_running = false;
}

static bool nes_is_powered(void) { return g_powered; }
static bool nes_is_fault(void) { return !gpio_get(NES_PIN_CART_FAULT_N); }
static bool nes_btn_pressed(void) { return !gpio_get(NES_PIN_BTN_ACTION_N); }
static void nes_set_leds(bool act, bool err) {
    gpio_put(NES_PIN_LED_ACT, act ? 1 : 0);
    gpio_put(NES_PIN_LED_ERR, err ? 1 : 0);
}

/* Everything at rest: enables high, M2 low, latches off with their inputs low, data pins as inputs */
static void nes_bus_idle(void) {
    nes_m2_pio_stop();
    gpio_put(NES_PIN_PRG_CE_N, 1);
    gpio_put(NES_PIN_PRG_RW, 1);
    gpio_put(NES_PIN_M2, 0);
    gpio_put(NES_PIN_CHR_RD_N, 1);
    gpio_put(NES_PIN_CHR_WR_N, 1);
    gpio_put(NES_PIN_LATCH_OE_N, 1);
    busy_wait_us_32(10);
    nes_park_latches_low();
    g_prg_lo = g_prg_hi = g_chr_lo = g_chr_hi = 0xFF;
    nes_set_prg_data_dir(false);
    nes_set_chr_data_dir(false);
}

/* The buffers keep driving the idle levels until +5V_CART has drained, so a cartridge with a save
 * battery never sees its /CE, /WR or M2 lines float. */
static void nes_power_off(void) {
    nes_bus_idle();
    gpio_put(NES_PIN_CART_PWR_EN, 0);
    g_powered = false;
    busy_wait_ms(CART_DRAIN_MS);
    gpio_put(NES_PIN_CART_OE_N, 1);
}

static bool nes_power_fault(void) {
    nes_set_leds(false, true);
    nes_power_off();
    return false;
}

static bool nes_power_set(bool enable) {
    if (!enable) {
        nes_power_off();
        return true;
    }

    /* Buffers on before the supply: the outputs of the SN74LXC8T245 stay off while its 5 V side has
     * no supply and then rise with it. Its data sheet allows the two supplies in any order. */
    nes_bus_idle();
    gpio_put(NES_PIN_CART_OE_N, 0);
    gpio_put(NES_PIN_CART_PWR_EN, 1);
    busy_wait_ms(CART_FAULT_WAIT_MS);
    if (nes_is_fault()) return nes_power_fault();

    nes_unpark_latches_pio();
    nes_set_prg_addr(0x8000u);
    nes_set_chr_addr(0x0000u);
    gpio_put(NES_PIN_LATCH_OE_N, 0);
    g_powered = true;
    nes_m2_pio_start();

    /* Look again with the latches on and M2 running: an overload that starts now needs the same time */
    busy_wait_ms(CART_FAULT_WAIT_MS);
    if (nes_is_fault()) return nes_power_fault();
    return true;
}

static uint8_t nes_prg_read(uint16_t addr) {
    nes_m2_pio_stop();
    nes_set_prg_data_dir(false);
    gpio_put(NES_PIN_PRG_RW, 1);
    gpio_put(NES_PIN_M2, 0);
    gpio_put(NES_PIN_PRG_CE_N, 1);
    nes_set_prg_addr(addr);
    busy_wait_at_least_cycles(30u); /* ~200ns address setup */
    if (addr & 0x8000u) {
        /* Strictly bracket M2=1 inside /ROMSEL=0 so (M2==1 && /ROMSEL==1) NEVER pulses! */
        gpio_put(NES_PIN_PRG_CE_N, 0);
        busy_wait_at_least_cycles(3u);
        gpio_put(NES_PIN_M2, 1);
        busy_wait_at_least_cycles(55u); /* ~367ns ROM access time (safe for 250ns mask ROMs) */
        uint8_t val = (uint8_t)((gpio_get_all64() >> NES_PIN_PRG_D_BASE) & 0xFFu);
        gpio_put(NES_PIN_M2, 0);
        busy_wait_at_least_cycles(3u);
        gpio_put(NES_PIN_PRG_CE_N, 1);
        return val;
    } else {
        gpio_put(NES_PIN_M2, 1);
        busy_wait_at_least_cycles(55u);
        uint8_t val = (uint8_t)((gpio_get_all64() >> NES_PIN_PRG_D_BASE) & 0xFFu);
        gpio_put(NES_PIN_M2, 0);
        busy_wait_at_least_cycles(3u);
        return val;
    }
}

static void nes_prg_write(uint16_t addr, uint8_t val) {
    nes_m2_pio_stop();
    gpio_put(NES_PIN_M2, 0);
    gpio_put(NES_PIN_PRG_CE_N, 1);
    nes_set_prg_addr(addr);
    gpio_put(NES_PIN_PRG_RW, 0);
    nes_set_prg_data_dir(true);
    for (uint u = 0; u < 8; u++) gpio_put(NES_PIN_PRG_D_BASE + u, (val >> u) & 1u);
    busy_wait_at_least_cycles(30u);
    if (addr & 0x8000u) {
        /* CRITICAL SAVE SAFETY (J01-CRIT-FW6): Bracket M2=1 strictly inside /ROMSEL=0
         * (/ROMSEL=0 -> M2=1 -> M2=0 -> /ROMSEL=1) so (M2==1 && /ROMSEL==1 && A14==1 && A13==1 && RW==0)
         * NEVER glitches $6000-$7FFF battery-backed 6264 WRAM during $E000-$FFFF mapper writes! */
        gpio_put(NES_PIN_PRG_CE_N, 0);
        busy_wait_at_least_cycles(3u);
        gpio_put(NES_PIN_M2, 1);
        busy_wait_at_least_cycles(55u);
        gpio_put(NES_PIN_M2, 0);
        busy_wait_at_least_cycles(3u);
        gpio_put(NES_PIN_PRG_CE_N, 1);
    } else {
        gpio_put(NES_PIN_M2, 1);
        busy_wait_at_least_cycles(55u);
        gpio_put(NES_PIN_M2, 0);
    }
    busy_wait_at_least_cycles(3u);
    gpio_put(NES_PIN_PRG_RW, 1);
    nes_set_prg_data_dir(false);
}

static uint8_t nes_chr_read(uint16_t addr) {
    nes_set_chr_data_dir(false);
    gpio_put(NES_PIN_CHR_WR_N, 1);
    nes_set_chr_addr(addr);
    busy_wait_at_least_cycles(25);
    gpio_put(NES_PIN_CHR_RD_N, 0);
    busy_wait_at_least_cycles(55);
    uint8_t val = (uint8_t)(gpio_get_all() & 0xFFu);
    gpio_put(NES_PIN_CHR_RD_N, 1);
    return val;
}

static void nes_chr_write(uint16_t addr, uint8_t val) {
    gpio_put(NES_PIN_CHR_RD_N, 1);
    nes_set_chr_addr(addr);
    nes_set_chr_data_dir(true);
    for (uint u = 0; u < 8; u++) gpio_put(NES_PIN_CHR_D_BASE + u, (val >> u) & 1u);
    busy_wait_at_least_cycles(25);
    gpio_put(NES_PIN_CHR_WR_N, 0);
    busy_wait_at_least_cycles(55);
    gpio_put(NES_PIN_CHR_WR_N, 1);
    nes_set_chr_data_dir(false);
}

static uint8_t nes_sense_pins(uint16_t chr_addr) {
    nes_set_chr_addr(chr_addr);
    busy_wait_at_least_cycles(30);
    uint8_t s = 0;
    if (gpio_get(NES_PIN_CIRAM_A10))  s |= 0x01u;
    if (gpio_get(NES_PIN_CIRAM_CE_N)) s |= 0x02u;
    if (gpio_get(NES_PIN_IRQ_N))      s |= 0x04u;
    return s;
}

static void nes_m2_idle_cycles(uint32_t count) {
    nes_m2_pio_stop();
    gpio_put(NES_PIN_PRG_RW, 1);
    gpio_put(NES_PIN_PRG_CE_N, 1);
    for (uint32_t i = 0; i < count; i++) {
        gpio_put(NES_PIN_M2, 1); busy_wait_at_least_cycles(52u);
        gpio_put(NES_PIN_M2, 0); busy_wait_at_least_cycles(32u);
    }
}

static const jes_dock_hal_t g_rp2350_hal = {
    .get_dock_type      = nes_get_type,
    .init               = nes_init_hw,
    .power_set          = nes_power_set,
    .is_powered         = nes_is_powered,
    .is_fault           = nes_is_fault,
    .button_pressed     = nes_btn_pressed,
    .set_leds           = nes_set_leds,
    .delay_us           = delay_us_impl,
    .on_bus_idle        = nes_m2_pio_start,
    .nes_prg_read       = nes_prg_read,
    .nes_prg_write      = nes_prg_write,
    .nes_chr_read       = nes_chr_read,
    .nes_chr_write      = nes_chr_write,
    .nes_sense_pins     = nes_sense_pins,
    .nes_m2_idle_cycles = nes_m2_idle_cycles,
};

#elif defined(JES_DOCK_TARGET_SMS)

static inline void sms_set_data_dir(bool out) {
    if (out) {
        gpio_put(SMS_PIN_DATA_DIR, 1);
        busy_wait_at_least_cycles(4u); /* SN74LXC8T245 lets go of the 3.3V side within 19ns */
        for (uint u = 0; u < 8; u++) gpio_set_dir(SMS_PIN_D_BASE + u, GPIO_OUT);
    } else {
        for (uint u = 0; u < 8; u++) gpio_set_dir(SMS_PIN_D_BASE + u, GPIO_IN);
        gpio_put(SMS_PIN_DATA_DIR, 0);
    }
}

static inline void sms_set_addr(uint16_t addr) {
    for (uint u = 0; u < 8; u++) {
        gpio_put(SMS_PIN_A_LO_BASE + u, (addr >> u) & 1u);
        gpio_put(SMS_PIN_A_HI_BASE + u, (addr >> (u + 8)) & 1u);
    }
}

static jes_dock_type_t sms_get_type(void) { return JES_DOCK_TYPE_SMS_50PIN; }

static void sms_init_hw(void) {
    gpio_init(SMS_PIN_CART_PWR_EN); gpio_set_dir(SMS_PIN_CART_PWR_EN, GPIO_OUT); gpio_put(SMS_PIN_CART_PWR_EN, 0);
    /* Level before direction: after a quick reset +5V_CART is still up, so the buffers must not switch on even briefly */
    gpio_init(SMS_PIN_CART_OE_N);   gpio_put(SMS_PIN_CART_OE_N, 1);   gpio_set_dir(SMS_PIN_CART_OE_N, GPIO_OUT);
    gpio_init(SMS_PIN_CART_FAULT_N); gpio_set_dir(SMS_PIN_CART_FAULT_N, GPIO_IN); gpio_pull_up(SMS_PIN_CART_FAULT_N);
    gpio_init(SMS_PIN_BTN_ACTION_N); gpio_set_dir(SMS_PIN_BTN_ACTION_N, GPIO_IN); gpio_pull_up(SMS_PIN_BTN_ACTION_N);
    gpio_init(SMS_PIN_LED_ACT);     gpio_set_dir(SMS_PIN_LED_ACT, GPIO_OUT);     gpio_put(SMS_PIN_LED_ACT, 0);
    gpio_init(SMS_PIN_LED_ERR);     gpio_set_dir(SMS_PIN_LED_ERR, GPIO_OUT);     gpio_put(SMS_PIN_LED_ERR, 0);
    gpio_init(SMS_PIN_DATA_DIR);    gpio_set_dir(SMS_PIN_DATA_DIR, GPIO_OUT);    gpio_put(SMS_PIN_DATA_DIR, 0);

    for (uint u = SMS_PIN_CONT; u <= SMS_PIN_NMI_N; u++) { gpio_init(u); gpio_set_dir(u, GPIO_IN); }
    for (uint u = SMS_PIN_IORQ_N; u <= SMS_PIN_RFSH_N; u++) { gpio_init(u); gpio_set_dir(u, GPIO_OUT); gpio_put(u, 1); }
    for (uint u = 0; u < 8; u++) {
        gpio_init(SMS_PIN_A_LO_BASE + u); gpio_set_dir(SMS_PIN_A_LO_BASE + u, GPIO_OUT); gpio_put(SMS_PIN_A_LO_BASE + u, 0);
        gpio_init(SMS_PIN_A_HI_BASE + u); gpio_set_dir(SMS_PIN_A_HI_BASE + u, GPIO_OUT); gpio_put(SMS_PIN_A_HI_BASE + u, 0);
        gpio_init(SMS_PIN_D_BASE + u);    gpio_set_dir(SMS_PIN_D_BASE + u, GPIO_IN);
        gpio_init(SMS_PIN_CTL_BASE + u);  gpio_set_dir(SMS_PIN_CTL_BASE + u, GPIO_OUT);  gpio_put(SMS_PIN_CTL_BASE + u, 1);
    }
    gpio_put(SMS_PIN_RST_N, 0);

    /* PIO0 SM0: Clean 3.579545 MHz Z80 clock on SMS_CLK (GPIO4) */
    uint off = pio_add_program(pio0, &sms_master_clock_program);
    uint sm = pio_claim_unused_sm(pio0, true);
    pio_sm_config c = sms_master_clock_program_get_default_config(off);
    sm_config_set_sideset_pins(&c, SMS_PIN_CLK);
    float div = (float)clock_get_hz(clk_sys) / (4.0f * 3579545.0f);
    sm_config_set_clkdiv(&c, div);
    pio_gpio_init(pio0, SMS_PIN_CLK);
    pio_sm_set_consecutive_pindirs(pio0, sm, SMS_PIN_CLK, 1, true);
    pio_sm_init(pio0, sm, off, &c);
    pio_sm_set_enabled(pio0, sm, true);
}

static bool sms_is_powered(void) { return g_powered; }
static bool sms_is_fault(void) { return !gpio_get(SMS_PIN_CART_FAULT_N); }
static bool sms_btn_pressed(void) { return !gpio_get(SMS_PIN_BTN_ACTION_N); }
static void sms_set_leds(bool act, bool err) {
    gpio_put(SMS_PIN_LED_ACT, act ? 1 : 0);
    gpio_put(SMS_PIN_LED_ERR, err ? 1 : 0);
}

/* Everything at rest: enables high, reset low, data pins as inputs. IORQ, M1 and RFSH stay high from
 * init on, and SMS_CLK keeps running, as on a real Master System. */
static void sms_bus_idle(void) {
    gpio_put(SMS_PIN_WR_N, 1);
    gpio_put(SMS_PIN_RD_N, 1);
    gpio_put(SMS_PIN_MREQ_N, 1);
    gpio_put(SMS_PIN_CE_N, 1);
    gpio_put(SMS_PIN_M07_N, 1);
    gpio_put(SMS_PIN_M8B_N, 1);
    gpio_put(SMS_PIN_MCF_N, 1);
    gpio_put(SMS_PIN_RST_N, 0);
    busy_wait_us_32(10);
    sms_set_data_dir(false);
}

/* The buffers keep driving the idle levels until +5V_CART has drained, so a cartridge with a save
 * battery never sees its /CE, /WR or reset lines float. */
static void sms_power_off(void) {
    sms_bus_idle();
    gpio_put(SMS_PIN_CART_PWR_EN, 0);
    g_powered = false;
    busy_wait_ms(CART_DRAIN_MS);
    gpio_put(SMS_PIN_CART_OE_N, 1);
}

static bool sms_power_fault(void) {
    sms_set_leds(false, true);
    sms_power_off();
    return false;
}

static bool sms_power_set(bool enable) {
    if (!enable) {
        sms_power_off();
        return true;
    }

    /* Buffers on before the supply: the outputs of the SN74LXC8T245 stay off while its 5 V side has
     * no supply and then rise with it. Its data sheet allows the two supplies in any order. */
    sms_bus_idle();
    gpio_put(SMS_PIN_CART_OE_N, 0);
    gpio_put(SMS_PIN_CART_PWR_EN, 1);
    busy_wait_ms(CART_FAULT_WAIT_MS);
    if (sms_is_fault()) return sms_power_fault();

    gpio_put(SMS_PIN_RST_N, 1);
    g_powered = true;

    /* Look again with the cartridge out of reset: an overload that starts now needs the same time */
    busy_wait_ms(CART_FAULT_WAIT_MS);
    if (sms_is_fault()) return sms_power_fault();
    return true;
}

static void sms_assert_region_enables(uint16_t addr) {
    gpio_put(SMS_PIN_MREQ_N, 0);
    if (addr < 0x8000u) {
        gpio_put(SMS_PIN_CE_N, 0);
        gpio_put(SMS_PIN_M07_N, 0);
    } else if (addr < 0xC000u) {
        gpio_put(SMS_PIN_CE_N, 0);
        gpio_put(SMS_PIN_M8B_N, 0);
    } else {
        gpio_put(SMS_PIN_MCF_N, 0);
    }
}

static void sms_release_enables(void) {
    gpio_put(SMS_PIN_RD_N, 1);
    gpio_put(SMS_PIN_WR_N, 1);
    gpio_put(SMS_PIN_CE_N, 1);
    gpio_put(SMS_PIN_M07_N, 1);
    gpio_put(SMS_PIN_M8B_N, 1);
    gpio_put(SMS_PIN_MCF_N, 1);
    gpio_put(SMS_PIN_MREQ_N, 1);
}

static uint8_t sms_mem_read(uint16_t addr) {
    sms_set_data_dir(false);
    sms_set_addr(addr);
    busy_wait_at_least_cycles(20);
    sms_assert_region_enables(addr);
    gpio_put(SMS_PIN_RD_N, 0);
    busy_wait_at_least_cycles(55); /* ~360ns access time */
    uint8_t val = (uint8_t)((gpio_get_all() >> SMS_PIN_D_BASE) & 0xFFu);
    sms_release_enables();
    return val;
}

static void sms_mem_write(uint16_t addr, uint8_t val) {
    sms_set_addr(addr);
    sms_set_data_dir(true);
    for (uint u = 0; u < 8; u++) gpio_put(SMS_PIN_D_BASE + u, (val >> u) & 1u);
    busy_wait_at_least_cycles(20);
    sms_assert_region_enables(addr);
    gpio_put(SMS_PIN_WR_N, 0);
    busy_wait_at_least_cycles(55);
    sms_release_enables();
    sms_set_data_dir(false);
}

static void sms_reset_pulse(void) {
    gpio_put(SMS_PIN_RST_N, 0);
    busy_wait_us_32(500);
    gpio_put(SMS_PIN_RST_N, 1);
    busy_wait_us_32(500);
}

static uint8_t sms_sense_pins(void) {
    return (uint8_t)(gpio_get_all() & 0x0Fu);
}

static const jes_dock_hal_t g_rp2350_hal = {
    .get_dock_type  = sms_get_type,
    .init           = sms_init_hw,
    .power_set      = sms_power_set,
    .is_powered     = sms_is_powered,
    .is_fault       = sms_is_fault,
    .button_pressed = sms_btn_pressed,
    .set_leds       = sms_set_leds,
    .delay_us       = delay_us_impl,
    .sms_mem_read   = sms_mem_read,
    .sms_mem_write  = sms_mem_write,
    .sms_reset_pulse = sms_reset_pulse,
    .sms_sense_pins = sms_sense_pins,
};

#endif

const jes_dock_hal_t *jes_dock_rp2350_hal(void) {
    return &g_rp2350_hal;
}
