#include "radio.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "wifi.h"

#if CONFIG_DOT_BLUETOOTH
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#endif

static const char* TAG = "radio";

static volatile radio_state_t ble_state = RADIO_OFF;

radio_state_t radio_ble_state(void) {
    return ble_state;
}

#if CONFIG_DOT_BLUETOOTH
static uint8_t own_addr_type;

static void advertise(void);

static int on_gap_event(struct ble_gap_event* event, void* arg) {
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0)
                ble_state = RADIO_CONNECTED;
            else
                advertise();
            break;
        case BLE_GAP_EVENT_DISCONNECT:
        case BLE_GAP_EVENT_ADV_COMPLETE:
            advertise();
            break;
        default:
            break;
    }
    return 0;
}

static void advertise(void) {
    const char* name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t*)name;
    fields.name_len = strlen(name);
    fields.name_is_complete = 1;

    const struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc == 0)
        rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, on_gap_event, NULL);
    if (rc != 0)
        ESP_LOGE(TAG, "BLE advertising failed: %d", rc);
    ble_state = rc == 0 ? RADIO_WORKING : RADIO_OFF;
}

static void on_ble_sync(void) {
    if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &own_addr_type) != 0) {
        ESP_LOGE(TAG, "BLE has no usable address");
        return;
    }
    advertise();
}

static void ble_host_task(void* arg) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void ble_start(void) {
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BLE init failed: %s", esp_err_to_name(err));
        return;
    }
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("dot");
    ble_hs_cfg.sync_cb = on_ble_sync;
    nimble_port_freertos_init(ble_host_task);
}
#endif

void radio_start(void) {
    /* Bluetooth first: its controller needs one large block of internal RAM, which Wi-Fi leaves
     * too fragmented to find (ESP_ERR_NO_MEM) once it has started. */
    ESP_LOGI(TAG, "free internal RAM before radios: %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
#if CONFIG_DOT_BLUETOOTH
    ble_start();
    ESP_LOGI(TAG, "free internal RAM after Bluetooth: %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
#endif
    wifi_start();
}
