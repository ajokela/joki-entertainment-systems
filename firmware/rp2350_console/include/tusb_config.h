#ifndef JES_CONSOLE_TUSB_CONFIG_H
#define JES_CONSOLE_TUSB_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 Rev 0.5 Console — Dual-Role TinyUSB Configuration
 *   RHPort 0 (Native RP2350B USB PHY on J_USB): USB Device CDC (pico_stdio_usb debug serial)
 *   RHPort 1 (Pico-PIO-USB on J_ACC GPIO20/21): USB Host (CDC for NES/SMS Cart Docks + HID gamepads)
 */

#ifndef BOARD_TUD_RHPORT
#define BOARD_TUD_RHPORT        0
#endif

#ifndef BOARD_TUD_MAX_SPEED
#define BOARD_TUD_MAX_SPEED     OPT_MODE_FULL_SPEED
#endif

#ifndef BOARD_TUH_RHPORT
#define BOARD_TUH_RHPORT        1
#endif

#ifndef BOARD_TUH_MAX_SPEED
#define BOARD_TUH_MAX_SPEED     OPT_MODE_FULL_SPEED
#endif

#ifndef CFG_TUSB_MCU
#define CFG_TUSB_MCU            OPT_MCU_RP2040
#endif

#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS             OPT_OS_NONE
#endif

#ifndef CFG_TUSB_DEBUG
#define CFG_TUSB_DEBUG          0
#endif

#ifndef CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_SECTION
#endif

#ifndef CFG_TUSB_MEM_ALIGN
#define CFG_TUSB_MEM_ALIGN      __attribute__((aligned(4)))
#endif

/* Device stack on RHPort 0 (J_USB native USB-C debug CDC) */
#define CFG_TUD_ENABLED         1
#define CFG_TUD_MAX_SPEED       BOARD_TUD_MAX_SPEED
#define CFG_TUD_ENDPOINT0_SIZE  64
#define CFG_TUD_CDC             1
#define CFG_TUD_CDC_RX_BUFSIZE  256
#define CFG_TUD_CDC_TX_BUFSIZE  256
#define CFG_TUD_CDC_EP_BUFSIZE  64
#define CFG_TUD_VENDOR          0

/* Host stack on RHPort 1 (J_ACC PIO-USB on GPIO20=D+, GPIO21=D-) */
#define CFG_TUH_ENABLED         1
#define CFG_TUH_MAX_SPEED       BOARD_TUH_MAX_SPEED
#define CFG_TUH_RPI_PIO_USB     1
#define CFG_TUH_ENUMERATION_BUFSIZE 256
#define CFG_TUH_HUB             1
#define CFG_TUH_DEVICE_MAX      4

/* CDC Host for NES/SMS Cartridge Reader Docks ("JECD" protocol) */
#define CFG_TUH_CDC             1
#define CFG_TUH_CDC_RX_BUFSIZE  4096
#define CFG_TUH_CDC_TX_BUFSIZE  4096

/* HID Host for wired USB-C gamepads & keyboards on J_ACC */
#define CFG_TUH_HID             4
#define CFG_TUH_HID_EPIN_BUFSIZE  64
#define CFG_TUH_HID_EPOUT_BUFSIZE 64

#ifdef __cplusplus
}
#endif

#endif /* JES_CONSOLE_TUSB_CONFIG_H */
