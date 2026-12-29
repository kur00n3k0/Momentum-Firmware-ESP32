/**
 * @file button_select_i.h
 * GUI: choose between the buttons at the bottom of a screen with an encoder
 *
 * Turning moves the selection, pushing presses the selected button. Left and Right keep
 * working. Only for ports without a direction pad, see FURI_PORT_TEMBED.
 */
#pragma once

#include <gui/elements.h>
#include <input/input.h>

typedef enum {
    ButtonSelectLeft,
    ButtonSelectCenter,
    ButtonSelectRight,
    ButtonSelectCount,
} ButtonSelect;

/** Replace a selection that does not exist
 *
 * The center button is what Ok presses anyway. Of the others the left one is less likely to
 * change anything.
 *
 * @param      present   which buttons exist, ButtonSelectCount entries
 * @param      selected  current selection, ButtonSelectCount for none
 *
 * @return     ButtonSelectCount if there are no buttons
 */
static inline ButtonSelect button_select_get(const bool* present, ButtonSelect selected) {
    if(selected < ButtonSelectCount && present[selected]) return selected;
    if(present[ButtonSelectCenter]) return ButtonSelectCenter;
    if(present[ButtonSelectLeft]) return ButtonSelectLeft;
    if(present[ButtonSelectRight]) return ButtonSelectRight;
    return ButtonSelectCount;
}

/** Process a key
 *
 * @param      present   which buttons exist, ButtonSelectCount entries
 * @param      selected  selection, gets updated
 * @param      event     Ok gets replaced by the key of the selected button
 *
 * @return     true if the event has moved the selection and is done with
 */
static inline bool
    button_select_input(const bool* present, ButtonSelect* selected, InputEvent* event) {
    static const InputKey keys[] = {InputKeyLeft, InputKeyOk, InputKeyRight};

    *selected = button_select_get(present, *selected);
    if(*selected == ButtonSelectCount) return false;

    if(event->key == InputKeyOk) {
        event->key = keys[*selected];
    } else if(event->key == InputKeyUp || event->key == InputKeyDown) {
        if(event->type != InputTypeShort && event->type != InputTypeRepeat) return false;
        const int step = event->key == InputKeyUp ? -1 : 1;
        for(int i = (int)*selected + step; i >= 0 && i < ButtonSelectCount; i += step) {
            if(!present[i]) continue;
            *selected = (ButtonSelect)i;
            break;
        }
        return true;
    }
    return false;
}

/** Turn a button that has just been drawn into one that is not selected: outline only
 *
 * @param      canvas  canvas, with the font of the button
 * @param      button  position of the button
 * @param      text    its text
 */
static inline void
    button_select_draw_unselected(Canvas* canvas, ButtonSelect button, const char* text) {
    /* The inner boxes of elements_button_left, _center and _right */
    const int32_t height = 12;
    const int32_t width =
        canvas_string_width(canvas, text) + (button == ButtonSelectCenter ? 12 : 13);
    const int32_t y = canvas_height(canvas) - height;
    int32_t x = 0;
    if(button == ButtonSelectCenter) {
        x = ((int32_t)canvas_width(canvas) - width) / 2;
    } else if(button == ButtonSelectRight) {
        x = (int32_t)canvas_width(canvas) - width;
    }

    canvas_set_color(canvas, ColorXOR);
    canvas_draw_box(canvas, x, y + 1, width, height - 1);
    canvas_set_color(canvas, ColorBlack);
}
