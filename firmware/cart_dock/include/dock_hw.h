#ifndef JES_DOCK_HW_H
#define JES_DOCK_HW_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "jes_dock_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * EXACT VERIFIED RP2350B GPIO PIN DEFINITIONS (Matches KiCad NES Rev 0.3 / SMS Rev 0.4 PCBs!)
 * ============================================================================ */

/* --- NES 72-Pin Dock (hardware/cart_dock_nes/build_nes_dock_pcb.py) --- */
#define NES_PIN_CHR_D_BASE      0u  /* GPIO0..7   (U7  SN74LXC8T245PW bidir) */
#define NES_PIN_LBUS_BASE       8u  /* GPIO8..15  (U8..U11 SN74LV8T574PW D0..7) */
#define NES_PIN_CTRL_BASE       16u /* GPIO16..23 (U6  SN74LXC8T245PW A->B) */
#define NES_PIN_CHR_RD_N        16u
#define NES_PIN_CHR_WR_N        17u
#define NES_PIN_CIC_CLK         18u
#define NES_PIN_LATCH_OE_N      19u
#define NES_PIN_PRG_CE_N        20u /* /ROMSEL */
#define NES_PIN_PRG_RW          21u /* 1=Read, 0=Write */
#define NES_PIN_M2              22u /* 1.789773 MHz CPU phase clock */
#define NES_PIN_CLK             23u /* 21.477 MHz master clock */
#define NES_PIN_LCLK_CHR_L      24u /* U8  CHR_A0..7 */
#define NES_PIN_LCLK_CHR_H      25u /* U9  CHR_A8..13, CHR_/A13, CIC_RST */
#define NES_PIN_LCLK_PRG_L      26u /* U10 PRG_A0..7 */
#define NES_PIN_LCLK_PRG_H      27u /* U11 PRG_A8..14, CIC_TO_PAK */
#define NES_PIN_CHR_DIR         28u /* 1=Write to cart (A->B), 0=Read (B->A) */
#define NES_PIN_PRG_DIR         29u /* 1=Write to cart (A->B), 0=Read (B->A) */
#define NES_PIN_CART_OE_N       30u /* 0=Enable U6/U7/U12/U13, 1=Hi-Z */
#define NES_PIN_CART_PWR_EN     31u /* U2 AP2171WG-7 EN */
#define NES_PIN_CART_FAULT_N    32u /* U2 AP2171WG-7 ~FLG */
#define NES_PIN_IRQ_N           33u /* U13 B->A */
#define NES_PIN_CIRAM_A10       34u /* U13 B->A (nametable mirroring sense) */
#define NES_PIN_CIRAM_CE_N      35u /* U13 B->A (4-screen sense) */
#define NES_PIN_CIC_MB          36u /* U13 B->A, through R22 (1k) */
#define NES_PIN_BTN_ACTION_N    37u /* SW2 READ/EJECT */
#define NES_PIN_LED_ACT         38u /* D2 Blue CART */
#define NES_PIN_LED_ERR         39u /* D3 Red FAULT */
#define NES_PIN_PRG_D_BASE      40u /* GPIO40..47 (U12 SN74LXC8T245PW bidir) */

/* --- SMS 50-Pin Dock (hardware/cart_dock_sms/build_sms_dock_pcb.py) --- */
#define SMS_PIN_CONT            0u  /* U6 B->A (Cartridge detect / control) */
#define SMS_PIN_WAIT_N          1u  /* U6 B->A */
#define SMS_PIN_INT_N           2u  /* U6 B->A */
#define SMS_PIN_NMI_N           3u  /* U6 B->A */
#define SMS_PIN_CLK             4u  /* U7 A->B (3.579545 MHz) */
#define SMS_PIN_IORQ_N          5u  /* U7 A->B */
#define SMS_PIN_M1_N            6u  /* U7 A->B */
#define SMS_PIN_RFSH_N          7u  /* U7 A->B */
#define SMS_PIN_A_LO_BASE       8u  /* GPIO8..15  (U8  A0..7) */
#define SMS_PIN_D_BASE          16u /* GPIO16..23 (U9  D0..7 bidir) */
#define SMS_PIN_DATA_DIR        24u /* U9 DIR: 1=Write, 0=Read */
#define SMS_PIN_CART_OE_N       25u /* U6..U11 ~OE */
#define SMS_PIN_CART_PWR_EN     26u /* U2 AP2171WG-7 EN */
#define SMS_PIN_CART_FAULT_N    27u /* U2 AP2171WG-7 ~FLG */
#define SMS_PIN_BTN_ACTION_N    28u /* SW2 READ/EJECT */
#define SMS_PIN_LED_ACT         29u /* D2 Blue CART */
#define SMS_PIN_LED_ERR         30u /* D3 Red FAULT */
#define SMS_PIN_A_HI_BASE       32u /* GPIO32..39 (U10 A8..15) */
#define SMS_PIN_CTL_BASE        40u /* GPIO40..47 (U11 WR/RD/MREQ/CE/M07/M8B/MCF/RST) */
#define SMS_PIN_WR_N            40u
#define SMS_PIN_RD_N            41u
#define SMS_PIN_MREQ_N          42u
#define SMS_PIN_CE_N            43u
#define SMS_PIN_M07_N           44u
#define SMS_PIN_M8B_N           45u
#define SMS_PIN_MCF_N           46u
#define SMS_PIN_RST_N           47u

