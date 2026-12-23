#pragma once

#include <stdint.h>

/* Pure arithmetic behind the meter, kept apart so it can be checked off the device. */

#define USAGE_BACKOFF_FIRST_MS 10000
#define USAGE_BACKOFF_MAX_MS 300000

/* How long to wait after `failures` failed requests in a row: 10 s, doubling, up to 5 minutes. */
static inline uint32_t usage_backoff_ms(unsigned failures) {
    uint32_t wait = USAGE_BACKOFF_FIRST_MS;
    while (failures-- > 1 && wait < USAGE_BACKOFF_MAX_MS) wait *= 2;
    return wait < USAGE_BACKOFF_MAX_MS ? wait : USAGE_BACKOFF_MAX_MS;
}

/* Minutes left until a reset that was `reset_min` away `age_min` minutes ago; -1 stays unknown. */
static inline int usage_minutes_left(int reset_min, int age_min) {
    if (reset_min < 0)
        return -1;
    return reset_min > age_min ? reset_min - age_min : 0;
}

/* How much of a window has passed, in percent, given the minutes left in it; -1 if unknown. */
static inline int usage_elapsed_pct(int left_min, int window_min) {
    if (left_min < 0 || window_min <= 0)
        return -1;
    if (left_min > window_min)
        return 0;
    return (window_min - left_min) * 100 / window_min;
}
