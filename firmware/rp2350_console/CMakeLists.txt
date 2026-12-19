cmake_minimum_required(VERSION 3.13)

# Build JES Phase 0 Rev 0.4 RP2350B Console Firmware (.uf2):
#   PICO_SDK_PATH=/path/to/pico-sdk cmake -B build -DPICO_BOARD=pico2 -G Ninja
#   cmake --build build
set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD pico2 CACHE STRING "Board type")

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(jes_phase0_console C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_executable(jes_phase0_console
    src/main_console.c
    src/mcp23s17.c
    src/jes_selftest.c
    src/hstx_hdmi.c
    src/jacc_cart_bridge.c
    ../chipset/jes_chipset.c
)

pico_generate_pio_header(jes_phase0_console ${CMAKE_CURRENT_LIST_DIR}/pio/jes_dual_cpu_bus.pio)

target_include_directories(jes_phase0_console PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${CMAKE_CURRENT_LIST_DIR}/../chipset
    ${CMAKE_CURRENT_LIST_DIR}/../common
    ${CMAKE_CURRENT_LIST_DIR}/../cart_dock/include
)

target_link_libraries(jes_phase0_console
    pico_stdlib
    pico_multicore
    hardware_spi
    hardware_pio
    hardware_dma
    hardware_clocks
)

pico_enable_stdio_usb(jes_phase0_console 1)
pico_enable_stdio_uart(jes_phase0_console 0)
pico_add_extra_outputs(jes_phase0_console)
