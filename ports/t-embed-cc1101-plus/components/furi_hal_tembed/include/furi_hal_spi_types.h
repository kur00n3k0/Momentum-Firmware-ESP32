/**
 * @file furi_hal_spi_types.h
 * SPI devices. All of them share one bus, ESP-IDF arbitrates between them, the display
 * and the microSD card.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <furi_hal_gpio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FuriHalSpiDevice FuriHalSpiDevice;

typedef struct {
    FuriHalSpiDevice* device; /**< driver state */
    const GpioPin* miso;
    const GpioPin* mosi;
    const GpioPin* sck;
    const GpioPin* cs;
    uint32_t clock_hz;
} FuriHalSpiBusHandle;

/* Kept for source compatibility, the bus is set up once at boot */
typedef struct FuriHalSpiBus FuriHalSpiBus;

#ifdef __cplusplus
}
#endif
