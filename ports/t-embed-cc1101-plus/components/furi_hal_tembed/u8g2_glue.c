/**
 * @file u8g2_glue.c
 * Replaces lib/u8g2/u8g2_glue.c: canvases end up in furi_hal_display instead of an ST756x
 *
 * The names are kept, canvas.c calls them.
 */
#include <u8g2_glue.h>
#include <furi_hal_display.h>
#include <furi.h>

static const u8x8_display_info_t u8x8_tembed_display_info = {
    .tile_width = FURI_HAL_DISPLAY_WIDTH / 8,
    .tile_height = FURI_HAL_DISPLAY_HEIGHT / 8,
    .pixel_width = FURI_HAL_DISPLAY_WIDTH,
    .pixel_height = FURI_HAL_DISPLAY_HEIGHT,
};

uint8_t u8g2_gpio_and_delay_stm32(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    UNUSED(u8x8);
    UNUSED(msg);
    UNUSED(arg_int);
    UNUSED(arg_ptr);
    return 1;
}

uint8_t u8x8_hw_spi_stm32(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    UNUSED(u8x8);
    UNUSED(msg);
    UNUSED(arg_int);
    UNUSED(arg_ptr);
    return 1;
}

/* The display has no contrast setting */
void u8x8_d_st756x_set_contrast(u8x8_t* u8x8, int8_t contrast_offset) {
    UNUSED(u8x8);
    UNUSED(contrast_offset);
}

static uint8_t u8x8_d_tembed(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    UNUSED(arg_int);

    switch(msg) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
        u8x8_d_helper_display_setup_memory(u8x8, &u8x8_tembed_display_info);
        break;
    case U8X8_MSG_DISPLAY_INIT:
        furi_hal_display_init();
        break;
    case U8X8_MSG_DISPLAY_DRAW_TILE: {
        /* u8g2 sends the buffer row by row, but it is one block of memory and complete by
         * the time of the first row. Taking it at once avoids eight comparisons. */
        const u8x8_tile_t* tile = arg_ptr;
        if(tile->y_pos == 0) furi_hal_display_commit(tile->tile_ptr);
        break;
    }
    default:
        break;
    }
    return 1;
}

void u8g2_Setup_st756x_flipper(
    u8g2_t* u8g2,
    const u8g2_cb_t* rotation,
    u8x8_msg_cb byte_cb,
    u8x8_msg_cb gpio_and_delay_cb) {
    uint8_t tile_buf_height;
    u8g2_SetupDisplay(u8g2, u8x8_d_tembed, u8x8_cad_001, byte_cb, gpio_and_delay_cb);
    uint8_t* buf = u8g2_m_16_8_f(&tile_buf_height);
    u8g2_SetupBuffer(u8g2, buf, tile_buf_height, u8g2_ll_hvline_vertical_top_lsb, rotation);
}
