set(srcs
    "../src/main_esp32.c"
    "../src/jes_bluepad_platform.c"
    "../src/jes_esp_ipc.c"
    "../src/jes_esp_save.c"
    "../src/jes_esp_disk.c"
)

idf_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "../src" "../../common" "../../chipset"
    REQUIRES bluepad32 btstack driver fatfs sdmmc nvs_flash esp_timer
)