/* ============================================================================
 * Portable Hardware Abstraction Layer (Implemented by RP2350B or Host Mock)
 * ============================================================================ */

typedef struct {
    jes_dock_type_t (*get_dock_type)(void);
    void    (*init)(void);
    bool    (*power_set)(bool enable); /* false = cartridge overloads the supply, which is off again */
    bool    (*is_powered)(void);
    bool    (*is_fault)(void);
    bool    (*button_pressed)(void);
    void    (*set_leds)(bool act_blue, bool err_red);
    void    (*delay_us)(uint32_t us);
    void    (*on_bus_idle)(void); /* Optional: resume free-running M2 keepalive clock between USB frames */

    /* NES 72-Pin Low-Level Bus Operations */
    uint8_t (*nes_prg_read)(uint16_t addr);
    void    (*nes_prg_write)(uint16_t addr, uint8_t val);
    uint8_t (*nes_chr_read)(uint16_t addr);
    void    (*nes_chr_write)(uint16_t addr, uint8_t val);
    uint8_t (*nes_sense_pins)(uint16_t chr_addr); /* bit0: CIRAM_A10, bit1: CIRAM_CE_N, bit2: IRQ_N */
    void    (*nes_m2_idle_cycles)(uint32_t count);

    /* SMS 50-Pin Low-Level Bus Operations */
    uint8_t (*sms_mem_read)(uint16_t addr);
    void    (*sms_mem_write)(uint16_t addr, uint8_t val);
    void    (*sms_reset_pulse)(void);
    uint8_t (*sms_sense_pins)(void); /* bit0: CONT, bit1: WAIT_N, bit2: INT_N, bit3: NMI_N */
} jes_dock_hal_t;

/* RP2350B hardware HAL instance (in dock_hal_rp2350.c) */
const jes_dock_hal_t *jes_dock_rp2350_hal(void);

/* High-Level NES & SMS Cartridge Readers (portable C11) */
jes_dock_err_t jes_nes_probe(const jes_dock_hal_t *hal, jes_cart_info_t *out);
jes_dock_err_t jes_nes_read_prg(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len);
jes_dock_err_t jes_nes_read_chr(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len);
jes_dock_err_t jes_nes_read_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len);
jes_dock_err_t jes_nes_write_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, const uint8_t *src, uint16_t len);

jes_dock_err_t jes_sms_probe(const jes_dock_hal_t *hal, jes_cart_info_t *out);
jes_dock_err_t jes_sms_read_rom(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len);
jes_dock_err_t jes_sms_read_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len);
jes_dock_err_t jes_sms_write_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, const uint8_t *src, uint16_t len);

/* Protocol Packet Processor (dispatches framed request -> framed response) */
typedef struct {
    const jes_dock_hal_t *hal;
    uint8_t  rx_buf[JES_DOCK_HEADER_LEN + JES_DOCK_MAX_PAYLOAD + JES_DOCK_CRC_LEN];
    size_t   rx_pos;
    uint16_t expected_len;
} jes_dock_proto_t;

void   jes_dock_proto_init(jes_dock_proto_t *p, const jes_dock_hal_t *hal);
size_t jes_dock_proto_handle_frame(jes_dock_proto_t *p,
                                   const uint8_t *req_frame, size_t req_len,
                                   uint8_t *resp_frame, size_t resp_cap);

#ifdef __cplusplus
}
#endif

#endif /* JES_DOCK_HW_H */
