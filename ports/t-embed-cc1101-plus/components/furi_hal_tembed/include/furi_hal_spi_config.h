#pragma once

#include <furi_hal_spi_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/** CC1101 */
extern const FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz;

/** nRF24L01+, on the Flipper this is a module on the GPIO header */
extern const FuriHalSpiBusHandle furi_hal_spi_bus_handle_external;
extern const FuriHalSpiBusHandle furi_hal_spi_bus_handle_external_extra;

#ifdef __cplusplus
}
#endif
