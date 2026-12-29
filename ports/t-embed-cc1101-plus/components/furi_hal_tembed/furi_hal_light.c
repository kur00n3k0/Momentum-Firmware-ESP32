/**
 * @file furi_hal_light.c
 * Backlight and LED ring
 *
 * The ring is not a replacement for the status LED of the Flipper: it is either off or shows
 * the color from the settings. Red, green, blue and blinking of the shared API do nothing.
 */
#include <furi_hal_light.h>
#include <furi_hal_light_tembed.h>
#include <furi_hal_display.h>
#include <furi_hal_resources.h>
#include <board_pins.h>
#include <furi.h>

#include <SK6805.h>
#include <momentum/settings.h>
#include <rgb_backlight.h>

#include <driver/rmt_tx.h>

#define TAG "FuriHalLight"

#define RING_RESOLUTION_HZ (10 * 1000 * 1000)

/* The LEDs take over a color after the line was low for 280 us. Without this pause they
 * ignore the next frame, so every frame starts with it. */
#define RING_PAUSE_TICKS (3000)

#define RING_SYMBOLS        (1 + BOARD_WS2812_LED_COUNT * 24)
/* Room for a whole frame and its end marker. A smaller buffer has to be refilled in time by an
 * interrupt, and a late one garbles the colors. */
#define RING_BUFFER_SYMBOLS (256)
_Static_assert(RING_BUFFER_SYMBOLS > RING_SYMBOLS, "Frame does not fit into the buffer");

typedef struct {
    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
    FuriMutex* mutex;
    rmt_symbol_word_t symbols[RING_SYMBOLS]; /**< read by the driver while sending */
} FuriHalLight;

static FuriHalLight furi_hal_light = {};

void furi_hal_light_ring_set(uint8_t red, uint8_t green, uint8_t blue) {
    furi_check(furi_mutex_acquire(furi_hal_light.mutex, FuriWaitForever) == FuriStatusOk);

    /* The symbols must not change while they are being sent */
    rmt_tx_wait_all_done(furi_hal_light.channel, 100);

    furi_hal_light.symbols[0] = (rmt_symbol_word_t){
        .level0 = 0,
        .duration0 = RING_PAUSE_TICKS / 2,
        .level1 = 0,
        .duration1 = RING_PAUSE_TICKS / 2};

    /* WS2812: green first, most significant bit first. 0: 0.3 us high, 0.9 us low.
     * 1: 0.9 us high, 0.3 us low. */
    const uint32_t grb = (green << 16) | (red << 8) | blue;
    for(size_t i = 0; i < RING_SYMBOLS - 1; i++) {
        const bool bit = grb & (1 << (23 - i % 24));
        furi_hal_light.symbols[i + 1] = (rmt_symbol_word_t){
            .level0 = 1, .duration0 = bit ? 9 : 3, .level1 = 0, .duration1 = bit ? 3 : 9};
    }

    const rmt_transmit_config_t config = {.loop_count = 0};
    const esp_err_t error = rmt_transmit(
        furi_hal_light.channel,
        furi_hal_light.encoder,
        furi_hal_light.symbols,
        sizeof(furi_hal_light.symbols),
        &config);
    if(error != ESP_OK) FURI_LOG_E(TAG, "LED ring: %s", esp_err_to_name(error));

    furi_check(furi_mutex_release(furi_hal_light.mutex) == FuriStatusOk);
}

void furi_hal_light_init(void) {
    furi_hal_light.mutex = furi_mutex_alloc(FuriMutexTypeNormal);

    const rmt_tx_channel_config_t channel = {
        .gpio_num = BOARD_PIN_WS2812,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RING_RESOLUTION_HZ,
        .mem_block_symbols = RING_BUFFER_SYMBOLS,
        .trans_queue_depth = 1,
        .flags.with_dma = true,
    };
    furi_check(rmt_new_tx_channel(&channel, &furi_hal_light.channel) == ESP_OK);
    const rmt_copy_encoder_config_t encoder = {};
    furi_check(rmt_new_copy_encoder(&encoder, &furi_hal_light.encoder) == ESP_OK);
    furi_check(rmt_enable(furi_hal_light.channel) == ESP_OK);

    /* After a restart without power loss the LEDs still show the old color */
    furi_hal_light_ring_set(0, 0, 0);
    furi_hal_display_init();

    FURI_LOG_I(TAG, "Init OK");
}

void furi_hal_light_set(Light light, uint8_t value) {
    if(light & LightBacklight) {
        /* On a Flipper with RGB backlight this changes the LEDs behind the display. Here it
         * is the color of the background, brightness is separate. */
        if(momentum_settings.rgb_backlight && value) rgb_backlight_update(255, false);
        furi_hal_display_set_backlight(value);
    }
}

void furi_hal_light_blink_start(Light light, uint8_t brightness, uint16_t on_time, uint16_t period) {
    UNUSED(light);
    UNUSED(brightness);
    UNUSED(on_time);
    UNUSED(period);
}

void furi_hal_light_blink_stop(void) {
}

void furi_hal_light_blink_set_color(Light light) {
    UNUSED(light);
}

void furi_hal_light_sequence(const char* sequence) {
    for(; *sequence; sequence++) {
        switch(*sequence) {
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
