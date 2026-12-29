#include "usage_digits.h"

#include <stdio.h>
#include <string.h>

#include "usage_math.h"

/* One line of text whose glyphs are centred on `center_y`. */
static void draw_text(lv_layer_t* layer, lv_obj_t* obj, const lv_font_t* font, const char* text,
                      int x, int center_y) {
    lv_font_glyph_dsc_t zero;
    lv_font_get_glyph_dsc(font, &zero, '0', 0);
    int glyph_top = font->line_height - font->base_line - zero.box_h - zero.ofs_y;

    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.font = font;
    dsc.color = lv_obj_get_style_text_color(obj, LV_PART_MAIN);
    dsc.text = text;
    /* Drawn by hand, so the card's dimming has to be asked for */
    dsc.opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
    dsc.text_local = 1; /* the text may be on the stack */

    lv_area_t area;
    area.x1 = x;
    area.y1 = center_y - glyph_top - zero.box_h / 2;
    area.x2 = x + lv_obj_get_width(obj);
    area.y2 = area.y1 + font->line_height;
    lv_draw_label(layer, &dsc, &area);
}

static void draw_cb(lv_event_t* e) {
    lv_obj_t* obj = lv_event_get_current_target(e);
    const usage_digits_t* d = lv_event_get_user_data(e);
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int center_y = (coords.y1 + coords.y2 + 1) / 2;
    int pitch = lv_area_get_height(&coords);
    int x = coords.x1;

    if (d->text[0]) {
        draw_text(layer, obj, d->text_font, d->text, x, center_y);
        return;
    }

    int advance = lv_font_get_glyph_width(d->font, '0', 0);
    for (int32_t place = 100; place; place /= 10) {
        /* No leading zeros: a column appears as its first digit rolls in */
        if (place > 1 && d->milli <= (place - 1) * 1000)
            continue;
        int32_t drum = usage_drum_milli(d->milli, place);
        int digit = drum / 1000;
        int shift = (drum % 1000) * pitch / 1000;
        for (int next = 0; next < 2; next++) {
            if (place > 1 && digit + next == 0)
                continue;
            char glyph[2] = {(char)('0' + (digit + next) % 10), '\0'};
            draw_text(layer, obj, d->font, glyph, x, center_y - shift + next * pitch);
        }
        x += advance;
    }
    draw_text(layer, obj, d->font, "%", x, center_y);
}

void usage_digits_create(usage_digits_t* digits, lv_obj_t* parent, const lv_font_t* font,
                         const lv_font_t* text_font, int x, int center_y, int width,
                         lv_color_t color) {
    lv_font_glyph_dsc_t zero;
    lv_font_get_glyph_dsc(font, &zero, '0', 0);
    int pitch = zero.box_h * 4 / 3; /* one digit, and a gap before the next one rolls in */

    digits->font = font;
    digits->text_font = text_font;
    digits->milli = 0;
    digits->text[0] = '\0';
    digits->obj = lv_obj_create(parent);
    lv_obj_remove_style_all(digits->obj);
    lv_obj_remove_flag(digits->obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(digits->obj, x, center_y - pitch / 2);
    lv_obj_set_size(digits->obj, width, pitch);
    lv_obj_set_style_text_color(digits->obj, color, 0);
    lv_obj_add_event_cb(digits->obj, draw_cb, LV_EVENT_DRAW_MAIN, digits);
}

void usage_digits_place(usage_digits_t* digits, int x, int center_y) {
    lv_obj_update_layout(digits->obj);
    lv_obj_set_pos(digits->obj, x, center_y - lv_obj_get_height(digits->obj) / 2);
}

void usage_digits_set_value(usage_digits_t* digits, int32_t milli) {
    if (milli > 999000)
        milli = 999000;
    if (milli == digits->milli && !digits->text[0])
        return;
    digits->milli = milli;
    digits->text[0] = '\0';
    lv_obj_invalidate(digits->obj);
}

void usage_digits_set_text(usage_digits_t* digits, const char* text) {
    if (strcmp(digits->text, text) == 0)
        return;
    snprintf(digits->text, sizeof(digits->text), "%s", text);
    lv_obj_invalidate(digits->obj);
}
