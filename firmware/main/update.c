#include "update.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "sdkconfig.h"

const char* update_running_version(void) {
    return esp_app_get_description()->version;
}

#if CONFIG_DOT_UPDATE

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "update_stall.h"
#include "update_version.h"
#include "wifi.h"

/* An update never replaces the bootloader, so this has to be right in the build flashed over USB */
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error \
    "sdkconfig is from before updates: delete it (and sdkconfig.<board>) to start from the defaults"
#endif

#define TAG "update"
#if DOT_RELEASE_BUILD
#define RELEASE_BUILD true
#else
#define RELEASE_BUILD false
#endif
#if CONFIG_DOT_BOARD_AMOLED_2_16
#define BOARD "amoled_2_16"
#else
#define BOARD "lcd_2_1"
#endif
/* The release workflow (.github/workflows/release.yml) makes these files */
#define RELEASES "https://github.com/" CONFIG_DOT_UPDATE_REPO "/releases"
#define VERSION_URL RELEASES "/latest/download/version.txt"
#define IMAGE_URL RELEASES "/download/%s/dot-" BOARD ".bin"

#define FIRST_CHECK_MS (60 * 1000)
#define TRIAL_CHECK_MS (20 * 1000) /* sooner on trial, but leaving time for a crash to show */
#define TRIAL_RETRY_MS (30 * 1000)
#define TRIAL_LIMIT_MS (10 * 60 * 1000)
#define CHECK_MS (24 * 60 * 60 * 1000)  /* between looks for an update */
#define CHECK_RETRY_MS (60 * 60 * 1000) /* after one that got no answer */
#define HTTP_BUFFER 4096                /* GitHub redirects to very long addresses */
#define TIMEOUT_MS 20000
#define STACK_BYTES 8192
#define RESTART_DELAY_MS 1500 /* to let the screen say so */

static update_snapshot_t now; /* guarded by `lock` */
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool busy; /* a check or a download is running */
static volatile bool on_trial;
static volatile int64_t next_check_ms = FIRST_CHECK_MS;

typedef struct {
    char text[32];
    size_t len;
} body_t;

static void set_state(update_state_t state, int percent) {
    portENTER_CRITICAL(&lock);
    now.state = state;
    now.percent = percent;
    portEXIT_CRITICAL(&lock);
}

static esp_err_t on_http_event(esp_http_client_event_t* e) {
    body_t* body = e->user_data;
    /* Not the body of a redirect */
    if (e->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(e->client) == 200) {
        size_t room = sizeof(body->text) - 1 - body->len;
        size_t n = (size_t)e->data_len < room ? (size_t)e->data_len : room;
        memcpy(body->text + body->len, e->data, n);
        body->len += n;
    }
    return ESP_OK;
}

