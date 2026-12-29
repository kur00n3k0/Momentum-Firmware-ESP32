#include <furi_hal_display.h>
#include <furi_hal_resources.h>
#include <board_pins.h>
#include <furi.h>

#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>

#include "furi_hal_spi_i.h"

#define TAG "FuriHalDisplay"

#define DISPLAY_CLOCK_HZ (40 * 1000 * 1000)

#define DISPLAY_ROWS     (FURI_HAL_DISPLAY_HEIGHT / 8)
/* The canvas is shown at 2.5 times its size, which is just as wide as the panel. Two of its
 * pixels become five: two of the first, one in between, two of the second. The one in between
 * is set when any neighbor is. Thin lines are 3 pixels wide on all positions that way, simple
 * repetition would make them 2 or 3 wide, and mixed colors look blurred. */
#define DISPLAY_SCALE(x) ((x) * 5 / 2)
#define DISPLAY_BAND_H   DISPLAY_SCALE(8) /**< one row of tiles */
#define DISPLAY_BAND_LEN (BOARD_LCD_WIDTH * DISPLAY_BAND_H)
/* Lines left over above and below, they are lit like the margin of a real monochrome LCD */
#define DISPLAY_MARGIN   ((BOARD_LCD_HEIGHT - DISPLAY_SCALE(FURI_HAL_DISPLAY_HEIGHT)) / 2)

_Static_assert(DISPLAY_SCALE(FURI_HAL_DISPLAY_WIDTH) == BOARD_LCD_WIDTH, "Wrong scale");
_Static_assert(DISPLAY_MARGIN >= 0 && DISPLAY_MARGIN <= DISPLAY_BAND_H, "Wrong scale");

/* The AW9364 behind the backlight pin has 16 steps. Every rising edge goes one step down
 * and wraps around, 2.5 ms of low level switch it off and back to the top. */
#define BACKLIGHT_STEPS (16)

typedef struct {
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t panel;
    FuriMutex* mutex;
    FuriSemaphore* done;
    uint16_t* band;
    uint8_t shown[FURI_HAL_DISPLAY_WIDTH * DISPLAY_ROWS];
    bool shown_valid;
    uint16_t colors[2]; /**< of unset and of set pixels */
    uint8_t backlight_level; /**< 0 is off, BACKLIGHT_STEPS the brightest */
} FuriHalDisplay;

static FuriHalDisplay display = {};

static uint16_t display_color(uint8_t red, uint8_t green, uint8_t blue) {
    const uint16_t color = ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3);
    return __builtin_bswap16(color); /* the panel wants the high byte first */
}

static bool display_done_isr(
    esp_lcd_panel_io_handle_t io,
    esp_lcd_panel_io_event_data_t* event,
    void* context) {
    UNUSED(io);
    UNUSED(event);
    UNUSED(context);
    furi_semaphore_release(display.done);
    return false; /* Furi has requested the context switch already */
}

static void display_transfer(int y0, int y1) {
    furi_check(
        esp_lcd_panel_draw_bitmap(display.panel, 0, y0, BOARD_LCD_WIDTH, y1, display.band) ==
        ESP_OK);
    furi_check(furi_semaphore_acquire(display.done, 1000) == FuriStatusOk);
}

static void display_fill(uint16_t color) {
    for(size_t i = 0; i < DISPLAY_BAND_LEN; i++) {
        display.band[i] = color;
    }
    for(int y = 0; y < BOARD_LCD_HEIGHT; y += DISPLAY_BAND_H) {
        display_transfer(y, MIN(y + DISPLAY_BAND_H, BOARD_LCD_HEIGHT));
    }
}

