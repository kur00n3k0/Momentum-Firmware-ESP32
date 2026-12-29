#include <furi_hal_encoder.h>
#include <board_pins.h>
#include <furi.h>

#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_timer.h>

/* Every detent becomes a press and a release. The input service samples once per tick
 * and wants INPUT_DEBOUNCE_TICKS equal samples, so each has to last a little longer. */
#define ENCODER_PHASE_US (7 * 1000)

/* A push only turns into Ok when it is released, or held for this long without turning */
#define ENCODER_PUSH_HOLD_US (350 * 1000)

/* Contact bounce of the push button */
#define ENCODER_PUSH_DEBOUNCE_US (5 * 1000)

/* Turns that have not been reported yet. Dropping some beats running on after the hand. */
#define ENCODER_QUEUE_SIZE (8)

#define ENCODER_PINS (FuriHalEncoderPinEnd - FURI_HAL_ENCODER_PIN_BASE)

typedef enum {
    EncoderPushIdle,
    EncoderPushWaiting, /**< pushed, could still become Ok or a modifier */
    EncoderPushOk, /**< reported as Ok until released */
    EncoderPushModifier, /**< has been turned while pushed, never reported */
} EncoderPush;

typedef struct {
    GpioExtiCallback callback;
    void* context;
} EncoderCallback;

typedef struct {
    portMUX_TYPE lock;
    esp_timer_handle_t phase_timer;
    esp_timer_handle_t push_timer;
    EncoderCallback callbacks[ENCODER_PINS];
    volatile bool pressed[ENCODER_PINS];

    uint8_t state; /**< last two samples of A and B */
    int8_t position; /**< quarter steps since the last detent */

    uint8_t queue[ENCODER_QUEUE_SIZE]; /**< virtual pins to press */
    uint8_t queue_head;
    uint8_t queue_count;
    bool phase_running;
    uint8_t active; /**< pin that is pressed right now, 0 for none */

    EncoderPush push;
    bool push_level;
    int64_t push_time; /**< start of the push, us since boot */
} FuriHalEncoder;

static FuriHalEncoder encoder = {.lock = portMUX_INITIALIZER_UNLOCKED};

static void encoder_set(uint8_t pin, bool pressed) {
    const size_t index = pin - FURI_HAL_ENCODER_PIN_BASE;
    encoder.pressed[index] = pressed;
    const EncoderCallback* callback = &encoder.callbacks[index];
    if(callback->callback) callback->callback(callback->context);
}

static void encoder_queue(uint8_t pin) {
    bool start = false;

    portENTER_CRITICAL_SAFE(&encoder.lock);
    if(encoder.queue_count < ENCODER_QUEUE_SIZE) {
        encoder.queue[(encoder.queue_head + encoder.queue_count) % ENCODER_QUEUE_SIZE] = pin;
        encoder.queue_count++;
    }
    if(!encoder.phase_running) {
        encoder.phase_running = true;
        start = true;
    }
    portEXIT_CRITICAL_SAFE(&encoder.lock);

    if(start) esp_timer_start_once(encoder.phase_timer, 1);
}

/* Alternates between pressing the next queued pin and releasing it */
static void encoder_phase_callback(void* context) {
    UNUSED(context);

    if(encoder.active) {
        const uint8_t pin = encoder.active;
        encoder.active = 0;
        encoder_set(pin, false);
    } else {
        portENTER_CRITICAL(&encoder.lock);
        if(encoder.queue_count) {
            encoder.active = encoder.queue[encoder.queue_head];
            encoder.queue_head = (encoder.queue_head + 1) % ENCODER_QUEUE_SIZE;
            encoder.queue_count--;
        } else {
            encoder.phase_running = false;
        }
        portEXIT_CRITICAL(&encoder.lock);

        if(!encoder.active) return;
        encoder_set(encoder.active, true);
    }

    esp_timer_start_once(encoder.phase_timer, ENCODER_PHASE_US);
}

