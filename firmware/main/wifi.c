#include "wifi.h"

#include "sdkconfig.h"

#if CONFIG_DOT_WIFI

#include <stdlib.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "settings.h"

#define NVS_NAMESPACE "dot"
#define NVS_KEY "wifi_nets"
#define SCAN_MAX 40 /* access points; many share a name */
#define SURVEY_TIMEOUT_MS 20000
#define SCAN_TIMEOUT_MS 10000
#define JOIN_TIMEOUT_MS 20000 /* association and DHCP together */
#define LEAVE_TIMEOUT_MS 2000
#define RETRY_MIN_MS 5000
#define RETRY_MAX_MS 60000

static const char* TAG = "wifi";

typedef enum {
    MSG_SCANNED,
    MSG_DISCONNECTED,
    MSG_GOT_IP,
    MSG_JOIN,
    MSG_CHANGED,
    MSG_SURVEY
} msg_type_t;

typedef struct {
    msg_type_t type;
    int reason;                   /* MSG_DISCONNECTED */
    char ssid[WIFI_SSID_MAX + 1]; /* MSG_JOIN */
} msg_t;

/* What the task is waiting for. */
typedef enum {
    PHASE_IDLE, /* nothing to join, or waiting to look again */
    PHASE_SCANNING,
    PHASE_JOINING,
    PHASE_LEAVING, /* the old connection has to end before the next can start */
    PHASE_CONNECTED,
} phase_t;

/* Guarded by `mutex`: written by the task and by the public functions. */
static SemaphoreHandle_t mutex;
static wifi_nets_t nets;
static wifi_snapshot_t shared; /* its list of names is filled in by wifi_get() */

static wifi_nearby_t nearby[WIFI_NEARBY_MAX];
static int nearby_count;
static int64_t survey_ends_ms; /* while someone waits for a look around; 0 when it is done */

static QueueHandle_t queue;

/* Used by the task alone. */
static phase_t phase;
static int64_t deadline_ms; /* when to give up on the phase; 0 for never */
static uint32_t retry_ms = RETRY_MIN_MS;
static char target[WIFI_SSID_MAX + 1]; /* the network being joined or used */
static bool by_name;                   /* the user asked for `target` */
static bool second_try;
static bool survey_wanted; /* a look around to start as soon as the radio is free */
static char after_leaving[WIFI_SSID_MAX + 1]; /* "" to look for any network */

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static void lock(void) {
    xSemaphoreTake(mutex, portMAX_DELAY);
}

static void unlock(void) {
    xSemaphoreGive(mutex);
}

/* ---- Storage ---- */

/* Call with the lock held. */
static bool save(void) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, NVS_KEY, &nets, sizeof(nets));
        if (err == ESP_OK)
            err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK)
        ESP_LOGE(TAG, "saving networks: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

static bool load(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
        return false;
    size_t size = sizeof(nets);
    esp_err_t err = nvs_get_blob(h, NVS_KEY, &nets, &size);
    nvs_close(h);
    if (err == ESP_OK && size == sizeof(nets) && nets.count >= 0 && nets.count <= WIFI_NETS_MAX)
        return true;
    memset(&nets, 0, sizeof(nets));
    return false;
}

/* Earlier firmware kept a single network under two settings of its own. */
static void adopt_old_network(void) {
    char ssid[WIFI_SSID_MAX + 1], pass[WIFI_PASS_MAX + 1];
    if (!settings_get(SETTING_OLD_WIFI_SSID, ssid, sizeof(ssid), NULL))
        return;
    settings_get(SETTING_OLD_WIFI_PASS, pass, sizeof(pass), NULL);
    if (wifi_nets_add(&nets, ssid, pass) && save()) {
        settings_set(SETTING_OLD_WIFI_SSID, "");
        settings_set(SETTING_OLD_WIFI_PASS, "");
    }
}

/* ---- The driver ---- */

static void on_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
    msg_t msg = {0};
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        msg.type = MSG_GOT_IP;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        msg.type = MSG_SCANNED;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        msg.type = MSG_DISCONNECTED;
        msg.reason = ((wifi_event_sta_disconnected_t*)data)->reason;
    } else {
        return;
    }
    xQueueSend(queue, &msg, pdMS_TO_TICKS(100));
}

