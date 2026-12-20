cmake_minimum_required(VERSION 3.13)

# Build both RP2350B Cartridge Reader Dock firmwares (.uf2):
#   PICO_SDK_PATH=/path/to/pico-sdk cmake -B build -G Ninja
#   cmake --build build
set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/../common/boards" CACHE STRING "Custom board headers")
set(PICO_BOARD jes_dock_rp2350b CACHE STRING "Board type")

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(jes_cart_docks C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

function(add_jes_dock_target TARGET_NAME MACRO_DEF PIO_FILE)
    add_executable(${TARGET_NAME}
        src/main_rp2350.c
        src/dock_hal_rp2350.c
        src/dock_protocol.c
        src/nes_reader.c
        src/sms_reader.c
        src/usb_descriptors.c
    )
    pico_generate_pio_header(${TARGET_NAME} ${CMAKE_CURRENT_LIST_DIR}/${PIO_FILE})
    target_compile_definitions(${TARGET_NAME} PRIVATE ${MACRO_DEF}=1)
    target_include_directories(${TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/include
        ${CMAKE_CURRENT_LIST_DIR}/src
    )
    target_link_libraries(${TARGET_NAME}
        pico_stdlib
        hardware_pio
        hardware_clocks
        tinyusb_device
        tinyusb_board
    )
    pico_enable_stdio_usb(${TARGET_NAME} 0)
    pico_enable_stdio_uart(${TARGET_NAME} 0)
    pico_add_extra_outputs(${TARGET_NAME})
endfunction()

add_jes_dock_target(jes_nes_cart_dock JES_DOCK_TARGET_NES pio/nes_bus.pio)
add_jes_dock_target(jes_sms_cart_dock JES_DOCK_TARGET_SMS pio/sms_bus.pio)
