/**
 * @file furi_hal_light.c
 * Backlight, and the LED ring in the role of the Flipper's status LED
 */
#include <furi_hal_light.h>
#include <furi_hal_display.h>
#include <furi_hal_resources.h>
#include <board_pins.h>
#include <furi.h>

#include <SK6805.h>
#include <momentum/settings.h>
#include <rgb_backlight.h>

#include <driver/rmt_tx.h>

#define TAG "FuriHalLight"

/* 8 LEDs at full power are blinding and draw about 0.4 A. The status LED of the Flipper
 * is a single one, a sixteenth is plenty. */
#define RING_DIVIDER (16)

#define RING_RESOLUTION_HZ (10 * 1000 * 1000)
#define RING_SYMBOLS       (BOARD_WS2812_LED_COUNT * 24)

typedef struct {
    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
    FuriMutex* mutex;
    FuriTimer* blink_timer;
    rmt_symbol_word_t symbols[RING_SYMBOLS]; /**< read by the driver while sending */
    uint8_t color[3]; /**< red, green, blue */

    Light blink_light;
    uint8_t blink_brightness;
    uint16_t blink_on_time;
    uint16_t blink_period;
    bool blink_active;
    bool blink_on;
} FuriHalLight;

static FuriHalLight furi_hal_light = {};

/* Mutex is held */
static void furi_hal_light_ring_update(void) {
    /* The symbols must not change while they are being sent */
    rmt_tx_wait_all_done(furi_hal_light.channel, 100);

    static const Light lights[3] = {LightRed, LightGreen, LightBlue};
    uint8_t color[3];
    for(size_t i = 0; i < COUNT_OF(color); i++) {
        uint8_t value = furi_hal_light.color[i];
        if(furi_hal_light.blink_active && (furi_hal_light.blink_light & lights[i])) {
            value = furi_hal_light.blink_on ? furi_hal_light.blink_brightness : 0;
        }
        /* Round up, a dim light is not the same as none */
        color[i] = (value + RING_DIVIDER - 1) / RING_DIVIDER;
    }

    /* WS2812: green first, most significant bit first. 0: 0.3 us high, 0.9 us low.
     * 1: 0.9 us high, 0.3 us low. */
    const uint32_t grb = (color[1] << 16) | (color[0] << 8) | color[2];
    for(size_t i = 0; i < RING_SYMBOLS; i++) {
        const bool bit = grb & (1 << (23 - i % 24));
        furi_hal_light.symbols[i] = (rmt_symbol_word_t){
            .level0 = 1, .duration0 = bit ? 9 : 3, .level1 = 0, .duration1 = bit ? 3 : 9};
    }

    const rmt_transmit_config_t config = {.loop_count = 0};
    rmt_transmit(
        furi_hal_light.channel,
        furi_hal_light.encoder,
        furi_hal_light.symbols,
        sizeof(furi_hal_light.symbols),
        &config);
}

static void furi_hal_light_lock(void) {
    furi_check(furi_mutex_acquire(furi_hal_light.mutex, FuriWaitForever) == FuriStatusOk);
}

static void furi_hal_light_unlock(void) {
    furi_check(furi_mutex_release(furi_hal_light.mutex) == FuriStatusOk);
}

static void furi_hal_light_blink_callback(void* context) {
    UNUSED(context);
    furi_hal_light_lock();
    if(furi_hal_light.blink_active) {
        furi_hal_light.blink_on = !furi_hal_light.blink_on;
        furi_hal_light_ring_update();
        const uint16_t time = furi_hal_light.blink_on ?
                                  furi_hal_light.blink_on_time :
                                  furi_hal_light.blink_period - furi_hal_light.blink_on_time;
        furi_timer_start(furi_hal_light.blink_timer, MAX(time, 1));
    }
    furi_hal_light_unlock();
}

void furi_hal_light_init(void) {
    furi_hal_light.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    furi_hal_light.blink_timer =
        furi_timer_alloc(furi_hal_light_blink_callback, FuriTimerTypeOnce, NULL);

    const rmt_tx_channel_config_t channel = {
        .gpio_num = BOARD_PIN_WS2812,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RING_RESOLUTION_HZ,
        .mem_block_symbols = 48,
        .trans_queue_depth = 1,
    };
    furi_check(rmt_new_tx_channel(&channel, &furi_hal_light.channel) == ESP_OK);
    const rmt_copy_encoder_config_t encoder = {};
    furi_check(rmt_new_copy_encoder(&encoder, &furi_hal_light.encoder) == ESP_OK);
    furi_check(rmt_enable(furi_hal_light.channel) == ESP_OK);

    furi_hal_light_ring_update();
    furi_hal_display_init();

    FURI_LOG_I(TAG, "Init OK");
}

