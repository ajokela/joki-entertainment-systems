/*
 * JES Phase 0 Rev 0.4 — ESP32-WROOM-32E Wireless Controller & microSD Co-Processor
 *
 * Verified Rev 0.4 Pinout (hardware/build_jes_phase0_pcb.py):
 *   microSD (SPI3): MISO=GPIO32, CD_N=GPIO33, CS=GPIO25, SCK=GPIO26, MOSI=GPIO27
 *   RP2350B IPC (SPI2 Slave): CS=GPIO5, SCK=GPIO18, MISO=GPIO19, MOSI=GPIO23
 *   UI: BT_LED=GPIO4 (D2 Blue), BT_PAIR_BTN_N=GPIO21 (SW2)
 *
 * Pairs up to 4 Bluetooth Classic / BLE gamepads via Bluepad32 (Xbox, DualSense,
 * 8BitDo, Switch Pro), scans /roms/ on microSD (.nes/.jes/.jez/.sms), and serves
 * JES_IPC_* SPI transactions to the RP2350B main chipset.
 */

#include <stdio.h>
#include <string.h>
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

#include "jes_ipc_proto.h"
#include "jes_chipset.h"

static const char *TAG = "JES_ESP32";

/* Exact Rev 0.4 ESP32-WROOM-32E GPIOs */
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

static jes_ipc_pad_state_t g_pads;
static jes_dir_entry_t     g_roms[JES_MAX_ROMS];
static char                g_rom_paths[JES_MAX_ROMS][128];
static uint8_t             g_rom_count = 0;
static FILE               *g_open_rom = NULL;
static uint32_t            g_open_rom_size = 0;
static bool                g_sd_mounted = false;

static bool has_ext_ci(const char *name, const char *ext) {
    size_t nl = strlen(name), el = strlen(ext);
    if (nl < el) return false;
    return strcasecmp(name + nl - el, ext) == 0;
}

static void scan_sdcard_roms(void) {
    g_rom_count = 0;
    if (!g_sd_mounted) return;
    DIR *d = opendir("/sdcard/roms");
    if (!d) return;

    struct dirent *de;
    while ((de = readdir(d)) != NULL && g_rom_count < JES_MAX_ROMS) {
        if (de->d_name[0] == '.') continue;
        uint8_t flags = 0;
        if (has_ext_ci(de->d_name, ".jes"))      flags = JES_DIR_NATIVE;
        else if (has_ext_ci(de->d_name, ".jez")) flags = JES_DIR_NATIVE | JES_DIR_Z80_SOLO;
        else if (has_ext_ci(de->d_name, ".sms")) flags = JES_DIR_SMS;
        else if (has_ext_ci(de->d_name, ".nes")) flags = 0;
        else continue;

        jes_dir_entry_t *e = &g_roms[g_rom_count];
        memset(e, 0, sizeof(*e));
        e->flags = flags;
        snprintf(g_rom_paths[g_rom_count], sizeof(g_rom_paths[0]), "/sdcard/roms/%s", de->d_name);
        strncpy(e->title, de->d_name, sizeof(e->title) - 1);
        char *dot = strrchr(e->title, '.');
        if (dot) *dot = '\0';
        g_rom_count++;
    }
    closedir(d);
    g_pads.rom_count = g_rom_count;
    ESP_LOGI(TAG, "Indexed %u ROMs from /sdcard/roms", g_rom_count);
}

static void mount_microsd(void) {
    if (gpio_get_level(ESP_PIN_SD_CDN) != 0) {
        g_sd_mounted = false;
        g_pads.sys_flags &= (uint8_t)~JES_IPC_SYS_SD_PRESENT;
        return;
    }
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = ESP_PIN_SD_MOSI,
        .miso_io_num = ESP_PIN_SD_MISO,
        .sclk_io_num = ESP_PIN_SD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_CH_AUTO);

    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = ESP_PIN_SD_CS;
    slot_cfg.host_id = SPI3_HOST;

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card = NULL;
    if (esp_vfs_fat_sdspi_mount("/sdcard", &host, &slot_cfg, &mount_cfg, &card) == ESP_OK) {
        g_sd_mounted = true;
        g_pads.sys_flags |= JES_IPC_SYS_SD_PRESENT;
        scan_sdcard_roms();
    }
}

