/*
 * JES-01 Rev 0.7 — ESP32-WROOM-32E Wireless Controller & microSD Co-Processor
 *
 * Verified ESP32-WROOM-32E Pinout (checked by hardware/verify_all_ics.py):
 *   microSD (SPI2_HOST HSPI): MISO=GPIO32, CD_N=GPIO33, CS=GPIO25, SCK=GPIO26, MOSI=GPIO27
 *   RP2350B IPC (SPI3_HOST VSPI IOMUX Slave, Mode 3): CS=GPIO5, SCK=GPIO18, MISO=GPIO19, MOSI=GPIO23
 *   UI: BT_LED=GPIO4 (D2), BT_PAIR_BTN_N=GPIO21 (SW2)
 *
 * Architecture:
 *   Core 0: BTstack + Bluepad32 (up to 4 BT Classic / BLE controllers + 1 BT HID keyboard)
 *   Core 1: SPI3 Slave DMA IPC engine (native IOMUX, Mode 3, 4128B 4-byte-aligned DMA)
 *           + SPI2 microSD FAT32 (/sdcard/roms & /sdcard/saves) + SW2 pairing / D2 LED
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/spi_slave.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"

#include <btstack_port_esp32.h>
#include <btstack_run_loop.h>
#include <uni.h>

#include "jes_esp_ipc.h"
#include "jes_esp_save.h"
#include "jes_esp_disk.h"

static const char *TAG = "JES_ESP32";

/* Exact ESP32-WROOM-32E GPIOs (audited by hardware/verify_all_ics.py) */
#define ESP_PIN_SD_MISO    32
#define ESP_PIN_SD_CDN     33
#define ESP_PIN_SD_CS      25
#define ESP_PIN_SD_SCK     26
#define ESP_PIN_SD_MOSI    27

#define ESP_PIN_IPC_CS     5
#define ESP_PIN_IPC_SCK    18
#define ESP_PIN_IPC_MISO   19
#define ESP_PIN_IPC_MOSI   23

#define ESP_PIN_BT_LED     4
#define ESP_PIN_BT_PAIR_N  21

#define JES_ESP_IPC_XFER_CAP 4128u
_Static_assert(JES_ESP_IPC_XFER_CAP >= (JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 16u),
               "IPC DMA buffer must fit full header + 4096B chunk + CRC tail");
_Static_assert((JES_ESP_IPC_XFER_CAP % 4u) == 0u,
               "ESP32 SPI Slave DMA buffer length must be a multiple of 4 bytes");

extern struct uni_platform *jes_get_bluepad32_platform(void);

static jes_esp_slave_t *g_slave = NULL;
static jes_dir_entry_t *g_roms = NULL;
static char           (*g_rom_paths)[160] = NULL;
static uint8_t          g_rom_count = 0u;
static FILE            *g_open_rom = NULL;
static sdmmc_card_t    *g_sd_card = NULL;
static bool             g_sd_bus_init = false;
static bool             g_sd_mounted = false;

static int cmp_names_ci(const void *a, const void *b) {
    return strcasecmp((const char *)a, (const char *)b);
}

static void unmount_microsd(void) {
    if (!g_sd_mounted) return;
    if (g_open_rom) { fclose(g_open_rom); g_open_rom = NULL; }
    jes_disk_close();
    if (g_sd_card) {
        (void)esp_vfs_fat_sdcard_unmount("/sdcard", g_sd_card);
        g_sd_card = NULL;
    }
    g_sd_mounted = false;
    g_rom_count = 0u;
}

/* A card that was out for a moment, too short for the loop below to notice, does not answer any more. Without this it would
 * stay "mounted", and nothing would work until it is taken out again. */
static void forget_card_if_gone(void) {
    if (g_sd_mounted && sdmmc_get_status(g_sd_card) != ESP_OK) unmount_microsd();
}

static bool mount_microsd(void) {
    if (gpio_get_level(ESP_PIN_SD_CDN) != 0) {
        unmount_microsd();
        return false;
    }
    if (g_sd_mounted) return true;

    if (!g_sd_bus_init) {
        spi_bus_config_t bus_cfg = {
            .mosi_io_num = ESP_PIN_SD_MOSI,
            .miso_io_num = ESP_PIN_SD_MISO,
            .sclk_io_num = ESP_PIN_SD_SCK,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = 4096,
        };
        esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "SPI2 microSD bus init failed: %d", (int)err);
            return false;
        }
        g_sd_bus_init = true;
    }

    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = ESP_PIN_SD_CS;
    slot_cfg.host_id = SPI2_HOST;

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card = NULL;
    if (esp_vfs_fat_sdspi_mount("/sdcard", &host, &slot_cfg, &mount_cfg, &card) == ESP_OK) {
        g_sd_card = card;
        g_sd_mounted = true;
        mkdir("/sdcard/saves", 0755);
        ESP_LOGI(TAG, "microSD mounted cleanly on SPI2_HOST");
        return true;
    }
    return false;
}

