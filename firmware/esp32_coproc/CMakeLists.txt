# JES Phase 0 Rev 0.7 — ESP32-WROOM-32E-N8 Wireless Controller & microSD Co-Processor
# Build with ESP-IDF v5.5+ and Bluepad32:
#   BLUEPAD32_ROOT=/path/to/bluepad32 idf.py set-target esp32 && idf.py build
cmake_minimum_required(VERSION 3.16)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

if(NOT DEFINED BLUEPAD32_ROOT AND DEFINED ENV{BLUEPAD32_ROOT})
    set(BLUEPAD32_ROOT "$ENV{BLUEPAD32_ROOT}")
endif()
if(NOT BLUEPAD32_ROOT OR NOT EXISTS "${BLUEPAD32_ROOT}/src/components/bluepad32")
    message(FATAL_ERROR "Set BLUEPAD32_ROOT to your Bluepad32 checkout (https://github.com/ricardoquesada/bluepad32)")
endif()

set(ENV{BTSTACK_ROOT} "${BLUEPAD32_ROOT}/external/btstack")
set(EXTRA_COMPONENT_DIRS "${BLUEPAD32_ROOT}/src/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include($ENV{BTSTACK_ROOT}/port/esp32/components/btstack/cmake/BTstack_project.cmake)

project(jes_esp32_coproc)