/* Started with the first network, as the driver takes internal RAM that is scarce. */
static bool driver_start(void) {
    static bool started;
    if (started)
        return true;

    static bool netif_ready;
    if (!netif_ready) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_init());
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
            return false;
        }
        esp_netif_create_default_wifi_sta();
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
        netif_ready = true;
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "init failed: %s", esp_err_to_name(err));
        return false;
    }
    /* The driver would keep a copy of the password in flash, where forgetting a network would not
     * reach it. Earlier firmware let it, so clear that too. */
    wifi_config_t kept;
    if (esp_wifi_get_config(WIFI_IF_STA, &kept) == ESP_OK && kept.sta.ssid[0])
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_restore());
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_mode(WIFI_MODE_STA));
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start failed: %s", esp_err_to_name(err));
        esp_wifi_deinit();
        return false;
    }
    started = true;
    ESP_LOGI(TAG, "free internal RAM after Wi-Fi: %u (largest block %u)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return true;
}

/* ---- The task: one phase at a time ---- */

static void enter(phase_t next, uint32_t timeout_ms) {
    phase = next;
    deadline_ms = timeout_ms ? now_ms() + timeout_ms : 0;
}

static void show(radio_state_t state, const char* ssid) {
    lock();
    shared.state = state;
    memset(shared.current, 0, sizeof(shared.current));
    strlcpy(shared.current, ssid, sizeof(shared.current));
    unlock();
}

static void wait_and_retry(void) {
    if (!wifi_has_networks()) { /* nothing to retry: this was only a look around */
        show(RADIO_OFF, "");
        enter(PHASE_IDLE, 0);
        return;
    }
    show(RADIO_WORKING, "");
    enter(PHASE_IDLE, retry_ms);
    retry_ms = retry_ms * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : retry_ms * 2;
}

/* Look for the saved networks. `skip` (may be "") has just failed and is left out. */
static void look_around(const char* skip) {
    target[0] = '\0';
    by_name = false;
    lock();
    bool any = nets.count > 0;
    wifi_nets_new_round(&nets);
    int i = wifi_nets_find(&nets, skip);
    if (i >= 0)
        nets.nets[i].tried = true;
    unlock();
    if (!any && !survey_wanted) {
        show(RADIO_OFF, "");
        enter(PHASE_IDLE, 0);
        return;
    }
    if (!driver_start()) {
        wait_and_retry();
        return;
    }
    show(any ? RADIO_WORKING : RADIO_OFF, "");
    esp_err_t err = esp_wifi_scan_start(NULL, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan: %s", esp_err_to_name(err));
        wait_and_retry();
        return;
    }
    enter(PHASE_SCANNING, SCAN_TIMEOUT_MS);
}

static void join(const char* ssid) {
    wifi_config_t cfg = {0};
    lock();
    int i = wifi_nets_find(&nets, ssid);
    if (i >= 0) {
        /* Not strlcpy: a full-length name or key fills its field, with no room for a terminator */
        memcpy(cfg.sta.ssid, nets.nets[i].ssid, strnlen(nets.nets[i].ssid, sizeof(cfg.sta.ssid)));
        memcpy(cfg.sta.password, nets.nets[i].pass,
               strnlen(nets.nets[i].pass, sizeof(cfg.sta.password)));
    }
    unlock();
    if (i < 0 || !driver_start()) {
        look_around("");
        return;
    }
    if (ssid != target)
        strlcpy(target, ssid, sizeof(target));
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN; /* the strongest access point, not the first */
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    show(RADIO_WORKING, target);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK)
        err = esp_wifi_connect();
    if (err != ESP_OK)
        ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err)); /* the timeout moves on */
    enter(PHASE_JOINING, JOIN_TIMEOUT_MS);
}

