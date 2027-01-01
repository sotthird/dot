#include "usage.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "esp_timer.h"
#include "nvs.h"
#include "usage_limiter.h"
#include "usage_math.h"
#include "usage_ui.h"

#define FIELD_MAX 12
#define HOST_QUIET_US (120LL * 1000000) /* standalone fetching resumes after this long */
#define NVS_NAMESPACE "dot"
#define STALE_US (USAGE_STALE_MIN * 60LL * 1000000)

static volatile int64_t last_host_us = -HOST_QUIET_US; /* any line from the host */
static volatile bool host_has_plan; /* whether that line held the real plan utilization */

static struct {
    char today[FIELD_MAX];
    char five_hours[FIELD_MAX];
    char week[FIELD_MAX];
    char messages[FIELD_MAX];
    char pct_5h[FIELD_MAX];
    char pct_7d[FIELD_MAX];
    char reset_5h[FIELD_MAX];
    char reset_7d[FIELD_MAX];
    char week_number[FIELD_MAX];
    bool plan; /* the real plan utilization, not just token counts or budgets */
    bool pending;
    int64_t read_us; /* when this reading arrived; 0 before the first */
} latest;

/* Copy the next '|'-separated field of `*p` into `dst`, truncating, and advance `*p` past it.
 * Returns false if there is no field left. */
static bool next_field(const char** p, char* dst) {
    if (!*p)
        return false;
    const char* end = strchr(*p, '|');
    size_t len = end ? (size_t)(end - *p) : strcspn(*p, "\r\n");
    if (len >= FIELD_MAX)
        len = FIELD_MAX - 1;
    memcpy(dst, *p, len);
    dst[len] = '\0';
    *p = end ? end + 1 : NULL;
    return true;
}

/* US:S|<today>|<5h>|<7d>|<messages today>|<5h %>|<7d %>|<5h reset min>|<7d reset min>|<week>
 * -1 (or a missing field) from the percentages on means the host does not know it.
 * Returns whether it holds the real plan utilization. A line without it does not replace a recent
 * one that has it. */
static bool ingest(const char* line) {
    if (strncmp(line, "US:S|", 5) != 0)
        return false;

    char today[FIELD_MAX], five_hours[FIELD_MAX], week[FIELD_MAX], messages[FIELD_MAX];
    char pct_5h[FIELD_MAX] = "-1", pct_7d[FIELD_MAX] = "-1";
    char reset_5h[FIELD_MAX] = "-1", reset_7d[FIELD_MAX] = "-1";
    char week_number[FIELD_MAX] = "-1";
    const char* p = line + 5;
    if (!next_field(&p, today) || !next_field(&p, five_hours) || !next_field(&p, week) ||
        !next_field(&p, messages))
        return false;
    if (next_field(&p, pct_5h) && next_field(&p, pct_7d) && next_field(&p, reset_5h) &&
        next_field(&p, reset_7d))
        next_field(&p, week_number);
    bool plan = usage_is_plan(atoi(pct_5h), atoi(pct_7d), atoi(reset_5h), atoi(reset_7d));
    int64_t now = esp_timer_get_time();

    app_lock();
    if (!plan && latest.plan && now - latest.read_us < STALE_US) {
        app_unlock();
        return false;
    }
    memcpy(latest.today, today, FIELD_MAX);
    memcpy(latest.five_hours, five_hours, FIELD_MAX);
    memcpy(latest.week, week, FIELD_MAX);
    memcpy(latest.messages, messages, FIELD_MAX);
    memcpy(latest.pct_5h, pct_5h, FIELD_MAX);
    memcpy(latest.pct_7d, pct_7d, FIELD_MAX);
    memcpy(latest.reset_5h, reset_5h, FIELD_MAX);
    memcpy(latest.reset_7d, reset_7d, FIELD_MAX);
    memcpy(latest.week_number, week_number, FIELD_MAX);
    latest.plan = plan;
    latest.pending = true;
    latest.read_us = now;
    app_unlock();
    return plan;
}

static void publish_own(const char* line) {
    ingest(line);
}

static void parse(const char* line) {
    host_has_plan = ingest(line);
    last_host_us = esp_timer_get_time();
}