void furi_hal_display_init(void) {
    if(display.panel) return;

    display.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    display.done = furi_semaphore_alloc(1, 0);
    display.band = heap_caps_malloc(DISPLAY_BAND_LEN * sizeof(uint16_t), MALLOC_CAP_DMA);
    furi_check(display.band);
    /* The orange of the Flipper */
    display.colors[0] = display_color(0xFF, 0x82, 0x00);
    display.colors[1] = display_color(0x00, 0x00, 0x00);

    gpio_set_level(BOARD_PIN_LCD_BL, 0);
    gpio_set_direction(BOARD_PIN_LCD_BL, GPIO_MODE_OUTPUT);

    const esp_lcd_panel_io_spi_config_t io = {
        .cs_gpio_num = BOARD_PIN_LCD_CS,
        .dc_gpio_num = BOARD_PIN_LCD_DC,
        .pclk_hz = DISPLAY_CLOCK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .trans_queue_depth = 2,
        .on_color_trans_done = display_done_isr,
    };
    furi_check(
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)FURI_HAL_SPI_HOST, &io, &display.io) ==
        ESP_OK);

    const esp_lcd_panel_dev_config_t panel = {
        .reset_gpio_num = -1, /* see board_pins.h, a software reset it is */
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    furi_check(esp_lcd_new_panel_st7789(display.io, &panel, &display.panel) == ESP_OK);
    furi_check(esp_lcd_panel_reset(display.panel) == ESP_OK);
    furi_check(esp_lcd_panel_init(display.panel) == ESP_OK);
    furi_check(esp_lcd_panel_invert_color(display.panel, true) == ESP_OK);
    furi_check(esp_lcd_panel_swap_xy(display.panel, true) == ESP_OK);
    furi_check(esp_lcd_panel_mirror(display.panel, false, true) == ESP_OK);
    furi_check(esp_lcd_panel_set_gap(display.panel, 0, BOARD_LCD_GAP) == ESP_OK);

    /* The panel remembers its last picture, clear it before anyone can see it */
    display_fill(display_color(0, 0, 0));
    furi_check(esp_lcd_panel_disp_on_off(display.panel, true) == ESP_OK);

    FURI_LOG_I(TAG, "Init OK");
}

/* Two lines of the canvas become five lines of the band */
static void display_scale_lines(uint16_t* line, const uint8_t* tiles, size_t bit) {
    const uint16_t* colors = display.colors;
    uint16_t* middle = line + 2 * BOARD_LCD_WIDTH;
    uint16_t* bottom = line + 3 * BOARD_LCD_WIDTH;

    for(size_t x = 0; x < FURI_HAL_DISPLAY_WIDTH; x += 2) {
        const uint8_t left = tiles[x] >> bit;
        const uint8_t right = tiles[x + 1] >> bit;
        const uint8_t a = left & 1, b = right & 1;
        const uint8_t c = (left >> 1) & 1, d = (right >> 1) & 1;

        const size_t out = DISPLAY_SCALE(x);
        line[out] = line[out + 1] = colors[a];
        line[out + 2] = colors[a | b];
        line[out + 3] = line[out + 4] = colors[b];
        middle[out] = middle[out + 1] = colors[a | c];
        middle[out + 2] = colors[a | b | c | d];
        middle[out + 3] = middle[out + 4] = colors[b | d];
        bottom[out] = bottom[out + 1] = colors[c];
        bottom[out + 2] = colors[c | d];
        bottom[out + 3] = bottom[out + 4] = colors[d];
    }
    memcpy(line + BOARD_LCD_WIDTH, line, BOARD_LCD_WIDTH * sizeof(uint16_t));
    memcpy(bottom + BOARD_LCD_WIDTH, bottom, BOARD_LCD_WIDTH * sizeof(uint16_t));
}

