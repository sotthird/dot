#include "usage_standalone.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "settings.h"
#include "usage_limiter.h"
#include "usage_math.h"
#include "wifi.h"

#if CONFIG_DOT_USAGE_STANDALONE

#define TAG "usage"
#define API_URL "https://api.anthropic.com/v1/messages"
#define API_BODY                                                 \
    "{\"model\":\"claude-haiku-4-5-20251001\",\"max_tokens\":1," \
    "\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}"
#define POLL_MS 60000
#define RETRY_MS 10000      /* how often to look again while there is nothing to ask with */
#define WIFI_GRACE_MS 20000 /* after boot, before a missing connection is worth mentioning */
#define TOKEN_MAX 200

typedef enum { FETCH_OK, FETCH_REJECTED, FETCH_FAILED } fetch_t;

typedef struct {
    double util_5h, util_7d;
    long reset_5h, reset_7d; /* epoch seconds */
    time_t now;              /* the server's clock, from the Date header; no SNTP needed */
    bool has_5h, has_7d;
    long retry_after; /* seconds */
} limits_t;

static usage_publish_fn publish;
static usage_host_active_fn host_active;
static TaskHandle_t task;
static volatile usage_problem_t problem;
static volatile usage_token_t token_state = USAGE_TOKEN_UNTESTED;
static volatile bool test_wanted;
static volatile unsigned token_number; /* goes up with every token stored */
static limiter_t limiter;
/* No request before these, not even for a tap: after failures, and as the server asked */
static int64_t backoff_until_ms, server_until_ms;
static portMUX_TYPE limiter_lock = portMUX_INITIALIZER_UNLOCKED; /* guards the three above */

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static void set_time(int64_t* until_ms, int64_t value) {
    portENTER_CRITICAL(&limiter_lock);
    *until_ms = value;
    portEXIT_CRITICAL(&limiter_lock);
}

/* Milliseconds until a request is allowed again; 0 if it is now. Call with the lock held. */
static int64_t held_ms(void) {
    int64_t until = backoff_until_ms > server_until_ms ? backoff_until_ms : server_until_ms;
    int64_t wait = until - now_ms();
    return wait > 0 ? wait : 0;
}

/* UTC struct tm to epoch seconds (newlib has no timegm). Days-from-civil, after H. Hinnant. */
static time_t utc_seconds(const struct tm* tm) {
    long y = tm->tm_year + 1900L - (tm->tm_mon < 2);
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (tm->tm_mon + (tm->tm_mon < 2 ? 10 : -2)) + 2) / 5 + tm->tm_mday - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    return days * 86400L + tm->tm_hour * 3600L + tm->tm_min * 60L + tm->tm_sec;
}

static esp_err_t on_http_event(esp_http_client_event_t* e) {
    if (e->event_id != HTTP_EVENT_ON_HEADER)
        return ESP_OK;
    limits_t* l = e->user_data;
    const char* key = e->header_key;
    const char* value = e->header_value;

    if (strcasecmp(key, "anthropic-ratelimit-unified-5h-utilization") == 0) {
        l->util_5h = strtod(value, NULL);
        l->has_5h = true;
    } else if (strcasecmp(key, "anthropic-ratelimit-unified-7d-utilization") == 0) {
        l->util_7d = strtod(value, NULL);
        l->has_7d = true;
    } else if (strcasecmp(key, "anthropic-ratelimit-unified-5h-reset") == 0) {
        l->reset_5h = strtol(value, NULL, 10);
    } else if (strcasecmp(key, "anthropic-ratelimit-unified-7d-reset") == 0) {
        l->reset_7d = strtol(value, NULL, 10);
    } else if (strcasecmp(key, "retry-after") == 0) {
        l->retry_after = strtol(value, NULL, 10);
    } else if (strcasecmp(key, "date") == 0) {
        struct tm tm = {0};
        if (strptime(value, "%a, %d %b %Y %H:%M:%S", &tm))
            l->now = utc_seconds(&tm);
    }
    return ESP_OK;
}