/* A host is on the other end of the cable. Unplugging it counts at once. */
static bool host_present(void) {
    return usb_serial_jtag_is_connected() && esp_timer_get_time() - last_host_us < HOST_QUIET_US;
}

/* The host knows the plan utilization, so the device need not ask for it. */
static bool host_active(void) {
    return host_has_plan && host_present();
}

/* Whose turn it is to live on the screen, and the week that was last seen; kept in flash, so the
 * same critter is back after a restart. */
static struct {
    int32_t week;
    int32_t number;
} turn;

static void load_turn(void) {
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK)
        return;
    nvs_get_i32(nvs, "buddy_week", &turn.week);
    nvs_get_i32(nvs, "buddy_turn", &turn.number);
    nvs_close(nvs);
}

static void save_turn(void) {
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK)
        return;
    nvs_set_i32(nvs, "buddy_week", turn.week);
    nvs_set_i32(nvs, "buddy_turn", turn.number);
    nvs_commit(nvs);
    nvs_close(nvs);
}

/* A new week brings the next critter. The first week ever seen only sets the start. */
static void note_week(int32_t week) {
    if (week <= turn.week)
        return;
    if (turn.week > 0)
        turn.number++;
    turn.week = week;
    save_turn();
    usage_ui_set_critter(turn.number);
}

static void create_ui(lv_obj_t* screen) {
    load_turn();
    usage_ui_set_critter(turn.number);
    usage_ui_create(screen);
    usage_standalone_start(publish_own, host_active);
}

usage_refresh_t usage_refresh(uint32_t* wait_s) {
    if (!host_active()) {
        usage_refresh_t result = usage_standalone_refresh(wait_s);
        if (result != USAGE_REFRESH_UNAVAILABLE || !host_present())
            return result;
    }

    /* Each refresh costs the host a request, so host taps are limited like standalone ones. */
    static limiter_t limiter;
    int64_t wait_ms = 0;
    if (!limiter_try(&limiter, esp_timer_get_time() / 1000, &wait_ms)) {
        *wait_s = (uint32_t)((wait_ms + 999) / 1000);
        return USAGE_REFRESH_LIMITED;
    }
    app_send_cmd("usage_refresh");
    return USAGE_REFRESH_STARTED;
}

/* Redraws on a new reading, and as an old one ages or what is wrong changes. */
static void update(void) {
    app_lock();
    bool pending = latest.pending;
    typeof(latest) copy = latest;
    latest.pending = false;
    app_unlock();

    int64_t age_us = copy.read_us ? esp_timer_get_time() - copy.read_us : 0;
    int age_min = (int)(age_us / 60000000);
    bool stale = age_us >= STALE_US;
    /* A host without the plan utilization is still good for what it sent, if that is on screen */
    bool host_feeds = host_active() || (host_present() && copy.read_us && !copy.plan);
    usage_problem_t problem = host_feeds ? USAGE_OK : usage_standalone_problem();
    if (problem == USAGE_NOT_SET_UP && usb_serial_jtag_is_connected())
        problem = host_present() ? USAGE_OK : USAGE_NO_HOST; /* it may only have missed a reading */
    /* One failed request is not worth mentioning while the last reading is still recent */
    if (problem == USAGE_UNREACHABLE && copy.read_us && !stale)
        problem = USAGE_OK;

    static int shown_age = -1;
    static bool shown_stale;
    static usage_problem_t shown_problem;
    if (!pending && age_min == shown_age && stale == shown_stale && problem == shown_problem)
        return;
    shown_age = age_min;
    shown_stale = stale;
    shown_problem = problem;

    if (pending)
        note_week(atoi(copy.week_number));
    if (copy.read_us)
        usage_ui_update(copy.today, copy.five_hours, copy.week, copy.messages, copy.pct_5h,
                        copy.pct_7d, copy.reset_5h, copy.reset_7d, age_min);
    usage_ui_set_status(problem, stale, age_min, pending);
}

const app_t usage_app = {
    .name = "usage",
    .prefix = "US:",
    .create_ui = create_ui,
    .parse = parse,
    .update = update,
    .suspend = usage_ui_suspend,
    .resume = usage_ui_resume,
    .fullscreen = usage_ui_fullscreen,
};
