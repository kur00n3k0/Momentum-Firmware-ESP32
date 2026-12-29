/**
 * @file furi_hal_i2c_types.h
 * The board has a single I2C bus. Both handles of the Flipper point to it.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FuriHalI2cBus FuriHalI2cBus;

typedef struct {
    FuriHalI2cBus* bus;
} FuriHalI2cBusHandle;

#ifdef __cplusplus
}
#endif
