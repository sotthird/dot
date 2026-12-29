#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/* The critter that lives on the usage screen. It is alone on the home view, and on the meter it
 * walks along the 5-hour bar or peeks over the 7-day card. Everything it does is slow, and the more
 * of the 5 hours is used the sleepier it gets. There are several, who take turns. */

typedef enum {
    BUDDY_TUFT, /* a yellow block that flies with its sprout */
    BUDDY_BLIP, /* a teal drop with a signal light, that spins */
    BUDDY_NOOK, /* a violet arch on two feet, that dances */
    BUDDY_WINK, /* a pink one with ears and one big eye, that sways */
    BUDDY_BOP,  /* a blue one with floating mitts, that waves them */
    BUDDY_COUNT,
} usage_critter_t;

typedef enum {
    BUDDY_AWAKE,
    BUDDY_SETTLED,
    BUDDY_DROWSY,
    BUDDY_ASLEEP,
} usage_mood_t;

#define BUDDY_HALF_CELLS 6.5f

/* Where it may go, in screen pixels. Its place is the middle of its feet. */
typedef struct {
    int cell;         /* its size: at most BUDDY_HALF_CELLS to each side, and nine tall */
    int floor_y;      /* what it stands on */
    int min_x, max_x; /* how far it walks */
    int edge_x;       /* the visible right edge of the screen, where it comes and goes */
    int peek_y;       /* the top of the card it can hide behind; 0 for none */
    int peek_min_x, peek_max_x;
} usage_spot_t;

/* The layer it is drawn on, covering `screen`. Call once with `behind` just before the card it
 * hides behind is made, and once without after everything else. */
void usage_buddy_create_layer(lv_obj_t* screen, bool behind);

/* Put it somewhere else. With `enter` it makes an entrance; without, it carries on as it was. */
void usage_buddy_place(const usage_spot_t* spot, bool enter);

void usage_buddy_set_mood(usage_mood_t mood);

/* Whose turn it is. The one on screen walks off and this one walks in. */
void usage_buddy_set_critter(usage_critter_t critter);

/* A little hop, if it is awake enough. */
void usage_buddy_poke(void);

/* Move it on; redraws only what changed. */
void usage_buddy_frame(uint32_t now_ms);
