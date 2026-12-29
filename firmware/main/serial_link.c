#include "serial_link.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define LINE_BYTES 256
#define READ_WAIT_MS 100
#define IMAGE_SIDE_MAX 480
#define IMAGE_STALL_MS 2000 /* a host that goes quiet for this long mid-image is gone */

static const char* TAG = "serial";

typedef struct {
    uint8_t* dst;  // NULL: payload is too large for the image buffer and is discarded
    size_t received;
    size_t remaining;
    int w, h;
    uint32_t color;
} image_rx_t;

/* Whether the size matches the dimensions: whoever draws the image trusts them to stay inside the
 * buffer. RGB565, two bytes a pixel. */
static bool image_size_ok(int w, int h, unsigned nbytes) {
    return w > 0 && h > 0 && w <= IMAGE_SIDE_MAX && h <= IMAGE_SIDE_MAX &&
           nbytes == (unsigned)w * (unsigned)h * 2;
}

static void image_rx_finish(image_rx_t* rx) {
    if (rx->dst)
        app_handle_image(rx->dst, rx->w, rx->h, rx->color);
}

/* CFG:<key>|<value> stores a setting, CFG:REBOOT restarts. Answers CFG:OK or CFG:ERR. Handled
 * here, not by an app, so it works whichever screen is showing. Values are never logged. */
static void on_config(const char* arg) {
    if (strcmp(arg, "REBOOT") == 0) {
        serial_link_send("CFG:OK\n");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    }
    char key[16];
    const char* sep = strchr(arg, '|');
    if (!sep || (size_t)(sep - arg) >= sizeof(key)) {
        serial_link_send("CFG:ERR\n");
        return;
    }
    memcpy(key, arg, sep - arg);
    key[sep - arg] = '\0';
    serial_link_send(settings_set(key, sep + 1) ? "CFG:OK\n" : "CFG:ERR\n");
}

/* `cut` means the line was longer than the buffer. Its start may still be worth showing, but not
 * worth storing: a setting would be saved incomplete. */
static void on_line(const char* line, bool cut, image_rx_t* rx) {
    unsigned nbytes, color;
    if (strncmp(line, "CFG:", 4) == 0) {
        if (cut)
            serial_link_send("CFG:ERR\n");
        else
            on_config(line + 4);
    } else if (sscanf(line, "IMG:%dx%d:%u:%x", &rx->w, &rx->h, &nbytes, &color) == 4) {
        rx->color = color;
        rx->dst = image_size_ok(rx->w, rx->h, nbytes) ? app_image_buffer(nbytes) : NULL;
        rx->received = 0;
        rx->remaining = nbytes;
    } else {
        app_handle_line(line);
    }
}

static void reader_task(void* arg) {
    char line[LINE_BYTES];
    size_t len = 0;
    bool cut = false;
    int quiet_ms = 0;
    image_rx_t rx = {0};
    uint8_t chunk[64];

    for (;;) {
        int n = usb_serial_jtag_read_bytes(chunk, sizeof(chunk), pdMS_TO_TICKS(READ_WAIT_MS));

        /* Give up on an image that stopped arriving, or it would swallow the next host's lines */
        quiet_ms = n > 0 ? 0 : quiet_ms + READ_WAIT_MS;
        if (quiet_ms >= IMAGE_STALL_MS) {
            rx.remaining = 0;
            quiet_ms = 0;
        }

        for (int i = 0; i < n;) {
            if (rx.remaining > 0) {
                size_t take = (size_t)(n - i) < rx.remaining ? (size_t)(n - i) : rx.remaining;
                if (rx.dst)
                    memcpy(rx.dst + rx.received, &chunk[i], take);
                rx.received += take;
                rx.remaining -= take;
                i += (int)take;
                if (rx.remaining == 0)
                    image_rx_finish(&rx);
                continue;
            }

            char c = (char)chunk[i++];
            if (c != '\n' && c != '\r') {
                if (len < sizeof(line) - 1)
                    line[len++] = c;
                else
                    cut = true;
            } else if (len > 0) {
                line[len] = '\0';
                on_line(line, cut, &rx);
                len = 0;
                cut = false;
            }
        }
    }
}

void serial_link_start(void) {
    usb_serial_jtag_driver_config_t cfg = {.rx_buffer_size = 1024, .tx_buffer_size = 1024};
    esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        ESP_LOGE(TAG, "USB serial driver install failed: %s", esp_err_to_name(err));

    xTaskCreatePinnedToCore(reader_task, "serial_link", 4096, NULL, 3, NULL, 0);
}

void serial_link_send(const char* msg) {
    usb_serial_jtag_write_bytes((const uint8_t*)msg, strlen(msg), pdMS_TO_TICKS(100));
}
