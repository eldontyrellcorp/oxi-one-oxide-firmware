cmake_minimum_required(VERSION 3.20)

set(OXI_ONE_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/../sdk" CACHE PATH "OXI ONE MK1 SDK checkout (with submodules)")
option(OXIDE_DEBUG "Enable the SDK's USB debug interface (dev only: lets USB read RAM)" ON)

set(CMAKE_TOOLCHAIN_FILE ${OXI_ONE_SDK_DIR}/cmake/arm-none-eabi.cmake)
project(oxide C CXX ASM)

add_subdirectory(${OXI_ONE_SDK_DIR} oxi_one_sdk)

oxi_one_add_firmware(oxide src/main.c src/seq.c src/persist.c src/backup.c src/undo.c src/euclid.c src/gfx.c src/ui.c src/ble.c src/mext.c src/monome_usb.c ${OXI_ONE_TINYUSB_DIR}/class/cdc/cdc_device.c USB_NAME "OXIDE")
target_include_directories(oxide PRIVATE src)
# The monome grid mode changes the USB names while it is on: the SDK's string callback is wrapped (monome_usb.c).
target_link_options(oxide PRIVATE -Wl,--wrap=tud_descriptor_string_cb)
target_compile_options(oxide PRIVATE -Wall -Wextra)
if(OXIDE_DEBUG)
    target_compile_definitions(oxide PRIVATE OXIDE_DEBUG)
endif()
