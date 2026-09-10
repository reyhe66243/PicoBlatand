cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico_w)
set(FAMILY pico_w)

# Pull in SDK (supports either PICO_SDK_PATH env var or local repository)
if (NOT DEFINED PICO_SDK_PATH)
    if (EXISTS "${CMAKE_CURRENT_LIST_DIR}/pico-sdk/pico_sdk_init.cmake")
        set(PICO_SDK_PATH "${CMAKE_CURRENT_LIST_DIR}/pico-sdk")
    endif()
endif()

include(pico_sdk_import.cmake)

project(PicoBlatand C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_compile_definitions(CYW43_ENABLE_BLUETOOTH=1)

add_executable(PicoBlatand
    main.c
    usb_descriptors.c
    bth_device.c
)

target_include_directories(PicoBlatand PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
)

target_link_libraries(PicoBlatand
    hardware_flash
    pico_multicore
    pico_stdlib
    pico_sync
    pico_unique_id
    tinyusb_device
    tinyusb_board
    pico_cyw43_arch_none
    pico_btstack_cyw43
    pico_btstack_ble
)

pico_enable_stdio_usb(PicoBlatand 0)
pico_enable_stdio_uart(PicoBlatand 0)

pico_add_extra_outputs(PicoBlatand)
