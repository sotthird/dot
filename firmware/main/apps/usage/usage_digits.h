#pragma once

#include <stdint.h>

#include "lvgl.h"

/* A percentage that rolls like a mileage counter. It can also show a short text instead, for a
 * token count. Only the glyphs in the font can be drawn: 0-9 % . - k M */
typedef struct {
    lv_obj_t* obj;
    const lv_font_t* font;      /* for the percentage */
    const lv_font_t* text_font; /* smaller, so a token count fits */
    int32_t milli;              /* the value shown, in thousandths of a percent */
    char text[12];              /* shown instead of the value when not empty */
} usage_digits_t;

/* Create at `x`, with the digits centred on `center_y`, in `parent`. */
void usage_digits_create(usage_digits_t* digits, lv_obj_t* parent, const lv_font_t* font,
                         const lv_font_t* text_font, int x, int center_y, int width,
                         lv_color_t color);
void usage_digits_place(usage_digits_t* digits, int x, int center_y);
void usage_digits_set_value(usage_digits_t* digits, int32_t milli);
void usage_digits_set_text(usage_digits_t* digits, const char* text);
