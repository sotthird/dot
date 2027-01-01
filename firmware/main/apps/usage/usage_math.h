#pragma once

#include <stdbool.h>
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

/* How long to wait for a server that sent `Retry-After: seconds`: an hour at most, 0 if it did not.
 */
#define USAGE_RETRY_AFTER_MAX_S 3600
static inline uint32_t usage_retry_after_ms(long seconds) {
    if (seconds <= 0)
        return 0;
    return (uint32_t)(seconds < USAGE_RETRY_AFTER_MAX_S ? seconds : USAGE_RETRY_AFTER_MAX_S) * 1000;
}

/* Minutes left until a reset that was `reset_min` away `age_min` minutes ago; -1 stays unknown. */
static inline int usage_minutes_left(int reset_min, int age_min) {
    if (reset_min < 0)
        return -1;
    return reset_min > age_min ? reset_min - age_min : 0;
}

/* A number that goes up each time the 7-day window starts over, from when it next resets in epoch
 * seconds; -1 if that is not known. The host sends the same one (see week_number() in usage.py).
 * The shift keeps the change of number away from the round times windows tend to reset at. */
static inline long usage_week_number(long reset_7d) {
    return reset_7d > 0 ? (reset_7d + 1000) / (7 * 24 * 3600L) : -1;
}

/* Whether a reading holds the real plan utilization. A host that cannot get at it sends -1, or
 * percentages of budgets set by hand, which come without reset times. */
static inline bool usage_is_plan(int pct_5h, int pct_7d, int reset_5h, int reset_7d) {
    return pct_5h >= 0 && pct_7d >= 0 && (reset_5h >= 0 || reset_7d >= 0);
}

#define USAGE_STALE_MIN 4          /* a reading this old has missed several updates */
#define USAGE_PROJECT_AFTER_PCT 10 /* earlier than this, a few requests swing it wildly */

/* Where the window ends up, in percent, at the average pace since it started; -1 if it is too
 * early or too little is known to say. `left_min` is as of when `pct` was read. */
static inline int usage_projected_pct(int pct, int left_min, int window_min) {
    int gone = window_min - left_min;
    if (pct < 0 || left_min <= 0 || window_min <= 0 ||
        gone * 100 < window_min * USAGE_PROJECT_AFTER_PCT)
        return -1;
    return (int)((int64_t)pct * window_min / gone);
}

/* Minutes from the reading until the window is full at that pace; -1 if it cannot be said. */
static inline int usage_minutes_to_full(int pct, int left_min, int window_min) {
    if (pct <= 0 || usage_projected_pct(pct, left_min, window_min) < 0)
        return -1;
    return pct >= 100 ? 0 : (100 - pct) * (window_min - left_min) / pct;
}

/* One column of the odometer showing `milli` thousandths: where its drum stands, in thousandths of
 * a digit. `place` is 1, 10 or 100. A higher drum turns only while the ones below roll over. */
static inline int32_t usage_drum_milli(int32_t milli, int32_t place) {
    int32_t turn = milli % (place * 1000) - (place - 1) * 1000;
    return milli / (place * 1000) * 1000 + (turn > 0 ? turn : 0);
}
