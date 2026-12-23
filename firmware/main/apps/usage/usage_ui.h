#pragma once

#include <stdbool.h>

#include "lvgl.h"
#include "usage_standalone.h"

/* Claude Code token usage: a line for today, then a card each for the last 5 hours and 7 days,
 * with the percentage used as an odometer, a bar of blocks marked with how far through the window
 * it is, when it resets and where the current pace leads. A percentage of "-1" is unknown, and the
 * token count is shown alone. */
void usage_ui_create(lv_obj_t* screen);

/* Stop and restart the animations as the app leaves the screen and comes back. */
void usage_ui_suspend(void);
void usage_ui_resume(void);

/* While the screen is left alone the cards fill it, unless the top line has something to say. */
void usage_ui_fullscreen(bool on);

/* Show a reading that is `age_min` minutes old; the reset countdowns allow for the age. */
void usage_ui_update(const char* today, const char* five_hours, const char* week,
                     const char* messages, const char* pct_5h, const char* pct_7d,
                     const char* reset_5h, const char* reset_7d, int age_min);

/* The top line and the cards' dimming: what is wrong, if anything, and whether the reading is
 * old. A new reading also clears the message a tap left. */
void usage_ui_set_status(usage_problem_t problem, bool stale, int age_min, bool new_reading);
