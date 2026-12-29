set(SRCS "main.c")
set(PRIV_REQUIRES furi furi_hal_tembed momentum)

# Requirements are collected before Kconfig is evaluated, so they are unconditional
list(APPEND PRIV_REQUIRES
    app_update
    esp_adc
    esp_app_format
    esp_driver_gpio
    esp_driver_i2c
    esp_driver_i2s
    esp_driver_ledc
    esp_driver_sdspi
    esp_driver_spi
    esp_driver_usb_serial_jtag
    esp_hw_support
    esp_lcd
    esp_psram
    esp_timer
    espcoredump
    fatfs
    sdmmc
    spi_flash)

if(CONFIG_TEMBED_APP_SMOKE)
    list(APPEND SRCS "smoke_test.c")
elseif(CONFIG_TEMBED_APP_HWDIAG)
    list(APPEND SRCS "hwdiag.c")
endif()

idf_component_register(SRCS ${SRCS} INCLUDE_DIRS "." PRIV_REQUIRES ${PRIV_REQUIRES})

momentum_component(${COMPONENT_LIB})
