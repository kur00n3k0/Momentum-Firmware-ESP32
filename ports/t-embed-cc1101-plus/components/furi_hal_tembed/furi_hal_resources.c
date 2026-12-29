#include <furi_hal_resources.h>
#include <furi_hal_encoder.h>
#include <board_pins.h>

const GpioPin gpio_button_up = {.pin = FuriHalEncoderPinUp};
const GpioPin gpio_button_down = {.pin = FuriHalEncoderPinDown};
const GpioPin gpio_button_right = {.pin = FuriHalEncoderPinRight};
const GpioPin gpio_button_left = {.pin = FuriHalEncoderPinLeft};
const GpioPin gpio_button_ok = {.pin = FuriHalEncoderPinOk};
const GpioPin gpio_button_back = {.pin = BOARD_PIN_BUTTON_BACK};

const GpioPin gpio_spi_sck = {.pin = BOARD_PIN_SPI_SCK};
const GpioPin gpio_spi_mosi = {.pin = BOARD_PIN_SPI_MOSI};
const GpioPin gpio_spi_miso = {.pin = BOARD_PIN_SPI_MISO};

const GpioPin gpio_display_cs = {.pin = BOARD_PIN_LCD_CS};
const GpioPin gpio_sdcard_cs = {.pin = BOARD_PIN_SD_CS};
const GpioPin gpio_subghz_cs = {.pin = BOARD_PIN_CC1101_CS};
const GpioPin gpio_nrf24_cs = {.pin = BOARD_PIN_NRF24_CS};
const GpioPin gpio_nrf24_ce = {.pin = BOARD_PIN_NRF24_CE};
const GpioPin gpio_cc1101_g0 = {.pin = BOARD_PIN_CC1101_GDO0};

/* The nRF24 pins under the names external applications know from the Flipper.
 * See the header for why the two chip-select names point at nothing. */
const GpioPin gpio_ext_pb2 = {.pin = BOARD_PIN_NRF24_CE};
const GpioPin gpio_ext_pc3 = {.pin = FURI_HAL_GPIO_PIN_NC};
const GpioPin gpio_ext_pa4 = {.pin = FURI_HAL_GPIO_PIN_NC};

const GpioPin gpio_infrared_rx = {.pin = BOARD_PIN_IR_RX};
const GpioPin gpio_infrared_tx = {.pin = BOARD_PIN_IR_TX};

const GpioPin gpio_nfc_reset = {.pin = BOARD_PIN_PN532_RST};
const GpioPin gpio_nfc_irq = {.pin = BOARD_PIN_PN532_IRQ};

const GpioPin gpio_periph_power = {.pin = BOARD_PIN_PWR_EN};

const GpioPin gpio_ibutton = {.pin = FURI_HAL_GPIO_PIN_NC};
const GpioPin gpio_speaker = {.pin = FURI_HAL_GPIO_PIN_NC};

const InputPin input_pins[] = {
    {.gpio = &gpio_button_up, .key = InputKeyUp, .inverted = true, .name = "Up"},
    {.gpio = &gpio_button_down, .key = InputKeyDown, .inverted = true, .name = "Down"},
    {.gpio = &gpio_button_right, .key = InputKeyRight, .inverted = true, .name = "Right"},
    {.gpio = &gpio_button_left, .key = InputKeyLeft, .inverted = true, .name = "Left"},
    {.gpio = &gpio_button_ok, .key = InputKeyOk, .inverted = true, .name = "OK"},
    {.gpio = &gpio_button_back, .key = InputKeyBack, .inverted = true, .name = "Back"},
};
const size_t input_pins_count = COUNT_OF(input_pins);

/* The board has no GPIO header with free pins, only the shared I2C on the Qwiic port and
 * the pins of the nRF24 on the Grove port */
const GpioPinRecord gpio_pins[] = {};
const size_t gpio_pins_count = 0;

void furi_hal_resources_init_early(void) {
    /* Everything on the shared SPI bus has to be deselected before the first transfer,
     * a floating CS makes the microSD card fail */
    static const GpioPin* const chip_selects[] = {
        &gpio_display_cs, &gpio_sdcard_cs, &gpio_subghz_cs, &gpio_nrf24_cs};
    for(size_t i = 0; i < COUNT_OF(chip_selects); i++) {
        furi_hal_gpio_write(chip_selects[i], true);
        furi_hal_gpio_init_simple(chip_selects[i], GpioModeOutputPushPull);
        furi_hal_gpio_write(chip_selects[i], true);
    }

    /* The infrared LED stays dark */
    furi_hal_gpio_write(&gpio_infrared_tx, false);
    furi_hal_gpio_init_simple(&gpio_infrared_tx, GpioModeOutputPushPull);

    furi_hal_gpio_write(&gpio_nrf24_ce, false);
    furi_hal_gpio_init_simple(&gpio_nrf24_ce, GpioModeOutputPushPull);

    /* CC1101 and LED ring. An unpowered CC1101 could disturb the bus through its pins. */
    furi_hal_gpio_write(&gpio_periph_power, true);
    furi_hal_gpio_init_simple(&gpio_periph_power, GpioModeOutputPushPull);
    furi_hal_gpio_write(&gpio_periph_power, true);
}

void furi_hal_resources_init(void) {
    furi_hal_gpio_init(&gpio_button_back, GpioModeInterruptRiseFall, GpioPullUp, GpioSpeedLow);
    furi_hal_encoder_init();
}

int32_t furi_hal_resources_get_ext_pin_number(const GpioPin* gpio) {
    UNUSED(gpio);
    return -1;
}

const GpioPinRecord* furi_hal_resources_pin_by_name(const char* name) {
    UNUSED(name);
    return NULL;
}

const GpioPinRecord* furi_hal_resources_pin_by_number(uint8_t number) {
    UNUSED(number);
    return NULL;
}
