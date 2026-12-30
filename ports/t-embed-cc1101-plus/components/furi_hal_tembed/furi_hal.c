/**
 * @file furi_hal.c
 * Order of initialization, the counterpart of targets/f7/furi_hal/furi_hal.c
 */
#include <furi_hal.h>
#include <pn532.h>

#define TAG "FuriHal"

static bool normal_boot = false;

void furi_hal_set_is_normal_boot(bool value) {
    normal_boot = value;
}

bool furi_hal_is_normal_boot(void) {
    return normal_boot;
}

void furi_hal_init_early(void) {
    furi_hal_cortex_init_early();
    furi_hal_resources_init_early();
    furi_hal_rtc_init_early();
    furi_hal_version_init();
}

void furi_hal_init(void) {
    furi_hal_random_init();
    furi_hal_rtc_init();
    furi_hal_usb_init();
    /* Not before the I2C, SPI and gauge are up: the settings of the backlight need them */
    furi_hal_i2c_init_early();
    furi_hal_i2c_init();
    furi_hal_spi_config_init_early();
    furi_hal_spi_config_init();
    furi_hal_light_init();
    furi_hal_resources_init();
    furi_hal_region_init();
    furi_hal_speaker_init();
    furi_hal_power_init();
    furi_hal_subghz_init();
    pn532_init();
    furi_hal_vibro_init();
    furi_hal_serial_control_init();

    FURI_LOG_I(TAG, "Init OK");
}
