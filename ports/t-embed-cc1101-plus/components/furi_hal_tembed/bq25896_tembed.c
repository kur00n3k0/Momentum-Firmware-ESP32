/**
 * @file bq25896_tembed.c
 * The shared charger driver without its reset
 *
 * bq25896_init() resets the charger to its power-on defaults, which allow about 2 A of
 * charge current. The battery of this board takes 600 mA at most, so the reset must not
 * happen, and the limit has to be written before anything else.
 */
#define bq25896_init bq25896_init_with_reset
#include <drivers/bq25896.c>
#undef bq25896_init

#include <core/common_defines.h>
#include <board_pins.h>

/* The registers are bit fields with enums in them. They only match the chip when enums are as
 * small as possible, the default on ARM but not here: see the options of this file in
 * CMakeLists.txt. */
_Static_assert(sizeof(bq25896_regs_t) == 0x15, "Build with -fshort-enums");

bool bq25896_init(const FuriHalI2cBusHandle* handle);

bool bq25896_init(const FuriHalI2cBusHandle* handle) {
    /* Complete values, they do not depend on what another firmware has left behind. All but
     * the charge current are the ones the board was delivered with, plus the changes that
     * the original bq25896_init() makes to them. */
    static const struct {
        uint8_t reg;
        uint8_t value;
    } setup[] = {
        /* Charge current limit, 64 mA steps. First, everything else can wait. */
        {0x04, BOARD_CHARGE_LIMIT_MA / 64},
        /* ADC converts all the time, input current optimizer and detection on */
        {0x02, 0xD1},
        /* Watchdog off: it would bring back the default charge current of 2 A.
         * Termination and the 12 h safety timer on. */
        {0x07, 0x8D},
        /* Charging on, boost off, system voltage at least 3.5 V */
        {0x03, 0x1A},
        /* Boost: 5.062 V, 1.4 A */
        {0x0A, 0x83},
    };

    bool result = true;
    for(size_t i = 0; i < COUNT_OF(setup); i++) {
        result &= furi_hal_i2c_write_reg_8(
            handle, BQ25896_ADDRESS, setup[i].reg, setup[i].value, BQ25896_I2C_TIMEOUT);
    }

    result &= furi_hal_i2c_read_mem(
        handle,
        BQ25896_ADDRESS,
        0x00,
        (uint8_t*)&bq25896_regs,
        sizeof(bq25896_regs),
        BQ25896_I2C_TIMEOUT);

    return result && bq25896_regs.r04.ICHG == BOARD_CHARGE_LIMIT_MA / 64 &&
           bq25896_regs.r07.WATCHDOG == WatchdogDisable;
}
