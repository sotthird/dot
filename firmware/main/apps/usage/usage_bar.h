#pragma once

#include <stdint.h>

#include "lvgl.h"

/* The meter's bar: a row of blocks, green to red along its length, with faint blocks up to where
 * the pace leads, an arrow below showing how far through the window it is, and a light that can
 * run along it. */

#define USAGE_BAR_BLOCKS 20
#define USAGE_BAR_NO_LIGHT (-100000)

typedef struct {
    lv_obj_t* obj;
    int height; /* of the blocks; the arrow sits below */
    int32_t value_milli, projected_milli, elapsed_milli, light_milli;
    int light_reach; /* blocks to each side the light fades over */
    bool light_lit_only;
    lv_color_t blocks[USAGE_BAR_BLOCKS];
} usage_bar_t;

void usage_bar_create(usage_bar_t* bar, lv_obj_t* parent, int x, int y, int width, int height);

void usage_bar_place(usage_bar_t* bar, int x, int y, int width, int height);

/* Percentages in thousandths. `projected` at or below `value` shows no faint blocks; a negative
 * `elapsed` hides the arrow. */
void usage_bar_set(usage_bar_t* bar, int32_t value_milli, int32_t projected_milli,
                   int32_t elapsed_milli);

/* A light centred on block `at_milli` / 1000, or USAGE_BAR_NO_LIGHT. With `lit_only` it shows on
 * filled blocks alone. */
void usage_bar_set_light(usage_bar_t* bar, int32_t at_milli, int reach, bool lit_only);