static bool backend_scan_sd(void *ctx, uint8_t *out_count, bool *out_sd_ok) {
    (void)ctx;
    forget_card_if_gone();
    (void)mount_microsd();
    g_rom_count = 0u;
    if (!g_sd_mounted) {
        *out_count = 0u;
        *out_sd_ok = false;
        return true;
    }

    DIR *d = opendir("/sdcard/roms");
    if (!d) {
        *out_count = 0u;
        *out_sd_ok = true;
        return true;
    }

    char (*names)[128] = calloc(JES_MAX_ROMS, sizeof(*names));
    if (!names) {
        closedir(d);
        *out_count = 0u;
        *out_sd_ok = true;
        return true;
    }
    int n_found = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n_found < JES_MAX_ROMS) {
        if (de->d_name[0] == '.') continue;
        const char *dot = strrchr(de->d_name, '.');
        if (!dot) continue;
        if (strcasecmp(dot, ".jes") == 0 || strcasecmp(dot, ".jez") == 0 ||
            strcasecmp(dot, ".nes") == 0 || strcasecmp(dot, ".sms") == 0 ||
            strcasecmp(dot, ".z80") == 0 || strcasecmp(dot, ".sbc") == 0 ||
            strcasecmp(dot, ".cpm") == 0 || strcasecmp(dot, ".85r") == 0 ||
            strcasecmp(dot, ".ti85") == 0 || strcasecmp(dot, ".rom") == 0 ||
            strcasecmp(dot, ".mnx") == 0) {
            snprintf(names[n_found], sizeof(names[0]), "%.127s", de->d_name);
            n_found++;
        }
    }
    closedir(d);

    qsort(names, (size_t)n_found, sizeof(names[0]), cmp_names_ci);

    for (int i = 0; i < n_found && g_rom_count < JES_MAX_ROMS; i++) {
        char full[160];
        snprintf(full, sizeof(full), "/sdcard/roms/%.127s", names[i]);
        FILE *f = fopen(full, "rb");
        if (!f) continue;
        uint8_t hdr[16] = {0};
        fseek(f, 0, SEEK_END);
        long fsize = ftell(f);
        fseek(f, 0, SEEK_SET);
        size_t rd = fread(hdr, 1, 16, f);
        fclose(f);
        if (rd < 16u || fsize < 16L) continue;

        const char *dot = strrchr(names[i], '.');
        bool is_ti85 = (dot && (strcasecmp(dot, ".85r") == 0 ||
                                strcasecmp(dot, ".ti85") == 0 ||
                                strcasecmp(dot, ".rom") == 0) &&
                        fsize == 131072L);
        bool is_sbc = (dot && (strcasecmp(dot, ".z80") == 0 ||
                               strcasecmp(dot, ".sbc") == 0 ||
                               strcasecmp(dot, ".cpm") == 0));
        bool is_sms = (dot && strcasecmp(dot, ".sms") == 0);
        bool is_jes = (memcmp(hdr, "JES\x1A", 4) == 0);
        bool is_jez = (memcmp(hdr, "JEZ\x1A", 4) == 0);
        bool is_nes = (memcmp(hdr, "NES\x1A", 4) == 0);
        bool is_mnx = jes_disk_header_ok(hdr, (uint32_t)fsize); /* Micronix: a hard disk */
        /* Allow up to 512 KB for Z80 SBC / banked CP/M 2.2 disk images (e.g. 256 KB JES CP-M 2.2.z80) */
        if (is_sbc && fsize > 524288L) continue;
        if (!is_ti85 && !is_sbc && !is_sms && !is_jes && !is_jez && !is_nes && !is_mnx) continue;

        uint8_t idx = g_rom_count++;
        snprintf(g_rom_paths[idx], sizeof(g_rom_paths[0]), "%.159s", full);

        jes_dir_entry_t *e = &g_roms[idx];
        memset(e, 0, sizeof(*e));
        if (is_mnx)      e->flags = JES_DIR_MICRONIX;
        else if (is_ti85) e->flags = JES_DIR_TI85;
        else if (is_sbc) e->flags = JES_DIR_Z80_SBC;
        else if (is_sms) e->flags = JES_DIR_SMS;
        else if (is_jez) e->flags = JES_DIR_NATIVE | JES_DIR_Z80_SOLO;
        else if (is_jes) e->flags = JES_DIR_NATIVE | ((hdr[8] & 0x08u) ? JES_DIR_DUAL_CPU : 0u);
        else             e->flags = 0x00u;

        bool native = (is_jes || is_jez);
        long sbc_banks = (fsize + 8191L) / 8192L;
        if (sbc_banks > 255L) sbc_banks = 255L;
        e->mapper_id   = (native || is_sms || is_sbc || is_ti85) ? 0u : (uint8_t)((hdr[7] & 0xF0u) | (hdr[6] >> 4));
        e->prg_banks8k = is_ti85 ? 16u
                       : is_sbc  ? (uint8_t)sbc_banks
                       : is_sms  ? 4u : (native ? hdr[5] : (uint8_t)(hdr[4] * 2u));
        e->chr_banks8k = (is_sms || is_sbc || is_ti85) ? 0u : (native ? hdr[6] : hdr[5]);

        if (is_mnx) e->mapper_id = e->prg_banks8k = e->chr_banks8k = 0u;

        snprintf(e->title, sizeof(e->title), "%.59s", names[i]);
        char *ext = strrchr(e->title, '.');
        if (ext) *ext = '\0';
    }
    free(names);

    *out_count = g_rom_count;
    *out_sd_ok = true;
    ESP_LOGI(TAG, "Indexed %u ROMs from /sdcard/roms", g_rom_count);
    return true;
}