static void encoder_rotation_isr(void* context) {
    UNUSED(context);
    static const DRAM_ATTR int8_t steps[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};

    const uint8_t now = (gpio_get_level(BOARD_PIN_ENCODER_A) << 1) |
                        gpio_get_level(BOARD_PIN_ENCODER_B);
    if(now == (encoder.state & 3)) return;
    encoder.state = ((encoder.state << 2) | now) & 0xF;
    encoder.position += steps[encoder.state];

    /* The encoder rests with both contacts open or both closed, 2 edges per detent */
    if(now == 1 || now == 2) return;
    const int8_t position = encoder.position;
    encoder.position = 0;
    if(position > -2 && position < 2) return;

    bool sideways = false;
    portENTER_CRITICAL_ISR(&encoder.lock);
    if(encoder.push == EncoderPushWaiting) encoder.push = EncoderPushModifier;
    sideways = encoder.push == EncoderPushModifier;
    /* Turning while Ok is held down would press two keys at once */
    const bool ignore = encoder.push == EncoderPushOk;
    portEXIT_CRITICAL_ISR(&encoder.lock);
    if(ignore) return;

    if(sideways) {
        encoder_queue(position > 0 ? FuriHalEncoderPinRight : FuriHalEncoderPinLeft);
    } else {
        encoder_queue(position > 0 ? FuriHalEncoderPinDown : FuriHalEncoderPinUp);
    }
}

static void encoder_push_isr(void* context) {
    UNUSED(context);
    /* Fails when it is already running, every bounce restarts it */
    esp_timer_stop(encoder.push_timer);
    esp_timer_start_once(encoder.push_timer, ENCODER_PUSH_DEBOUNCE_US);
}

static void encoder_push_callback(void* context) {
    UNUSED(context);

    const bool level = !gpio_get_level(BOARD_PIN_ENCODER_KEY);
    const int64_t now = esp_timer_get_time();

    portENTER_CRITICAL(&encoder.lock);
    const EncoderPush before = encoder.push;
    if(level != encoder.push_level) {
        encoder.push_level = level;
        encoder.push = level ? EncoderPushWaiting : EncoderPushIdle;
        encoder.push_time = now;
    } else if(encoder.push == EncoderPushWaiting && now - encoder.push_time >= ENCODER_PUSH_HOLD_US) {
        encoder.push = EncoderPushOk;
    }
    const EncoderPush after = encoder.push;
    portEXIT_CRITICAL(&encoder.lock);

    if(after == EncoderPushWaiting) {
        /* Also gets here early when the contact bounces later on */
        const int64_t left = encoder.push_time + ENCODER_PUSH_HOLD_US - now;
        esp_timer_start_once(encoder.push_timer, MAX(left, 1));
        return;
    }
    if(after == before) return;

    if(after == EncoderPushOk) {
        encoder_set(FuriHalEncoderPinOk, true);
    } else if(before == EncoderPushOk) {
        encoder_set(FuriHalEncoderPinOk, false);
    } else if(before == EncoderPushWaiting) {
        /* Short push */
        encoder_queue(FuriHalEncoderPinOk);
    }
}

void furi_hal_encoder_init(void) {
    const esp_timer_create_args_t phase = {.callback = encoder_phase_callback, .name = "encoder"};
    furi_check(esp_timer_create(&phase, &encoder.phase_timer) == ESP_OK);
    const esp_timer_create_args_t push = {.callback = encoder_push_callback, .name = "push"};
    furi_check(esp_timer_create(&push, &encoder.push_timer) == ESP_OK);

    static const GpioPin pins[] = {
        {.pin = BOARD_PIN_ENCODER_A},
        {.pin = BOARD_PIN_ENCODER_B},
        {.pin = BOARD_PIN_ENCODER_KEY}};
    for(size_t i = 0; i < COUNT_OF(pins); i++) {
        furi_hal_gpio_init(&pins[i], GpioModeInterruptRiseFall, GpioPullUp, GpioSpeedLow);
    }

    encoder.state = (gpio_get_level(BOARD_PIN_ENCODER_A) << 1) |
                    gpio_get_level(BOARD_PIN_ENCODER_B);
    furi_hal_gpio_add_int_callback(&pins[0], encoder_rotation_isr, NULL);
    furi_hal_gpio_add_int_callback(&pins[1], encoder_rotation_isr, NULL);
    furi_hal_gpio_add_int_callback(&pins[2], encoder_push_isr, NULL);
}

bool furi_hal_encoder_pin_read(uint8_t pin) {
    furi_check(pin >= FURI_HAL_ENCODER_PIN_BASE && pin < FuriHalEncoderPinEnd);
    return !encoder.pressed[pin - FURI_HAL_ENCODER_PIN_BASE];
}

void furi_hal_encoder_pin_set_callback(uint8_t pin, GpioExtiCallback callback, void* context) {
    furi_check(pin >= FURI_HAL_ENCODER_PIN_BASE && pin < FuriHalEncoderPinEnd);
    EncoderCallback* target = &encoder.callbacks[pin - FURI_HAL_ENCODER_PIN_BASE];
    portENTER_CRITICAL(&encoder.lock);
    target->callback = callback;
    target->context = context;
    portEXIT_CRITICAL(&encoder.lock);
}