static long minutes_until(long reset, time_t now) {
    if (reset <= 0 || now <= 0)
        return -1;
    long minutes = lround((double)(reset - (long)now) / 60.0);
    return minutes < 0 ? 0 : minutes;
}

/* One 1-token request; the reply's rate-limit headers carry the plan utilization. */
static fetch_t fetch(const char* token) {
    char bearer[TOKEN_MAX + 8];
    snprintf(bearer, sizeof(bearer), "Bearer %s", token);
    limits_t limits = {0};
    esp_http_client_config_t cfg = {
        .url = API_URL,
        .method = HTTP_METHOD_POST,
        .event_handler = on_http_event,
        .user_data = &limits,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .disable_auto_redirect = true, /* the token goes to this host and no other */
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client)
        return FETCH_FAILED;
    esp_http_client_set_header(client, "Authorization", bearer);
    esp_http_client_set_header(client, "anthropic-version", "2023-06-01");
    esp_http_client_set_header(client, "anthropic-beta", "oauth-2025-04-20");
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "User-Agent", "claude-code/2.1.5");
    esp_http_client_set_post_field(client, API_BODY, strlen(API_BODY));

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    uint32_t asked_ms = usage_retry_after_ms(limits.retry_after);
    /* Only an answer that it is fine again ends a wait early, not one that never came */
    if (asked_ms || (err == ESP_OK && status == 200))
        set_time(&server_until_ms, asked_ms ? now_ms() + asked_ms : 0);
    if (asked_ms)
        ESP_LOGW(TAG, "HTTP %d, asked to wait %u s", status, (unsigned)(asked_ms / 1000));

    /* Checked first: the client can report an error of its own along with a 401 */
    if (status == 401 || status == 403) {
        ESP_LOGW(TAG,
                 "HTTP %d: the token is invalid or expired; make a new one with "
                 "`claude setup-token`",
                 status);
        return FETCH_REJECTED;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "request failed: %s", esp_err_to_name(err));
        return FETCH_FAILED;
    }
    if (!limits.has_5h || !limits.has_7d) {
        ESP_LOGW(TAG, "HTTP %d without 5h/7d rate-limit headers", status);
        return FETCH_FAILED;
    }

    char line[64];
    snprintf(line, sizeof(line), "US:S|--|--|--|--|%ld|%ld|%ld|%ld|%ld",
             lround(limits.util_5h * 100), lround(limits.util_7d * 100),
             minutes_until(limits.reset_5h, limits.now), minutes_until(limits.reset_7d, limits.now),
             usage_week_number(limits.reset_7d));
    publish(line);
    return FETCH_OK;
}