static bool backend_get_dir_entry(void *ctx, uint8_t idx, jes_dir_entry_t *out_entry) {
    (void)ctx;
    if (idx >= g_rom_count) return false;
    *out_entry = g_roms[idx];
    return true;
}

static bool backend_open_rom(void *ctx, uint8_t idx, uint32_t *out_size, uint8_t *out_flags) {
    (void)ctx;
    if (g_open_rom) { fclose(g_open_rom); g_open_rom = NULL; }
    jes_disk_close();
    if (idx >= g_rom_count) return false;
    *out_flags = g_roms[idx].flags;
    if (g_roms[idx].flags & JES_DIR_MICRONIX) return jes_disk_open(g_rom_paths[idx], out_size);
    g_open_rom = fopen(g_rom_paths[idx], "rb");
    if (!g_open_rom) return false;
    fseek(g_open_rom, 0, SEEK_END);
    *out_size = (uint32_t)ftell(g_open_rom);
    fseek(g_open_rom, 0, SEEK_SET);
    return true;
}

static uint16_t backend_read_rom(void *ctx, uint32_t offset, uint8_t *dst, uint16_t len) {
    (void)ctx;
    if (jes_disk_is_open()) {
        const int32_t got = jes_disk_read(offset, dst, len);
        if (got < 0) forget_card_if_gone();
        return (got > 0) ? (uint16_t)got : 0u;
    }
    if (!g_open_rom) return 0u;
    fseek(g_open_rom, (long)offset, SEEK_SET);
    return (uint16_t)fread(dst, 1, len, g_open_rom);
}

static bool backend_write_disk(void *ctx, uint32_t offset, const uint8_t *src, uint16_t len) {
    (void)ctx;
    if (jes_disk_write(offset, src, len)) return true;
    forget_card_if_gone();
    return false;
}

/* The save files of a game without their ending. False when the card is gone or the list is not from this card. */
static bool save_base(uint8_t rom_idx, char *base, size_t cap) {
    if (gpio_get_level(ESP_PIN_SD_CDN) != 0 || !g_sd_mounted || rom_idx >= g_rom_count) return false;
    snprintf(base, cap, "/sdcard/saves/%.59s", g_roms[rom_idx].title);
    return true;
}

static int32_t backend_load_sav(void *ctx, uint8_t rom_idx, uint16_t offset, uint8_t *dst, uint16_t len) {
    (void)ctx;
    char base[160];
    int32_t got = save_base(rom_idx, base, sizeof(base)) ? jes_save_read(base, offset, dst, len) : -1;
    if (got < 0) forget_card_if_gone();
    return got;
}

static uint16_t backend_write_sav(void *ctx, uint8_t rom_idx, uint16_t offset, const uint8_t *src, uint16_t len) {
    (void)ctx;
    char base[160];
    if (save_base(rom_idx, base, sizeof(base)) && jes_save_write(base, offset, src, len)) return len;
    forget_card_if_gone();
    return 0u;
}

static bool backend_finish_sav(void *ctx, uint8_t rom_idx, uint32_t size, uint32_t crc) {
    (void)ctx;
    char base[160];
    if (save_base(rom_idx, base, sizeof(base)) && jes_save_finish(base, size, crc)) return true;
    forget_card_if_gone();
    return false;
}