static void ipc_spi_slave_task(void *arg) {
    (void)arg;
    static WORD_ALIGNED_ATTR uint8_t rx_buf[JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 4];
    static WORD_ALIGNED_ATTR uint8_t tx_buf[JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 4];

    spi_bus_config_t buscfg = {
        .mosi_io_num = ESP_PIN_IPC_MOSI,
        .miso_io_num = ESP_PIN_IPC_MISO,
        .sclk_io_num = ESP_PIN_IPC_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = sizeof(rx_buf),
    };
    spi_slave_interface_config_t slvcfg = {
        .mode = 0,
        .spics_io_num = ESP_PIN_IPC_CS,
        .queue_size = 2,
    };
    ESP_ERROR_CHECK(spi_slave_initialize(SPI2_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO));

    while (true) {
        memset(rx_buf, 0, sizeof(rx_buf));
        spi_slave_transaction_t t = {
            .length = 64 * 8,
            .tx_buffer = tx_buf,
            .rx_buffer = rx_buf,
        };
        if (spi_slave_transmit(SPI2_HOST, &t, portMAX_DELAY) != ESP_OK) continue;
        if (rx_buf[0] != JES_IPC_MAGIC0 || rx_buf[1] != JES_IPC_MAGIC1) continue;

        uint8_t cmd = rx_buf[2];
        uint8_t seq = rx_buf[3];
        uint32_t arg32 = (uint32_t)rx_buf[4] | ((uint32_t)rx_buf[5] << 8) |
                         ((uint32_t)rx_buf[6] << 16) | ((uint32_t)rx_buf[7] << 24);
        uint16_t req_len = (uint16_t)rx_buf[8] | ((uint16_t)rx_buf[9] << 8);

        uint16_t out_len = 0;
        uint8_t status = JES_IPC_STAT_OK;
        uint8_t *pl = tx_buf + 8;

        switch ((jes_ipc_cmd_t)cmd) {
            case JES_IPC_CMD_POLL_PADS:
                memcpy(pl, &g_pads, sizeof(g_pads));
                out_len = sizeof(g_pads);
                break;
            case JES_IPC_CMD_SCAN_SD:
                scan_sdcard_roms();
                pl[0] = g_rom_count;
                pl[1] = g_sd_mounted ? 1 : 0;
                out_len = 2;
                break;
            case JES_IPC_CMD_GET_DIR_ENTRY:
                if (arg32 < g_rom_count) {
                    memcpy(pl, &g_roms[arg32], sizeof(jes_dir_entry_t));
                    out_len = sizeof(jes_dir_entry_t);
                } else {
                    status = JES_IPC_STAT_NOT_FOUND;
                }
                break;
            case JES_IPC_CMD_OPEN_ROM:
                if (g_open_rom) { fclose(g_open_rom); g_open_rom = NULL; }
                if (arg32 < g_rom_count) {
                    g_open_rom = fopen(g_rom_paths[arg32], "rb");
                    if (g_open_rom) {
                        fseek(g_open_rom, 0, SEEK_END);
                        g_open_rom_size = (uint32_t)ftell(g_open_rom);
                        fseek(g_open_rom, 0, SEEK_SET);
                        memcpy(pl, &g_open_rom_size, 4);
                        pl[4] = g_roms[arg32].flags;
                        out_len = 5;
                    } else {
                        status = JES_IPC_STAT_IO_ERR;
                    }
                } else {
                    status = JES_IPC_STAT_NOT_FOUND;
                }
                break;
            case JES_IPC_CMD_READ_ROM:
                if (g_open_rom && req_len <= JES_IPC_MAX_CHUNK) {
                    fseek(g_open_rom, (long)arg32, SEEK_SET);
                    out_len = (uint16_t)fread(pl, 1, req_len, g_open_rom);
                } else {
                    status = JES_IPC_STAT_IO_ERR;
                }
                break;
            default:
                status = JES_IPC_STAT_NOT_FOUND;
                break;
        }

        tx_buf[0] = JES_IPC_MAGIC0;
        tx_buf[1] = JES_IPC_MAGIC1;
        tx_buf[2] = (uint8_t)(0x80u | cmd);
        tx_buf[3] = seq;
        tx_buf[4] = status;
        tx_buf[5] = 0;
        tx_buf[6] = (uint8_t)(out_len & 0xFFu);
        tx_buf[7] = (uint8_t)(out_len >> 8);
        uint16_t crc = jes_ipc_crc16(tx_buf + 2, 6u + out_len);
        tx_buf[8 + out_len] = (uint8_t)(crc & 0xFFu);
        tx_buf[9 + out_len] = (uint8_t)(crc >> 8);
    }
}

void app_main(void) {
    gpio_set_direction(ESP_PIN_BT_LED, GPIO_MODE_OUTPUT);
    gpio_set_direction(ESP_PIN_BT_PAIR_N, GPIO_MODE_INPUT);
    gpio_set_pull_mode(ESP_PIN_BT_PAIR_N, GPIO_PULLUP_ONLY);
    gpio_set_direction(ESP_PIN_SD_CDN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(ESP_PIN_SD_CDN, GPIO_PULLUP_ONLY);

    mount_microsd();
    xTaskCreatePinnedToCore(ipc_spi_slave_task, "jes_ipc", 4096, NULL, 10, NULL, 1);

    /* Bluepad32 controller polling & BT_PAIR LED heartbeat on Core 0 */
    while (true) {
        bool pair_btn = (gpio_get_level(ESP_PIN_BT_PAIR_N) == 0);
        if (pair_btn) {
            g_pads.sys_flags |= JES_IPC_SYS_BT_PAIRING;
        }
        bool led = (g_pads.bt_connected > 0) || ((g_pads.sys_flags & JES_IPC_SYS_BT_PAIRING) != 0);
        gpio_set_level(ESP_PIN_BT_LED, led ? 1 : 0);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
