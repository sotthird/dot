#include "usage_bar.h"

#define COL_TRACK 0x2a2a28
#define COL_TEXT 0xfaf9f5
#define COL_GREEN 0x788c5d
#define COL_AMBER 0xd97757
#define COL_RED 0xc0392b
#define BLOCK_GAP 4
#define ARROW_GAP 3
#define ARROW_H 9
#define ARROW_HALF_W 6
#define FAINT_MIX 72 /* of 255: how much colour a projected block has */

#define PER_BLOCK_MILLI (100000 / USAGE_BAR_BLOCKS)

static void block_area(const usage_bar_t* bar, int i, const lv_area_t* coords, lv_area_t* out) {
    int pitch_total = lv_area_get_width(coords) + BLOCK_GAP;
    out->x1 = coords->x1 + i * pitch_total / USAGE_BAR_BLOCKS;
    out->x2 = coords->x1 + (i + 1) * pitch_total / USAGE_BAR_BLOCKS - BLOCK_GAP - 1;
    out->y1 = coords->y1;
    out->y2 = coords->y1 + bar->height - 1;
}

static lv_color_t block_color(const usage_bar_t* bar, int i) {
    int middle_pct = (2 * i + 1) * 100 / (2 * USAGE_BAR_BLOCKS);
    int32_t middle_milli = i * PER_BLOCK_MILLI + PER_BLOCK_MILLI / 2;
    lv_color_t zone = lv_color_hex(middle_pct >= 80   ? COL_RED
                                   : middle_pct >= 50 ? COL_AMBER
                                                      : COL_GREEN);
    bool lit = middle_milli <= bar->value_milli;
    lv_color_t color = lv_color_hex(COL_TRACK);
    if (lit)
        color = zone;
    else if (middle_milli < bar->projected_milli)
        color = lv_color_mix(zone, color, FAINT_MIX);

    if (bar->light_milli != USAGE_BAR_NO_LIGHT && (lit || !bar->light_lit_only)) {
        int32_t off = i * 1000 - bar->light_milli;
        if (off < 0)
            off = -off;
        int32_t reach = bar->light_reach * 1000;
        if (off < reach) {
            int strength = (bar->light_lit_only ? 115 : 200) * (reach - off) / reach;
            color = lv_color_mix(lv_color_white(), color, strength);
        }
    }
    return color;
}

/* Recolour, redrawing only the blocks that changed. */
static void refresh(usage_bar_t* bar) {
    lv_area_t coords;
    lv_obj_get_coords(bar->obj, &coords);
    for (int i = 0; i < USAGE_BAR_BLOCKS; i++) {
        lv_color_t color = block_color(bar, i);
        if (lv_color_eq(color, bar->blocks[i]))
            continue;
        bar->blocks[i] = color;
        lv_area_t area;
        block_area(bar, i, &coords, &area);
        lv_obj_invalidate_area(bar->obj, &area);
    }
}

static void draw_cb(lv_event_t* e) {
    const usage_bar_t* bar = lv_event_get_user_data(e);
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_current_target(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    /* Drawn by hand, so the card's dimming has to be asked for */
    lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);

    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.radius = 3;
    rect.bg_opa = opa;
    for (int i = 0; i < USAGE_BAR_BLOCKS; i++) {
        lv_area_t area;
        block_area(bar, i, &coords, &area);
        rect.bg_color = bar->blocks[i];
        lv_draw_rect(layer, &rect, &area);
    }

    if (bar->elapsed_milli < 0)
        return;
    int x = coords.x1 + (int)((int64_t)lv_area_get_width(&coords) * bar->elapsed_milli / 100000);
    int y = coords.y1 + bar->height + ARROW_GAP;
    lv_draw_triangle_dsc_t arrow;
    lv_draw_triangle_dsc_init(&arrow);
    arrow.color = lv_color_hex(COL_TEXT);
    arrow.opa = opa;
    arrow.p[0] = (lv_point_precise_t){x, y};
    arrow.p[1] = (lv_point_precise_t){x - ARROW_HALF_W, y + ARROW_H};
    arrow.p[2] = (lv_point_precise_t){x + ARROW_HALF_W, y + ARROW_H};
    lv_draw_triangle(layer, &arrow);
}

/* The arrow overhangs the ends of the bar by half its width. */
static void ext_draw_cb(lv_event_t* e) {
    lv_event_set_ext_draw_size(e, ARROW_HALF_W);
}

void usage_bar_create(usage_bar_t* bar, lv_obj_t* parent, int x, int y, int width, int height) {
    bar->height = height;
    bar->value_milli = bar->projected_milli = 0;
    bar->elapsed_milli = -1;
    bar->light_milli = USAGE_BAR_NO_LIGHT;
    bar->light_reach = 1;
    bar->light_lit_only = true;
    for (int i = 0; i < USAGE_BAR_BLOCKS; i++) bar->blocks[i] = lv_color_hex(COL_TRACK);

    bar->obj = lv_obj_create(parent);
    lv_obj_remove_style_all(bar->obj);
    lv_obj_remove_flag(bar->obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(bar->obj, x, y);
    lv_obj_set_size(bar->obj, width, height + ARROW_GAP + ARROW_H + 1);
    lv_obj_add_event_cb(bar->obj, draw_cb, LV_EVENT_DRAW_MAIN, bar);
    lv_obj_add_event_cb(bar->obj, ext_draw_cb, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(bar->obj);
}

void usage_bar_place(usage_bar_t* bar, int x, int y, int width, int height) {
    bar->height = height;
    lv_obj_set_pos(bar->obj, x, y);
    lv_obj_set_size(bar->obj, width, height + ARROW_GAP + ARROW_H + 1);
    lv_obj_invalidate(bar->obj);
}

void usage_bar_set(usage_bar_t* bar, int32_t value_milli, int32_t projected_milli,
                   int32_t elapsed_milli) {
    if (elapsed_milli != bar->elapsed_milli)
        lv_obj_invalidate(bar->obj);
    bar->value_milli = value_milli;
    bar->projected_milli = projected_milli;
    bar->elapsed_milli = elapsed_milli;
    refresh(bar);
}

void usage_bar_set_light(usage_bar_t* bar, int32_t at_milli, int reach, bool lit_only) {
    bar->light_milli = at_milli;
    bar->light_reach = reach;
    bar->light_lit_only = lit_only;
    refresh(bar);
}