static bool backend_set_bt_pair(void *ctx, uint8_t mode, bool *out_pairing) {
    (void)ctx;
    jes_bt_request_pairing(mode);
    *out_pairing = jes_bt_is_pairing();
    return true;
}

static void ipc_spi_slave_task(void *arg) {
    (void)arg;
    const size_t xfer_cap = JES_ESP_IPC_XFER_CAP;
    uint8_t *rx_buf = heap_caps_calloc(1, xfer_cap, MALLOC_CAP_DMA);
    uint8_t *tx_buf = heap_caps_calloc(1, xfer_cap, MALLOC_CAP_DMA);
    g_slave     = calloc(1, sizeof(*g_slave));
    g_roms      = calloc(JES_MAX_ROMS, sizeof(*g_roms));
    g_rom_paths = calloc(JES_MAX_ROMS, sizeof(*g_rom_paths));
    if (!rx_buf || !tx_buf || !g_slave || !g_roms || !g_rom_paths) {
        ESP_LOGE(TAG, "Failed to allocate IPC/DMA buffers");
        vTaskDelete(NULL);
        return;
    }

    jes_esp_backend_t be = {
        .scan_sd       = backend_scan_sd,
        .get_dir_entry = backend_get_dir_entry,
        .open_rom      = backend_open_rom,
        .read_rom      = backend_read_rom,
        .load_sav      = backend_load_sav,
        .write_sav     = backend_write_sav,
        .finish_sav    = backend_finish_sav,
        .write_disk    = backend_write_disk,
        .set_bt_pair   = backend_set_bt_pair,
        .ctx           = NULL,
    };
    jes_esp_slave_init(g_slave, be);

    /* Bring up SPI3_HOST (VSPI native IOMUX on GPIO5/18/19/23!) in Mode 3 BEFORE slow FAT32 SD scan
     * so RP2350B sees ESP32 online immediately with zero GPIO Matrix or Mode 0 DMA errata! */
    spi_bus_config_t buscfg = {
        .mosi_io_num = ESP_PIN_IPC_MOSI,
        .miso_io_num = ESP_PIN_IPC_MISO,
        .sclk_io_num = ESP_PIN_IPC_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = (int)xfer_cap,
    };
    spi_slave_interface_config_t slvcfg = {
        .mode = 3, /* SPI Mode 3 (CPOL=1, CPHA=1): full DMA compliance on ESP32 + MCP23S17 */
        .spics_io_num = ESP_PIN_IPC_CS,
        .queue_size = 2,
        .flags = 0,
    };
    ESP_ERROR_CHECK(spi_slave_initialize(SPI3_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO));

    /* Initial SD card mount & scan */
    uint8_t init_cnt = 0u;
    bool init_sd = false;
    backend_scan_sd(NULL, &init_cnt, &init_sd);
    g_slave->pads.rom_count = init_cnt;
    if (init_sd && g_sd_mounted) g_slave->pads.sys_flags |= JES_IPC_SYS_SD_PRESENT;

    bool       sd_cdn_debouncing = false;
    TickType_t sd_cdn_low_tick   = 0;
    TickType_t sd_next_try_tick  = 0;

    while (true) {
        /* Monitor SD hot-insert / hot-remove transitions for RP2350B auto-scan:
         * Debounce SD_CDN == 0 for 150 ms so card rails & SPI contacts settle, and ONLY
         * advertise JES_IPC_SYS_SD_PRESENT after mount_microsd() succeeds! */
        TickType_t now_tick = xTaskGetTickCount();
        if (gpio_get_level(ESP_PIN_SD_CDN) == 0) {
            if (g_sd_mounted) {
                g_slave->pads.sys_flags |= JES_IPC_SYS_SD_PRESENT;
            } else {
                if (!sd_cdn_debouncing) {
                    sd_cdn_debouncing = true;
                    sd_cdn_low_tick = now_tick;
                } else if ((now_tick - sd_cdn_low_tick) >= pdMS_TO_TICKS(150) &&
                           (int32_t)(now_tick - sd_next_try_tick) >= 0) {
                    if (mount_microsd()) {
                        g_slave->pads.sys_flags |= JES_IPC_SYS_SD_PRESENT;
                    } else {
                        g_slave->pads.sys_flags &= (uint8_t)~JES_IPC_SYS_SD_PRESENT;
                        sd_next_try_tick = now_tick + pdMS_TO_TICKS(500);
                    }
                }
            }
        } else {
            sd_cdn_debouncing = false;
            sd_next_try_tick = 0;
            if (g_sd_mounted) {
                (void)mount_microsd();
                g_slave->pads.rom_count = 0u;
            }
            g_slave->pads.sys_flags &= (uint8_t)~JES_IPC_SYS_SD_PRESENT;
        }

        /* Refresh live Bluepad32 gamepad & keyboard state before arming next SPI DMA transfer */
        jes_bt_get_pad_snapshot(&g_slave->pads);
        if (!g_slave->has_pending_rsp && g_slave->pads.kbd_count == 0u) {
            uint8_t kn = jes_bt_pop_kbd_bytes(g_slave->pads.kbd_bytes, JES_IPC_KBD_MAX_BYTES);
            if (kn > 0u) {
                g_slave->pads.kbd_count = kn;
                g_slave->pads.kbd_seq++;
            }
        }

        memset(tx_buf, 0, xfer_cap);
        memset(rx_buf, 0, xfer_cap);
        (void)jes_esp_slave_prepare_tx(g_slave, tx_buf, xfer_cap);

        spi_slave_transaction_t t;
        memset(&t, 0, sizeof(t));
        t.length    = xfer_cap * 8u;
        t.tx_buffer = tx_buf;
        t.rx_buffer = rx_buf;

        if (spi_slave_transmit(SPI3_HOST, &t, portMAX_DELAY) != ESP_OK) continue;
        size_t xfer_bytes = t.trans_len / 8u;
        jes_esp_slave_handle_rx(g_slave, rx_buf, xfer_bytes);
    }
}