static void try_next(void) {
    char ssid[WIFI_SSID_MAX + 1] = "";
    lock();
    int i = wifi_nets_next(&nets);
    if (i >= 0)
        strlcpy(ssid, nets.nets[i].ssid, sizeof(ssid));
    unlock();
    second_try = false;
    if (i >= 0)
        join(ssid);
    else
        wait_and_retry();
}

/* End the current connection or attempt, then join `ssid`, or look around if it is "". */
static void leave_then(const char* ssid) {
    strlcpy(after_leaving, ssid, sizeof(after_leaving));
    if (phase == PHASE_SCANNING)
        esp_wifi_scan_stop();
    if (phase == PHASE_CONNECTED || phase == PHASE_JOINING || phase == PHASE_LEAVING) {
        if (phase != PHASE_LEAVING)
            esp_wifi_disconnect();
        enter(PHASE_LEAVING, LEAVE_TIMEOUT_MS);
        return;
    }
    if (ssid[0])
        join(ssid);
    else
        look_around("");
}

static void left(void) {
    if (after_leaving[0])
        join(after_leaving);
    else
        look_around("");
}

static wifi_fail_t why(int reason) {
    switch (reason) {
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_MIC_FAILURE:
        case WIFI_REASON_AUTH_FAIL:
            return WIFI_FAIL_PASSWORD;
        case WIFI_REASON_NO_AP_FOUND:
            return WIFI_FAIL_NOT_FOUND;
        default:
            return WIFI_FAIL_OTHER;
    }
}

static void join_failed(wifi_fail_t fail, int reason) {
    /* A weak signal can look like a wrong password, and a busy access point can refuse once */
    if (!second_try && fail != WIFI_FAIL_NOT_FOUND) {
        second_try = true;
        join(target);
        return;
    }
    ESP_LOGW(TAG, "could not join \"%s\" (reason %d)", target, reason);
    char failed[WIFI_SSID_MAX + 1];
    strlcpy(failed, target, sizeof(failed));
    lock();
    int i = wifi_nets_find(&nets, failed);
    if (i >= 0)
        nets.nets[i].tried = true;
    if (by_name) {
        shared.fail = fail;
        memset(shared.fail_ssid, 0, sizeof(shared.fail_ssid));
        strlcpy(shared.fail_ssid, failed, sizeof(shared.fail_ssid));
    }
    unlock();
    if (by_name)
        look_around(failed); /* back to the one in use before, which is still first in the list */
    else
        try_next();
}

static wifi_kind_t kind_of(wifi_auth_mode_t auth) {
    switch (auth) {
        case WIFI_AUTH_OPEN:
            return WIFI_OPEN;
        case WIFI_AUTH_WPA2_PSK:
        case WIFI_AUTH_WPA_WPA2_PSK:
        case WIFI_AUTH_WPA3_PSK:
        case WIFI_AUTH_WPA2_WPA3_PSK:
            return WIFI_PERSONAL;
        default:
            return WIFI_UNUSABLE;
    }
}

/* Take the results of a scan: which saved networks are in range, and the list for wifi_nearby(). */
static void collect(void) {
    uint16_t n = SCAN_MAX;
    wifi_ap_record_t* found = heap_caps_calloc(n, sizeof(*found), MALLOC_CAP_SPIRAM);
    if (!found || esp_wifi_scan_get_ap_records(&n, found) != ESP_OK) {
        n = 0;
        esp_wifi_clear_ap_list();
    }
    lock();
    nearby_count = 0;
    survey_ends_ms = 0;
    for (int i = 0; i < n; i++) { /* strongest first */
        const char* ssid = (const char*)found[i].ssid;
        int known = wifi_nets_find(&nets, ssid);
        if (known >= 0)
            nets.nets[known].visible = true;
        bool listed = !ssid[0]; /* hidden */
        for (int j = 0; j < nearby_count && !listed; j++)
            listed = strcmp(nearby[j].ssid, ssid) == 0;
        if (listed || nearby_count == WIFI_NEARBY_MAX)
            continue;
        wifi_nearby_t* net = &nearby[nearby_count++];
        strlcpy(net->ssid, ssid, sizeof(net->ssid));
        net->rssi = found[i].rssi;
        net->kind = kind_of(found[i].authmode);
    }
    unlock();
    free(found);
}

