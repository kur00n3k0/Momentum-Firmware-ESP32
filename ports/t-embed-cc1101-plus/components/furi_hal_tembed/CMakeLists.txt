set(SRCS
    "furi_hal_core.c"
    "furi_hal_encoder.c"
    "furi_hal_gpio.c")

if(CONFIG_TEMBED_APP_FIRMWARE)
    list(APPEND SRCS
        "ble_aci.c"
        "ble_nimble.c"
        "bq25896_tembed.c"
        "furi_hal.c"
        "furi_hal_bt.c"
        "furi_hal_display.c"
        "furi_hal_flash.c"
        "furi_hal_i2c.c"
        "furi_hal_infrared.c"
        "furi_hal_light.c"
        "furi_hal_power.c"
        "furi_hal_resources.c"
        "furi_hal_rtc.c"
        "furi_hal_sd.c"
        "furi_hal_serial.c"
        "furi_hal_speaker.c"
        "furi_hal_spi.c"
        "furi_hal_stubs.c"
        "wifi_marauder_native.c"
        "wifi_marauder_protocol.c"
        "furi_hal_subghz.c"
        "furi_hal_usb.c"
        "furi_hal_version.c"
        "pn532.c"
        "u8g2_glue.c"
        "usbd_esp32s3_otgfs.c"
        "${MOMENTUM_ROOT}/targets/f7/furi_hal/furi_hal_usb_hid.c"
        "${MOMENTUM_ROOT}/lib/libusb_stm32/src/usbd_core.c"
        "${MOMENTUM_ROOT}/lib/drivers/cc1101.c")
    # Bluetooth, on top of ble_aci.c
    set(BLE_GLUE "${MOMENTUM_ROOT}/targets/f7/ble_glue")
    list(APPEND SRCS
        "${BLE_GLUE}/extra_beacon.c"
        "${BLE_GLUE}/gap.c"
        "${BLE_GLUE}/furi_ble/event_dispatcher.c"
        "${BLE_GLUE}/furi_ble/gatt.c"
        "${BLE_GLUE}/profiles/serial_profile.c"
        "${BLE_GLUE}/services/battery_service.c"
        "${BLE_GLUE}/services/dev_info_service.c"
        "${BLE_GLUE}/services/serial_service.c"
        "${MOMENTUM_ROOT}/lib/ble_profile/extra_profiles/hid_profile.c"
        "${MOMENTUM_ROOT}/lib/ble_profile/extra_services/hid_service.c")
else()
    list(APPEND SRCS "furi_hal_minimal.c")
endif()

# Headers of the port come first. The f7 ones are only used where they do not depend on the
# STM32: rtc, flash, serial, usb_cdc and a few more.
idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS
        "include"
        "${MOMENTUM_ROOT}/targets/furi_hal_include"
        "${MOMENTUM_ROOT}/targets/f7/furi_hal"
        "${MOMENTUM_ROOT}/targets/f7/ble_glue"
        "${MOMENTUM_ROOT}/lib/ble_profile"
        "${MOMENTUM_ROOT}/lib/stm32wb_copro/wpan"
        "${MOMENTUM_ROOT}/lib/libusb_stm32/inc"
        "${MOMENTUM_ROOT}/lib/toolbox"
        "${MOMENTUM_ROOT}/lib/datetime"
        "${MOMENTUM_ROOT}/lib/drivers"
        "${MOMENTUM_ROOT}"
    PRIV_REQUIRES
        furi
        momentum
        app_update
        bootloader_support
        bt
        esp_driver_gpio
        esp_driver_gptimer
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_mcpwm
        esp_driver_rmt
        esp_driver_sdspi
        esp_driver_spi
        esp_driver_usb_serial_jtag
        esp_event
        esp_hw_support
        esp_lcd
        esp_netif
        esp_rom
        esp_timer
        esp_wifi
        nvs_flash
        sdmmc
        usb)

momentum_component(${COMPONENT_LIB})

# For the random address, which is not used
set_source_files_properties("${MOMENTUM_ROOT}/targets/f7/ble_glue/gap.c"
    PROPERTIES COMPILE_OPTIONS "-DLL_FLASH_GetUDN()=0")

# Register layouts made of enum bit fields, see there. Not for files that include ESP-IDF
# headers, their structures would change too.
set_source_files_properties(
    "bq25896_tembed.c"
    "${MOMENTUM_ROOT}/lib/drivers/cc1101.c"
    PROPERTIES COMPILE_OPTIONS "-fshort-enums")