static bool is_on_trial(void) {
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

/* Whether `version` is what the other slot holds and the device went back from. */
static bool was_rolled_back(const char* version) {
    const esp_partition_t* bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    return bad && esp_ota_get_partition_description(bad, &desc) == ESP_OK &&
           strncmp(desc.version, version, sizeof(desc.version)) == 0;
}

static void check_task(void* arg) {
    body_t body = {0};
    esp_http_client_config_t cfg = {
        .url = VERSION_URL,
        .event_handler = on_http_event,
        .user_data = &body,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = TIMEOUT_MS,
        .buffer_size = HTTP_BUFFER,
        .buffer_size_tx = HTTP_BUFFER,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_err_t err = client ? esp_http_client_perform(client) : ESP_ERR_NO_MEM;
    int status = client ? esp_http_client_get_status_code(client) : 0;
    esp_http_client_cleanup(client);

    bool answered = err == ESP_OK && (status == 200 || status == 404); /* 404: no release yet */
    if (answered && on_trial) {
        ESP_LOGI(TAG, "%s works, keeping it", update_running_version());
        esp_ota_mark_app_valid_cancel_rollback();
        on_trial = false;
    }
    next_check_ms = esp_timer_get_time() / 1000 + (answered   ? CHECK_MS
                                                   : on_trial ? TRIAL_RETRY_MS
                                                              : CHECK_RETRY_MS);
    body.text[strcspn(body.text, "\r\n")] = '\0';
    if (!answered) {
        ESP_LOGW(TAG, "check failed: %s, HTTP %d", esp_err_to_name(err), status);
    } else if (status == 200 && strlen(body.text) < sizeof(now.version) &&
               update_version_newer(body.text, update_running_version())) {
        bool rolled_back = was_rolled_back(body.text);
        ESP_LOGI(TAG, "%s is available, running %s", body.text, update_running_version());
        portENTER_CRITICAL(&lock);
        strlcpy(now.version, body.text, sizeof(now.version));
        now.rolled_back = rolled_back;
        now.state = UPDATE_AVAILABLE;
        portEXIT_CRITICAL(&lock);
    } else {
        ESP_LOGI(TAG, "no update, running %s", update_running_version());
        set_state(UPDATE_NONE, 0);
    }
    busy = false;
    vTaskDelete(NULL);
}

/* The image must be the version asked for, and of this project. Its checksum is verified by
 * esp_https_ota_finish(). */
static bool image_ok(esp_https_ota_handle_t ota, const char* version) {
    esp_app_desc_t desc;
    if (esp_https_ota_get_img_desc(ota, &desc) != ESP_OK)
        return false;
    return strncmp(desc.version, version, sizeof(desc.version)) == 0 &&
           strncmp(desc.project_name, esp_app_get_description()->project_name,
                   sizeof(desc.project_name)) == 0;
}

static esp_err_t download(const char* version) {
    char url[160];
    snprintf(url, sizeof(url), IMAGE_URL, version);
    esp_http_client_config_t http = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = TIMEOUT_MS,
        .buffer_size = HTTP_BUFFER,
        .buffer_size_tx = HTTP_BUFFER,
        .keep_alive_enable = true,
    };
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t ota = NULL;
    esp_err_t err = esp_https_ota_begin(&cfg, &ota);
    if (err != ESP_OK)
        return err;
    if (!image_ok(ota, version)) {
        esp_https_ota_abort(ota);
        return ESP_ERR_INVALID_VERSION;
    }
    int size = esp_https_ota_get_image_size(ota);
    update_stall_t stall = {0};
    while ((err = esp_https_ota_perform(ota)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int got = esp_https_ota_get_image_len_read(ota);
        if (update_stalled(&stall, got, esp_timer_get_time() / 1000)) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        if (size > 0)
            set_state(UPDATE_DOWNLOADING, (int)((int64_t)got * 100 / size));
    }
    if (err == ESP_OK && !esp_https_ota_is_complete_data_received(ota))
        err = ESP_ERR_INVALID_SIZE;
    if (err != ESP_OK) {
        esp_https_ota_abort(ota);
        return err;
    }
    return esp_https_ota_finish(ota);
}

static void install_task(void* arg) {
    update_snapshot_t wanted;
    update_get(&wanted);
    ESP_LOGI(TAG, "installing %s", wanted.version);
    esp_err_t err = download(wanted.version);
    if (err == ESP_OK) {
        set_state(UPDATE_RESTARTING, 100);
        vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
        esp_restart();
    }
    ESP_LOGE(TAG, "install failed: %s", esp_err_to_name(err));
    set_state(UPDATE_FAILED, 0);
    busy = false;
    vTaskDelete(NULL);
}

/* On tasks of their own that end afterwards, as internal RAM is too scarce to keep a stack. */
static bool start(TaskFunction_t run) {
    busy = true;
    if (xTaskCreate(run, "update", STACK_BYTES, NULL, 3, NULL) == pdPASS)
        return true;
    ESP_LOGE(TAG, "no memory for the task");
    busy = false;
    return false;
}

void update_poll(void) {
    static bool started;
    if (!started) {
        started = true;
        on_trial = is_on_trial();
        if (on_trial) {
            ESP_LOGI(TAG, "%s is on trial", update_running_version());
            next_check_ms = TRIAL_CHECK_MS;
        }
    }
    int64_t ms = esp_timer_get_time() / 1000;
    if (busy)
        return;
    if (on_trial && ms >= TRIAL_LIMIT_MS) {
        ESP_LOGE(TAG, "%s cannot reach GitHub, going back", update_running_version());
        on_trial = false;
        esp_ota_mark_app_invalid_rollback_and_reboot(); /* returns only if there is no other */
    }
    if ((RELEASE_BUILD || on_trial) && ms >= next_check_ms && wifi_state() == RADIO_CONNECTED &&
        !start(check_task))
        next_check_ms = ms + (on_trial ? TRIAL_RETRY_MS : CHECK_RETRY_MS);
}

void update_get(update_snapshot_t* out) {
    portENTER_CRITICAL(&lock);
    memcpy(out, &now, sizeof(*out));
    portEXIT_CRITICAL(&lock);
}

void update_install(void) {
    update_snapshot_t seen;
    update_get(&seen);
    if (busy || (seen.state != UPDATE_AVAILABLE && seen.state != UPDATE_FAILED))
        return;
    set_state(UPDATE_DOWNLOADING, 0);
    if (!start(install_task))
        set_state(UPDATE_FAILED, 0);
}

#else

void update_poll(void) {
}

void update_get(update_snapshot_t* out) {
    memset(out, 0, sizeof(*out));
}

void update_install(void) {
}

#endif
