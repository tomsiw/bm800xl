cmake_minimum_required(VERSION 3.13)

# This project is built against a separately installed Pico SDK.  Pass the
# path with -DPICO_SDK_PATH=..., or set the PICO_SDK_PATH environment variable.
if (NOT DEFINED PICO_SDK_PATH)
    if (DEFINED ENV{PICO_SDK_PATH})
        set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
    else()
        message(FATAL_ERROR
            "PICO_SDK_PATH is not set.  Pass -DPICO_SDK_PATH=<pico-sdk> or "
            "set the PICO_SDK_PATH environment variable.")
    endif()
endif()

if (NOT DEFINED PICO_BOARD)
    set(PICO_BOARD pico CACHE STRING "Pico board type")
endif()

include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(key_pico_controller C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

pico_sdk_init()

add_executable(key_pico_controller
    src/main.c
    src/keyboard.c
    src/keymap_xl.c
    src/keymap_xe.c
    src/status_led.c
    src/usb_descriptors.c
)

target_include_directories(key_pico_controller PRIVATE src)

target_link_libraries(key_pico_controller
    pico_stdlib
    tinyusb_device
    tinyusb_board
)

# Pico W has its LED on the wireless chip.  The plain Pico uses
# PICO_DEFAULT_LED_PIN; the source handles either.
if (PICO_CYW43_SUPPORTED)
    target_compile_definitions(key_pico_controller PRIVATE
        KEY_PICO_USE_CYW43=1
    )
    target_link_libraries(key_pico_controller pico_cyw43_arch_none)
endif()

# USB is used by TinyUSB for the HID keyboard, not by stdio.  Keeping both
# stdio transports off prevents a CDC interface from appearing alongside it.
pico_enable_stdio_usb(key_pico_controller 0)
pico_enable_stdio_uart(key_pico_controller 0)

pico_add_extra_outputs(key_pico_controller)

# The firmware is deliberately warning-clean.
target_compile_options(key_pico_controller PRIVATE
    -Wall
    -Wextra
    -Wno-unused-parameter
)
