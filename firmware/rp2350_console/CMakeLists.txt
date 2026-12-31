cmake_minimum_required(VERSION 3.13)

# Build JES Phase 0 Rev 0.7 RP2350B Console Firmware (.uf2):
#   PICO_SDK_PATH=/path/to/pico-sdk PICO_PIO_USB_DIR=/path/to/Pico-PIO-USB \
#     cmake -B build -G Ninja && cmake --build build
set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/../common/boards" CACHE STRING "Custom board headers")
set(PICO_BOARD jes_rp2350b CACHE STRING "Board type")

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(jes_phase0_console C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

# Locate Pico-PIO-USB (via -DPICO_PIO_USB_DIR=... or env PICO_PIO_USB_DIR)
if(NOT DEFINED PICO_PIO_USB_DIR AND DEFINED ENV{PICO_PIO_USB_DIR})
    set(PICO_PIO_USB_DIR "$ENV{PICO_PIO_USB_DIR}")
endif()
if(NOT PICO_PIO_USB_DIR OR NOT EXISTS "${PICO_PIO_USB_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Set PICO_PIO_USB_DIR to your Pico-PIO-USB checkout (https://github.com/sekigon-gonnoc/Pico-PIO-USB)")
endif()

add_subdirectory("${PICO_PIO_USB_DIR}" pico_pio_usb_build)

add_executable(jes_phase0_console
    src/main_console.c
    src/jes_usb_cdc.c
    src/jes_psram.c
    src/mcp23s17.c
    src/jes_selftest.c
    src/hstx_hdmi.c
    src/jes_hdmi_lines.c
    src/jes_painter.c
    src/jes_hdmi_audio.c
    src/esp32_ipc_client.c
    src/jes_mnx_disk.c
    src/jacc_cart_bridge.c
    src/jacc_pio_usb.c
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c
    ../chipset/jes_chipset.c
    ../chipset/jes_micronix.c
    ../chipset/jes_netcard.c
    ../chipset/jes_term80.c
    ../chipset/jes_osd.c
)

pico_generate_pio_header(jes_phase0_console ${CMAKE_CURRENT_LIST_DIR}/pio/jes_dual_cpu_bus.pio)

target_include_directories(jes_phase0_console PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${CMAKE_CURRENT_LIST_DIR}/../chipset
    ${CMAKE_CURRENT_LIST_DIR}/../common
    ${CMAKE_CURRENT_LIST_DIR}/../cart_dock/include
)

target_compile_definitions(jes_phase0_console PRIVATE
    PIO_USB_USE_TINYUSB=1
    PIO_USB_DP_PIN_DEFAULT=20
    PICO_STACK_SIZE=0x2000
    PICO_CORE1_STACK_SIZE=0x2000
)

target_link_libraries(jes_phase0_console
    pico_stdlib
    pico_multicore
    hardware_spi
    hardware_pio
    hardware_dma
    hardware_pll
    hardware_clocks
    pico_pio_usb
    tinyusb_device
    tinyusb_host
    tinyusb_board
)

pico_set_linker_script(jes_phase0_console ${CMAKE_CURRENT_LIST_DIR}/memmap_jes_rp2350b.ld)
pico_enable_stdio_usb(jes_phase0_console 0)
pico_enable_stdio_uart(jes_phase0_console 0)
pico_add_extra_outputs(jes_phase0_console)