void furi_hal_light_set(Light light, uint8_t value) {
    if(light & (LightRed | LightGreen | LightBlue)) {
        furi_hal_light_lock();
        if(light & LightRed) furi_hal_light.color[0] = value;
        if(light & LightGreen) furi_hal_light.color[1] = value;
        if(light & LightBlue) furi_hal_light.color[2] = value;
        furi_hal_light_ring_update();
        furi_hal_light_unlock();
    }

    if(light & LightBacklight) {
        /* On a Flipper with RGB backlight this changes the LEDs behind the display. Here it
         * is the color of the background, brightness is separate. */
        if(momentum_settings.rgb_backlight && value) rgb_backlight_update(255, false);
        furi_hal_display_set_backlight(value);
    }
}

void furi_hal_light_blink_start(Light light, uint8_t brightness, uint16_t on_time, uint16_t period) {
    furi_hal_light_lock();
    furi_hal_light.blink_light = light;
    furi_hal_light.blink_brightness = brightness;
    furi_hal_light.blink_period = MAX(period, 2);
    furi_hal_light.blink_on_time = CLAMP(on_time, furi_hal_light.blink_period - 1, 1);
    furi_hal_light.blink_active = true;
    furi_hal_light.blink_on = true;
    furi_hal_light_ring_update();
    furi_timer_start(furi_hal_light.blink_timer, furi_hal_light.blink_on_time);
    furi_hal_light_unlock();
}

void furi_hal_light_blink_stop(void) {
    furi_hal_light_lock();
    furi_hal_light.blink_active = false;
    furi_hal_light_ring_update();
    furi_hal_light_unlock();
}

void furi_hal_light_blink_set_color(Light light) {
    furi_hal_light_lock();
    furi_hal_light.blink_light = light;
    furi_hal_light_ring_update();
    furi_hal_light_unlock();
}

void furi_hal_light_sequence(const char* sequence) {
    for(; *sequence; sequence++) {
        switch(*sequence) {
        case 'R':
            furi_hal_light_set(LightRed, 0xFF);
            break;
        case 'r':
            furi_hal_light_set(LightRed, 0x00);
            break;
        case 'G':
            furi_hal_light_set(LightGreen, 0xFF);
            break;
        case 'g':
            furi_hal_light_set(LightGreen, 0x00);
            break;
        case 'B':
            furi_hal_light_set(LightBlue, 0xFF);
            break;
        case 'b':
            furi_hal_light_set(LightBlue, 0x00);
            break;
        case 'W':
            furi_hal_light_set(LightBacklight, 0xFF);
            break;
        case 'w':
            furi_hal_light_set(LightBacklight, 0x00);
            break;
        case '.':
            furi_delay_ms(250);
            break;
        case '-':
            furi_delay_ms(500);
            break;
        default:
            break;
        }
    }
}

/* lib/drivers/SK6805.h: LEDs behind the display of a modified Flipper. The settings of the
 * RGB backlight then select the background color. */

static uint8_t sk6805_colors[SK6805_LED_COUNT][3];

void SK6805_init(void) {
}

uint8_t SK6805_get_led_count(void) {
    return SK6805_LED_COUNT;
}

void SK6805_set_led_color(uint8_t led_index, uint8_t r, uint8_t g, uint8_t b) {
    furi_check(led_index < SK6805_LED_COUNT);
    sk6805_colors[led_index][0] = r;
    sk6805_colors[led_index][1] = g;
    sk6805_colors[led_index][2] = b;
}

void SK6805_update(void) {
    /* There is only one background. The mean of the LEDs is what a Flipper user would see
     * from a distance. */
    uint32_t sum[3] = {};
    for(size_t led = 0; led < SK6805_LED_COUNT; led++) {
        for(size_t i = 0; i < 3; i++) {
            sum[i] += sk6805_colors[led][i];
        }
    }
    /* Off means a dark backlight, not a black background */
    if(sum[0] + sum[1] + sum[2] == 0) return;
    furi_hal_display_set_background(
        sum[0] / SK6805_LED_COUNT, sum[1] / SK6805_LED_COUNT, sum[2] / SK6805_LED_COUNT);
}