/* Start a look around that was asked for, unless the radio is busy joining or leaving. */
static void serve_survey(void) {
    if (!survey_wanted)
        return;
    if (phase == PHASE_CONNECTED) {
        if (esp_wifi_scan_start(NULL, false) != ESP_OK) {
            lock();
            survey_ends_ms = 0;
            unlock();
        }
        survey_wanted = false;
    } else if (phase == PHASE_IDLE) {
        look_around("");
        survey_wanted = false;
    }
}

static void on_connected(void) {
    ESP_LOGI(TAG, "connected to \"%s\"", target);
    retry_ms = RETRY_MIN_MS;
    lock();
    if (wifi_nets_promote(&nets, target))
        save();
    if (strcmp(shared.fail_ssid, target) == 0)
        shared.fail = WIFI_FAIL_NONE;
    unlock();
    show(RADIO_CONNECTED, target);
    enter(PHASE_CONNECTED, 0);
}

static void on_timeout(void) {
    switch (phase) {
        case PHASE_JOINING:
            /* Stop the attempt first; its last event is then ignored or starts the next one */
            esp_wifi_disconnect();
            second_try = true;
            join_failed(WIFI_FAIL_OTHER, 0);
            break;
        case PHASE_LEAVING:
            left();
            break;
        case PHASE_SCANNING:
            esp_wifi_scan_stop();
            wait_and_retry();
            break;
        default:
            look_around("");
            break;
    }
}

static void on_message(const msg_t* msg) {
    switch (msg->type) {
        case MSG_SCANNED:
            if (phase == PHASE_SCANNING || phase == PHASE_CONNECTED)
                collect();
            if (phase == PHASE_SCANNING) {
                survey_wanted = false;
                try_next();
            }
            break;
        case MSG_GOT_IP:
            if (phase == PHASE_JOINING)
                on_connected();
            break;
        case MSG_DISCONNECTED:
            if (phase == PHASE_LEAVING) {
                left();
            } else if (phase == PHASE_JOINING && msg->reason != WIFI_REASON_ASSOC_LEAVE) {
                join_failed(why(msg->reason), msg->reason);
            } else if (phase == PHASE_CONNECTED) {
                ESP_LOGW(TAG, "lost \"%s\" (reason %d)", target, msg->reason);
                look_around("");
            }
            break;
        case MSG_JOIN:
            by_name = true;
            second_try = false;
            retry_ms = RETRY_MIN_MS;
            leave_then(msg->ssid);
            break;
        case MSG_SURVEY:
            survey_wanted = true;
            break;
        case MSG_CHANGED: {
            lock();
            bool gone = target[0] && wifi_nets_find(&nets, target) < 0;
            unlock();
            if (gone)
                leave_then("");
            else if (phase == PHASE_IDLE)
                look_around("");
            break;
        }
    }
}

static void wifi_task(void* arg) {
    look_around("");
    for (;;) {
        TickType_t wait = portMAX_DELAY;
        if (deadline_ms) {
            int64_t left_ms = deadline_ms - now_ms();
            wait = left_ms > 0 ? pdMS_TO_TICKS(left_ms) + 1 : 0;
        }
        msg_t msg;
        if (xQueueReceive(queue, &msg, wait))
            on_message(&msg);
        else
            on_timeout();
        serve_survey();
    }
}

/* ---- Public ---- */