static void usage_task(void* arg) {
    static char token[TOKEN_MAX], rejected[TOKEN_MAX];
    uint32_t wait_ms = RETRY_MS;
    unsigned failures = 0;
    for (;;) {
        /* Sleep until the next automatic refresh, or until a tap wakes us early. */
        bool tapped = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms)) > 0;
        wait_ms = RETRY_MS;

        if (wifi_state() != RADIO_CONNECTED) {
            failures = 0;
            set_time(&backoff_until_ms, 0); /* the next network may do better */
            continue;
        }
        /* While a host is feeding the app it has the token counts too: stay quiet, but look again
         * soon, to take over when it stops. */
        bool testing = test_wanted;
        if (host_active() && !testing) {
            failures = 0;
            continue;
        }
        unsigned number = token_number;
        if (!settings_get(SETTING_CLAUDE_TOKEN, token, sizeof(token), NULL)) {
            if (problem != USAGE_NOT_SET_UP)
                ESP_LOGW(TAG, "no Claude token on the device; run `dot-host setup`");
            problem = USAGE_NOT_SET_UP;
            test_wanted = false;
            continue;
        }
        /* Asking again with a rejected token is pointless, unless the user taps to insist. */
        if (!tapped && !testing && strcmp(token, rejected) == 0)
            continue;

        portENTER_CRITICAL(&limiter_lock);
        bool held = held_ms() > 0 && !testing; /* a token being set up may be another account's */
        if (!held)
            limiter_note_request(&limiter, now_ms());
        portEXIT_CRITICAL(&limiter_lock);
        if (held)
            continue;

        test_wanted = false;
        fetch_t result = fetch(token);
        /* A test asked for meanwhile will give the answer, and a newer token has none yet */
        if (!test_wanted && number == token_number)
            token_state = result == FETCH_OK         ? USAGE_TOKEN_OK
                          : result == FETCH_REJECTED ? USAGE_TOKEN_BAD
                                                     : USAGE_TOKEN_UNREACHABLE;
        switch (result) {
            case FETCH_OK:
                problem = USAGE_OK;
                set_time(&backoff_until_ms, 0);
                rejected[0] = '\0';
                failures = 0;
                wait_ms = POLL_MS;
                break;
            case FETCH_REJECTED:
                problem = USAGE_TOKEN_REJECTED;
                strlcpy(rejected, token, sizeof(rejected));
                break;
            case FETCH_FAILED:
                problem = USAGE_UNREACHABLE;
                set_time(&backoff_until_ms, now_ms() + usage_backoff_ms(++failures));
                break;
        }
    }
}

usage_problem_t usage_standalone_problem(void) {
    if (!task)
        return USAGE_OK;
    if (!wifi_has_networks())
        return USAGE_NOT_SET_UP;
    if (wifi_state() != RADIO_CONNECTED)
        return now_ms() < WIFI_GRACE_MS ? USAGE_OK : USAGE_NO_WIFI;
    return problem;
}

usage_token_t usage_standalone_token(void) {
    char token[TOKEN_MAX];
    if (!settings_get(SETTING_CLAUDE_TOKEN, token, sizeof(token), NULL))
        return USAGE_TOKEN_NONE;
    return token_state;
}

void usage_standalone_token_changed(void) {
    token_number++;
    token_state = USAGE_TOKEN_UNTESTED;
}

void usage_standalone_test_token(void) {
    if (!task)
        return;
    token_state = USAGE_TOKEN_TESTING;
    test_wanted = true;
    xTaskNotifyGive(task);
}

usage_refresh_t usage_standalone_refresh(uint32_t* wait_s) {
    if (!task || wifi_state() != RADIO_CONNECTED)
        return USAGE_REFRESH_UNAVAILABLE;

    portENTER_CRITICAL(&limiter_lock);
    int64_t wait = held_ms();
    bool allowed = wait == 0 && limiter_try(&limiter, now_ms(), &wait);
    portEXIT_CRITICAL(&limiter_lock);
    if (!allowed) {
        *wait_s = (uint32_t)((wait + 999) / 1000);
        return USAGE_REFRESH_LIMITED;
    }
    xTaskNotifyGive(task);
    return USAGE_REFRESH_STARTED;
}

void usage_standalone_start(usage_publish_fn publish_fn, usage_host_active_fn host_active_fn) {
    publish = publish_fn;
    host_active = host_active_fn;
    xTaskCreate(usage_task, "usage", 8192, NULL, 3, &task);
}

#else

usage_problem_t usage_standalone_problem(void) {
    return USAGE_OK;
}

usage_token_t usage_standalone_token(void) {
    return USAGE_TOKEN_UNSUPPORTED;
}

void usage_standalone_token_changed(void) {
}

void usage_standalone_test_token(void) {
}

void usage_standalone_start(usage_publish_fn publish_fn, usage_host_active_fn host_active_fn) {
    (void)publish_fn;
    (void)host_active_fn;
}

usage_refresh_t usage_standalone_refresh(uint32_t* wait_s) {
    (void)wait_s;
    return USAGE_REFRESH_UNAVAILABLE;
}

#endif