/* SW2 (BT_PAIR_BTN_N) & D2 (BT_LED) UI Task on Core 1:
 *   - Short press (< 2s): toggles Bluetooth pairing inquiry
 *   - Long hold  (>= 5s): forgets all stored BT link keys & restarts pairing
 *   - LED: solid ON when >= 1 controller paired, fast blink when pairing, OFF when idle */
static void ui_button_led_task(void *arg) {
    (void)arg;
    uint32_t hold_ms = 0u;
    bool handled_long = false;
    uint32_t tick = 0u;

    while (true) {
        bool pressed = (gpio_get_level(ESP_PIN_BT_PAIR_N) == 0);
        if (pressed) {
            hold_ms += 50u;
            if (hold_ms >= 5000u && !handled_long) {
                handled_long = true;
                jes_bt_request_pairing(2u); /* Forget keys & reopen pairing */
                ESP_LOGI(TAG, "SW2 long hold: cleared BT link keys, pairing enabled");
            }
        } else {
            if (hold_ms >= 50u && !handled_long) {
                jes_bt_request_pairing(jes_bt_is_pairing() ? 0u : 1u);
                ESP_LOGI(TAG, "SW2 toggled BT pairing -> %d", jes_bt_is_pairing());
            }
            hold_ms = 0u;
            handled_long = false;
        }

        jes_ipc_pad_state_t snap;
        memset(&snap, 0, sizeof(snap));
        jes_bt_get_pad_snapshot(&snap);

        bool led = false;
        bool any_bt = (snap.bt_connected > 0u) || ((snap.sys_flags & JES_IPC_SYS_KBD_PRESENT) != 0u);
        if (any_bt && !jes_bt_is_pairing()) {
            led = true; /* Solid: gamepad or keyboard connected */
        } else if (jes_bt_is_pairing()) {
            led = ((tick / 4u) & 1u) != 0u; /* 2.5 Hz pairing blink */
        }
        gpio_set_level(ESP_PIN_BT_LED, led ? 1 : 0);

        tick++;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    gpio_set_direction(ESP_PIN_BT_LED, GPIO_MODE_OUTPUT);
    gpio_set_level(ESP_PIN_BT_LED, 0);
    gpio_set_direction(ESP_PIN_BT_PAIR_N, GPIO_MODE_INPUT);
    gpio_set_pull_mode(ESP_PIN_BT_PAIR_N, GPIO_PULLUP_ONLY);
    gpio_set_direction(ESP_PIN_SD_CDN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(ESP_PIN_SD_CDN, GPIO_PULLUP_ONLY);

    /* Pin SPI3 Slave IPC + SPI2 microSD & UI button/LED tasks to Core 1 (leaving Core 0 for BTstack) */
    xTaskCreatePinnedToCore(ipc_spi_slave_task, "jes_ipc", 8192, NULL, 12, NULL, 1);
    xTaskCreatePinnedToCore(ui_button_led_task, "jes_ui",  3072, NULL,  5, NULL, 1);

    /* Configure BTstack + Bluepad32 on Core 0 (does not return) */
    btstack_init();
    uni_platform_set_custom(jes_get_bluepad32_platform());
    uni_init(0, NULL);
    btstack_run_loop_execute();
}
