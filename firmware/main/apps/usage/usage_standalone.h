#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Called with a "US:S|..." line each time the device has fetched fresh plan utilization. */
typedef void (*usage_publish_fn)(const char* line);
/* True while a host on the cable is sending the real plan utilization. */
typedef bool (*usage_host_active_fn)(void);

/* Standalone mode: over Wi-Fi, the device asks api.anthropic.com for the 5-hour and 7-day plan
 * utilization itself, once a minute, with the token given by `dot-host setup`. No host needed.
 * Does nothing unless DOT_USAGE_STANDALONE is on. */
void usage_standalone_start(usage_publish_fn publish, usage_host_active_fn host_active);

/* Why standalone mode has no fresh reading. */
typedef enum {
    USAGE_OK,         /* nothing wrong that it knows of, or not standalone */
    USAGE_NOT_SET_UP, /* no saved network, or no token */
    USAGE_NO_HOST,    /* the same, but on a cable: a host would do */
    USAGE_NO_WIFI,
    USAGE_TOKEN_REJECTED, /* no more automatic requests until the token changes */
    USAGE_UNREACHABLE,    /* the request failed; retried less and less often */
} usage_problem_t;

usage_problem_t usage_standalone_problem(void);

/* What is known about the stored token, for `dot-host setup`. */
typedef enum {
    USAGE_TOKEN_UNSUPPORTED, /* not standalone: no token is needed */
    USAGE_TOKEN_NONE,
    USAGE_TOKEN_UNTESTED,
    USAGE_TOKEN_TESTING,
    USAGE_TOKEN_OK,
    USAGE_TOKEN_BAD,
    USAGE_TOKEN_UNREACHABLE, /* the test got no usable answer */
} usage_token_t;

usage_token_t usage_standalone_token(void);
/* Another token was stored: forget what was known about the last one. */
void usage_standalone_token_changed(void);
/* Try the stored token now, even while a host is feeding the app. Needs Wi-Fi. */
void usage_standalone_test_token(void);

typedef enum {
    USAGE_REFRESH_STARTED, /* a fetch is on its way */
    USAGE_REFRESH_LIMITED, /* too many taps, or waiting after a failure; *wait_s says when the next
                              one is accepted */
    USAGE_REFRESH_UNAVAILABLE, /* not standalone, or no Wi-Fi yet */
} usage_refresh_t;

/* A tap asks for an immediate refresh. At most three are accepted a minute, and never within five
 * seconds of the last request, so tapping repeatedly cannot hammer the API. Call from the LVGL
 * task. */
usage_refresh_t usage_standalone_refresh(uint32_t* wait_s);