void wifi_start(void) {
    mutex = xSemaphoreCreateMutex();
    queue = xQueueCreate(8, sizeof(msg_t));
    if (!mutex || !queue) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    if (!load())
        adopt_old_network();
    if (nets.count == 0)
        ESP_LOGI(TAG, "no networks yet; run `dot-host setup`");
    if (xTaskCreate(wifi_task, "wifi_nets", 4096, NULL, 3, NULL) != pdPASS)
        ESP_LOGE(TAG, "out of memory");
}

void wifi_get(wifi_snapshot_t* out) {
    memset(out, 0, sizeof(*out));
    if (!mutex)
        return;
    lock();
    memcpy(out, &shared, sizeof(*out));
    out->count = nets.count;
    for (int i = 0; i < nets.count; i++)
        strlcpy(out->ssids[i], nets.nets[i].ssid, sizeof(out->ssids[i]));
    unlock();
}

radio_state_t wifi_state(void) {
    return shared.state;
}

bool wifi_has_networks(void) {
    return nets.count > 0;
}

bool wifi_add(const char* ssid, const char* pass) {
    if (!mutex)
        return false;
    lock();
    bool ok = wifi_nets_add(&nets, ssid, pass) && save();
    unlock();
    if (ok) {
        const msg_t msg = {.type = MSG_CHANGED};
        xQueueSend(queue, &msg, pdMS_TO_TICKS(100));
    }
    return ok;
}

bool wifi_join(const char* ssid) {
    if (!mutex)
        return false;
    msg_t msg = {.type = MSG_JOIN};
    strlcpy(msg.ssid, ssid, sizeof(msg.ssid));
    lock();
    bool known = wifi_nets_find(&nets, ssid) >= 0;
    if (known) {
        /* Now, not when the task gets to it, so a caller polling for the result sees no old one */
        shared.state = RADIO_WORKING;
        memset(shared.current, 0, sizeof(shared.current));
        strlcpy(shared.current, ssid, sizeof(shared.current));
        shared.fail = WIFI_FAIL_NONE;
        memset(shared.fail_ssid, 0, sizeof(shared.fail_ssid));
    }
    unlock();
    return known && xQueueSend(queue, &msg, pdMS_TO_TICKS(100)) == pdTRUE;
}

bool wifi_forget(const char* ssid) {
    if (!mutex)
        return false;
    lock();
    bool ok = wifi_nets_remove(&nets, ssid) && save();
    if (ok && strcmp(shared.fail_ssid, ssid) == 0)
        shared.fail = WIFI_FAIL_NONE;
    unlock();
    if (ok) {
        const msg_t msg = {.type = MSG_CHANGED};
        xQueueSend(queue, &msg, pdMS_TO_TICKS(100));
    }
    return ok;
}

bool wifi_scan(void) {
    if (!mutex)
        return false;
    lock();
    survey_ends_ms = now_ms() + SURVEY_TIMEOUT_MS;
    unlock();
    const msg_t msg = {.type = MSG_SURVEY};
    return xQueueSend(queue, &msg, pdMS_TO_TICKS(100)) == pdTRUE;
}

int wifi_nearby(wifi_nearby_t out[WIFI_NEARBY_MAX]) {
    if (!mutex)
        return 0;
    lock();
    int n = nearby_count;
    if (now_ms() < survey_ends_ms)
        n = -1;
    else
        memcpy(out, nearby, sizeof(nearby));
    unlock();
    return n;
}

#else

void wifi_start(void) {
}

void wifi_get(wifi_snapshot_t* out) {
    memset(out, 0, sizeof(*out));
}

radio_state_t wifi_state(void) {
    return RADIO_OFF;
}

bool wifi_has_networks(void) {
    return false;
}

bool wifi_add(const char* ssid, const char* pass) {
    return false;
}

bool wifi_join(const char* ssid) {
    return false;
}

bool wifi_forget(const char* ssid) {
    return false;
}

bool wifi_scan(void) {
    return false;
}

int wifi_nearby(wifi_nearby_t out[WIFI_NEARBY_MAX]) {
    return 0;
}

#endif
