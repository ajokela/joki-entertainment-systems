/*
 * JES Phase 0 Rev 0.7 — Native USB-C Device CDC Serial Console (RHPort 0 / J_USB)
 *
 * Implements TinyUSB Device descriptors and a Pico SDK stdio_driver_t so printf()
 * logs ([JES SELFTEST], [J_ACC], etc.) stream over J_USB simultaneously while
 * Pico-PIO-USB runs TinyUSB Host on RHPort 1 (J_ACC GPIO20/21).
 */

#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "jes_selftest.h"
#include "tusb.h"
#include <string.h>

#define JES_CONSOLE_USB_VID 0x2E8Au
#define JES_CONSOLE_USB_PID 0x4A53u /* 'J','S' */

enum {
    ITF_NUM_CDC = 0,
    ITF_NUM_CDC_DATA,
    ITF_NUM_TOTAL
};

#define EPNUM_CDC_NOTIF   0x81u
#define EPNUM_CDC_OUT     0x02u
#define EPNUM_CDC_IN      0x82u

static tusb_desc_device_t const k_desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = JES_CONSOLE_USB_VID,
    .idProduct          = JES_CONSOLE_USB_PID,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01
};

uint8_t const *tud_descriptor_device_cb(void) {
    return (uint8_t const *)&k_desc_device;
}

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

static uint8_t const k_desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, 4, EPNUM_CDC_NOTIF, 8, EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return k_desc_configuration;
}

static char const *const k_string_desc[] = {
    (const char[]){ 0x09, 0x04 },
    "Joki Entertainment Systems",
    "JES Phase 0 Console (Debug CDC)",
    "JES-REV05-0001",
    "JES Debug Serial",
};

static uint16_t g_desc_str[32];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    uint8_t chr_count;
    if (index == 0) {
        memcpy(&g_desc_str[1], k_string_desc[0], 2);
        chr_count = 1;
    } else {
        if (index >= (sizeof(k_string_desc) / sizeof(k_string_desc[0]))) return NULL;
        const char *str = k_string_desc[index];
        chr_count = (uint8_t)strlen(str);
        if (chr_count > 31) chr_count = 31;
        for (uint8_t i = 0; i < chr_count; i++) {
            g_desc_str[1 + i] = (uint16_t)str[i];
        }
    }
    g_desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
    return g_desc_str;
}

/* TinyUSB's device side belongs to core 0. What core 1 prints (devices on J_ACC) waits here for jes_usb_cdc_task(). */
#define CORE1_TEXT_SIZE 512u /* Power of 2 */
static char              g_core1_text[CORE1_TEXT_SIZE];
static volatile uint32_t g_core1_wr;
static volatile uint32_t g_core1_rd;

static jes_greeting_t g_greeting;

static void core1_text_put(const char *buf, int length) {
    uint32_t wr = g_core1_wr;
    for (int i = 0; i < length && (wr - g_core1_rd) < CORE1_TEXT_SIZE; i++) {
        g_core1_text[wr++ & (CORE1_TEXT_SIZE - 1u)] = buf[i];
    }
    __dmb();
    g_core1_wr = wr;
}

static void jes_cdc_out_chars(const char *buf, int length) {
    if (get_core_num() != 0u) {
        core1_text_put(buf, length);
        return;
    }
    if (!tud_cdc_connected()) return;
    int sent = 0;
    absolute_time_t deadline = make_timeout_time_ms(50);
    while (sent < length && !time_reached(deadline)) {
        tud_task();
        uint32_t avail = tud_cdc_write_available();
        if (avail > 0u) {
            int chunk = ((length - sent) < (int)avail) ? (length - sent) : (int)avail;
            sent += (int)tud_cdc_write(buf + sent, (uint32_t)chunk);
            tud_cdc_write_flush();
        }
    }
}

static void jes_cdc_out_flush(void) {
    if (get_core_num() == 0u && tud_cdc_connected()) {
        tud_cdc_write_flush();
        tud_task();
    }
}

static int jes_cdc_in_chars(char *buf, int length) {
    if (!tud_cdc_available()) return PICO_ERROR_NO_DATA;
    return (int)tud_cdc_read(buf, (uint32_t)length);
}

static stdio_driver_t g_jes_cdc_stdio_driver = {
    .out_chars = jes_cdc_out_chars,
    .out_flush = jes_cdc_out_flush,
    .in_chars  = jes_cdc_in_chars,
    .crlf_enabled = true,
};

/* `text` goes to every terminal that opens the port. It must stay valid. */
void jes_usb_cdc_set_greeting(const char *text) {
    g_greeting = (jes_greeting_t){ .text = text };
}

/* Serve the USB serial port. Core 0 only, as often as possible. Never waits. */
void jes_usb_cdc_task(void) {
    tud_task();
    const bool open = tud_cdc_connected();

    uint32_t n = jes_greeting_next(&g_greeting, open, to_ms_since_boot(get_absolute_time()),
                                   open ? tud_cdc_write_available() : 0u);
    if (n > 0u) {
        g_greeting.sent += tud_cdc_write(&g_greeting.text[g_greeting.sent], n);
        tud_cdc_write_flush();
    }

    const uint32_t wr = g_core1_wr;
    uint32_t rd = g_core1_rd;
    if (rd == wr) return;
    __dmb();
    if (open) {
        while (rd != wr && tud_cdc_write_available() > 0u) {
            tud_cdc_write_char(g_core1_text[rd++ & (CORE1_TEXT_SIZE - 1u)]);
        }
        tud_cdc_write_flush();
    } else {
        rd = wr; /* Nobody is listening */
    }
    __dmb();
    g_core1_rd = rd;
}

void jes_usb_cdc_stdio_init(void) {
    tud_init(BOARD_TUD_RHPORT);
    stdio_set_driver_enabled(&g_jes_cdc_stdio_driver, true);
}
