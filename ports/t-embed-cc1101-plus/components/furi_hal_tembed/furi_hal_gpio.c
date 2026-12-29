#include <furi_hal_gpio.h>
#include <furi_hal_encoder.h>
#include <furi.h>

#include <driver/gpio.h>

static bool furi_hal_gpio_isr_ready = false;

static inline bool furi_hal_gpio_is_virtual(const GpioPin* gpio) {
    return gpio->pin >= FURI_HAL_ENCODER_PIN_BASE;
}

static inline bool furi_hal_gpio_is_connected(const GpioPin* gpio) {
    return gpio->pin != FURI_HAL_GPIO_PIN_NC;
}

void furi_hal_gpio_init_simple(const GpioPin* gpio, const GpioMode mode) {
    furi_hal_gpio_init(gpio, mode, GpioPullNo, GpioSpeedLow);
}

void furi_hal_gpio_init(
    const GpioPin* gpio,
    const GpioMode mode,
    const GpioPull pull,
    const GpioSpeed speed) {
    furi_check(gpio);
    /* Always inputs with a pull-up and an interrupt on both edges */
    if(furi_hal_gpio_is_virtual(gpio)) return;

    gpio_config_t config = {
        .pin_bit_mask = 1ULL << gpio->pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = (pull == GpioPullUp) ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = (pull == GpioPullDown) ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    switch(mode) {
    case GpioModeInput:
        break;
    case GpioModeOutputPushPull:
        /* Input stays enabled so that the pin can be read back, as on STM32 */
        config.mode = GPIO_MODE_INPUT_OUTPUT;
        break;
    case GpioModeOutputOpenDrain:
        config.mode = GPIO_MODE_INPUT_OUTPUT_OD;
        break;
    case GpioModeAnalog:
        config.mode = GPIO_MODE_DISABLE;
        break;
    case GpioModeInterruptRise:
        config.intr_type = GPIO_INTR_POSEDGE;
        break;
    case GpioModeInterruptFall:
        config.intr_type = GPIO_INTR_NEGEDGE;
        break;
    case GpioModeInterruptRiseFall:
        config.intr_type = GPIO_INTR_ANYEDGE;
        break;
    default:
        furi_crash();
    }

    furi_check(gpio_config(&config) == ESP_OK);

    if(mode == GpioModeOutputPushPull || mode == GpioModeOutputOpenDrain) {
        furi_check(gpio_set_drive_capability(gpio->pin, (gpio_drive_cap_t)speed) == ESP_OK);
    }
}

void furi_hal_gpio_add_int_callback(const GpioPin* gpio, GpioExtiCallback cb, void* ctx) {
    furi_check(gpio);
    furi_check(cb);
    if(!furi_hal_gpio_is_connected(gpio)) return;

    if(furi_hal_gpio_is_virtual(gpio)) {
        furi_hal_encoder_pin_set_callback(gpio->pin, cb, ctx);
        return;
    }

    if(!furi_hal_gpio_isr_ready) {
        /* Another ESP-IDF driver may have installed the service already */
        const esp_err_t ret = gpio_install_isr_service(0);
        furi_check(ret == ESP_OK || ret == ESP_ERR_INVALID_STATE);
        furi_hal_gpio_isr_ready = true;
    }

    furi_check(gpio_isr_handler_add(gpio->pin, cb, ctx) == ESP_OK);
}

void furi_hal_gpio_enable_int_callback(const GpioPin* gpio) {
    furi_check(gpio);
    if(furi_hal_gpio_is_virtual(gpio)) return;
    furi_check(gpio_intr_enable(gpio->pin) == ESP_OK);
}

void furi_hal_gpio_disable_int_callback(const GpioPin* gpio) {
    furi_check(gpio);
    if(furi_hal_gpio_is_virtual(gpio)) return;
    furi_check(gpio_intr_disable(gpio->pin) == ESP_OK);
}

void furi_hal_gpio_remove_int_callback(const GpioPin* gpio) {
    furi_check(gpio);
    if(!furi_hal_gpio_is_connected(gpio)) return;
    if(furi_hal_gpio_is_virtual(gpio)) {
        furi_hal_encoder_pin_set_callback(gpio->pin, NULL, NULL);
        return;
    }
    furi_check(gpio_isr_handler_remove(gpio->pin) == ESP_OK);
}

void furi_hal_gpio_write(const GpioPin* gpio, const bool state) {
    if(furi_hal_gpio_is_virtual(gpio)) return;
    gpio_set_level(gpio->pin, state);
}

bool furi_hal_gpio_read(const GpioPin* gpio) {
    if(!furi_hal_gpio_is_connected(gpio)) return false;
    if(furi_hal_gpio_is_virtual(gpio)) return furi_hal_encoder_pin_read(gpio->pin);
    return gpio_get_level(gpio->pin) != 0;
}
