/**
 * @file furi_hal_resources.h
 * Board resources under the names the firmware knows from the Flipper
 */
#pragma once

#include <furi.h>
#include <furi_hal_adc.h>
#include <furi_hal_pwm.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Input Related Constants */
#define INPUT_DEBOUNCE_TICKS 4

/* Input Keys */
typedef enum {
    InputKeyUp,
    InputKeyDown,
    InputKeyRight,
    InputKeyLeft,
    InputKeyOk,
    InputKeyBack,
    InputKeyMAX, /**< Special value */
} InputKey;

/* Light */
typedef enum {
    LightRed = (1 << 0),
    LightGreen = (1 << 1),
    LightBlue = (1 << 2),
    LightBacklight = (1 << 3),
} Light;

typedef struct {
    const GpioPin* gpio;
    const InputKey key;
    const bool inverted;
    const char* name;
} InputPin;

typedef struct {
    const GpioPin* pin;
    const char* name;
    const FuriHalAdcChannel channel;
    const FuriHalPwmOutputId pwm_output;
    const uint8_t number;
    const bool debug;
} GpioPinRecord;

extern const InputPin input_pins[];
extern const size_t input_pins_count;

extern const GpioPinRecord gpio_pins[];
extern const size_t gpio_pins_count;

/* Virtual pins driven by furi_hal_encoder.c */
extern const GpioPin gpio_button_up;
extern const GpioPin gpio_button_down;
extern const GpioPin gpio_button_right;
extern const GpioPin gpio_button_left;
extern const GpioPin gpio_button_ok;
/* A real one */
extern const GpioPin gpio_button_back;

extern const GpioPin gpio_spi_sck;
extern const GpioPin gpio_spi_mosi;
extern const GpioPin gpio_spi_miso;

extern const GpioPin gpio_display_cs;
extern const GpioPin gpio_sdcard_cs;
extern const GpioPin gpio_subghz_cs;
extern const GpioPin gpio_nrf24_cs;
extern const GpioPin gpio_nrf24_ce;
extern const GpioPin gpio_cc1101_g0;

/* Names of the Flipper's GPIO header that external applications use for their nRF24
 * module. Here the radio is on the board:
 *   gpio_ext_pb2 is its CE line, the CE of the module on the Flipper.
 *   gpio_ext_pc3 and gpio_ext_pa4 are the chip selects of the two external SPI handles on
 *   the Flipper. This board has one, gpio_nrf24_cs, which the SPI peripheral selects itself;
 *   the apps only park the pin they did not select, so both names point at nothing here. */
extern const GpioPin gpio_ext_pb2;
extern const GpioPin gpio_ext_pc3;
extern const GpioPin gpio_ext_pa4;

extern const GpioPin gpio_infrared_rx;
extern const GpioPin gpio_infrared_tx;

extern const GpioPin gpio_nfc_reset;
extern const GpioPin gpio_nfc_irq;

extern const GpioPin gpio_periph_power;

/* Not connected. The Sub-GHz application selects one of them as the output for a copy of the
 * received signal, furi_hal_subghz.c compares the pointers. */
extern const GpioPin gpio_ibutton;
extern const GpioPin gpio_speaker;

void furi_hal_resources_init_early(void);

void furi_hal_resources_init(void);

/** Get a corresponding external connector pin number for a gpio
 *
 * @param      gpio  GpioPin
 *
 * @return     pin number or -1 if gpio is not on the external connector
 */
int32_t furi_hal_resources_get_ext_pin_number(const GpioPin* gpio);

const GpioPinRecord* furi_hal_resources_pin_by_name(const char* name);

const GpioPinRecord* furi_hal_resources_pin_by_number(uint8_t number);

#ifdef __cplusplus
}
#endif