/* Mutex is held */
static void display_draw(const uint8_t* buffer) {
    if(!display.shown_valid) {
        for(size_t i = 0; i < DISPLAY_MARGIN * BOARD_LCD_WIDTH; i++) {
            display.band[i] = display.colors[0];
        }
        display_transfer(0, DISPLAY_MARGIN);
        display_transfer(BOARD_LCD_HEIGHT - DISPLAY_MARGIN, BOARD_LCD_HEIGHT);
    }

    for(size_t row = 0; row < DISPLAY_ROWS; row++) {
        const uint8_t* tiles = &buffer[row * FURI_HAL_DISPLAY_WIDTH];
        uint8_t* shown = &display.shown[row * FURI_HAL_DISPLAY_WIDTH];
        if(display.shown_valid && memcmp(tiles, shown, FURI_HAL_DISPLAY_WIDTH) == 0) continue;
        memmove(shown, tiles, FURI_HAL_DISPLAY_WIDTH);

        for(size_t bit = 0; bit < 8; bit += 2) {
            display_scale_lines(&display.band[DISPLAY_SCALE(bit) * BOARD_LCD_WIDTH], shown, bit);
        }

        const int y = DISPLAY_MARGIN + row * DISPLAY_BAND_H;
        display_transfer(y, y + DISPLAY_BAND_H);
    }
    display.shown_valid = true;
}

void furi_hal_display_commit(const uint8_t* buffer) {
    furi_check(buffer);
    furi_check(display.panel);
    furi_check(furi_mutex_acquire(display.mutex, FuriWaitForever) == FuriStatusOk);
    display_draw(buffer);
    furi_check(furi_mutex_release(display.mutex) == FuriStatusOk);
}

void furi_hal_display_set_background(uint8_t red, uint8_t green, uint8_t blue) {
    furi_check(display.panel);
    const uint16_t color = display_color(red, green, blue);
    furi_check(furi_mutex_acquire(display.mutex, FuriWaitForever) == FuriStatusOk);
    if(color != display.colors[0]) {
        display.colors[0] = color;
        if(display.shown_valid) {
            display.shown_valid = false;
            display_draw(display.shown);
        }
    }
    furi_check(furi_mutex_release(display.mutex) == FuriStatusOk);
}

void furi_hal_display_set_backlight(uint8_t brightness) {
    furi_check(display.panel);
    const uint8_t level = (brightness * BACKLIGHT_STEPS + 254) / 255;

    furi_check(furi_mutex_acquire(display.mutex, FuriWaitForever) == FuriStatusOk);
    if(level == 0) {
        gpio_set_level(BOARD_PIN_LCD_BL, 0);
        if(display.backlight_level) furi_delay_ms(3);
    } else if(level != display.backlight_level) {
        if(display.backlight_level == 0) {
            gpio_set_level(BOARD_PIN_LCD_BL, 1);
            furi_delay_us(30);
            display.backlight_level = BACKLIGHT_STEPS;
        }
        const uint8_t pulses =
            (display.backlight_level + BACKLIGHT_STEPS - level) % BACKLIGHT_STEPS;
        /* An interruption of 2.5 ms would count as off */
        FURI_CRITICAL_ENTER();
        for(size_t i = 0; i < pulses; i++) {
            gpio_set_level(BOARD_PIN_LCD_BL, 0);
            furi_delay_us(1);
            gpio_set_level(BOARD_PIN_LCD_BL, 1);
            furi_delay_us(1);
        }
        FURI_CRITICAL_EXIT();
    }
    display.backlight_level = level;
    furi_check(furi_mutex_release(display.mutex) == FuriStatusOk);
}

void furi_hal_display_sleep(void) {
    furi_hal_display_set_backlight(0);
    furi_check(furi_mutex_acquire(display.mutex, FuriWaitForever) == FuriStatusOk);
    esp_lcd_panel_disp_on_off(display.panel, false);
    esp_lcd_panel_disp_sleep(display.panel, true);
    furi_check(furi_mutex_release(display.mutex) == FuriStatusOk);
}

void furi_hal_display_get_buffer(uint8_t* buffer) {
    furi_check(buffer);
    furi_check(furi_mutex_acquire(display.mutex, FuriWaitForever) == FuriStatusOk);
    memcpy(buffer, display.shown, sizeof(display.shown));
    furi_check(furi_mutex_release(display.mutex) == FuriStatusOk);
}
