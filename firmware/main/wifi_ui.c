#include "wifi_ui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "update.h"
#include "wifi.h"

#if CONFIG_DOT_WIFI

#define POLL_MS 200
#define ROW_WIDTH 400
#define ROW_HEIGHT 64
#define LIST_TOP 116
#define LIST_HEIGHT 290

#define COL_TEXT 0xFFFFFF
#define COL_DIM 0x909090
#define COL_ROW 0x1C1C1E
#define COL_PRESSED 0x3A3A3C
#define COL_OK 0x2ECC71
#define COL_WORKING 0xF5A623
#define COL_BAD 0xE74C3C
#define COL_UPDATE 0x1E7E45

static lv_obj_t* overlay; /* NULL while closed */
static lv_obj_t* note;
static lv_obj_t* list;
static lv_timer_t* poll_timer;
static wifi_snapshot_t shown;
static update_snapshot_t shown_update;
static char forgetting[WIFI_SSID_MAX + 1]; /* held, and waiting for a tap to confirm */
static bool redraw;

static lv_obj_t* make_label(lv_obj_t* parent, uint32_t color, const lv_font_t* font) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

static void close_overlay(void) {
    lv_timer_delete(poll_timer);
    poll_timer = NULL;
    lv_obj_delete_async(overlay); /* not at once: this may be one of its own events */
    overlay = NULL;
    app_set_covered(false);
}

static void close_cb(lv_event_t* e) {
    if (overlay)
        close_overlay();
}

/* The rows are rebuilt by the timer, never in their own events. */
static void row_tapped_cb(lv_event_t* e) {
    const char* ssid = shown.ssids[(intptr_t)lv_event_get_user_data(e)];
    if (strcmp(forgetting, ssid) == 0)
        wifi_forget(ssid);
    else if (!forgetting[0] &&
             !(shown.state == RADIO_CONNECTED && strcmp(shown.current, ssid) == 0))
        wifi_join(ssid);
    forgetting[0] = '\0'; /* a tap on another row only calls it off */
    redraw = true;
}

static void row_held_cb(lv_event_t* e) {
    strlcpy(forgetting, shown.ssids[(intptr_t)lv_event_get_user_data(e)], sizeof(forgetting));
    /* The row is about to be replaced under the finger; lifting it must not tap the new one */
    lv_indev_wait_release(lv_indev_active());
    redraw = true;
}

static void update_tapped_cb(lv_event_t* e) {
    update_install();
}

/* Above the networks, while there is an update */
static void add_update_row(void) {
    const update_snapshot_t* u = &shown_update;
    bool can_tap = u->state == UPDATE_AVAILABLE || u->state == UPDATE_FAILED;
    char text[48];
    switch (u->state) {
        case UPDATE_AVAILABLE:
            snprintf(text, sizeof(text), u->rolled_back ? "Try %s again" : "Update to %s",
                     u->version);
            break;
        case UPDATE_DOWNLOADING:
            snprintf(text, sizeof(text), "Downloading %s: %d%%", u->version, u->percent);
            break;
        case UPDATE_FAILED:
            snprintf(text, sizeof(text), "Update failed. Try again");
            break;
        case UPDATE_RESTARTING:
            snprintf(text, sizeof(text), "Restarting...");
            break;
        default:
            return;
    }
    lv_obj_t* row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, ROW_WIDTH, ROW_HEIGHT);
    lv_obj_set_style_radius(row, 20, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(can_tap ? COL_UPDATE : COL_ROW), 0);
    if (can_tap) {
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_PRESSED), LV_STATE_PRESSED);
        lv_obj_add_event_cb(row, update_tapped_cb, LV_EVENT_SHORT_CLICKED, NULL);
    }
    lv_obj_t* label = make_label(row, COL_TEXT, &lv_font_montserrat_24);
    lv_label_set_text(label, text);
    lv_obj_center(label);
}

static void add_row(int i) {
    const char* ssid = shown.ssids[i];
    bool asking = strcmp(forgetting, ssid) == 0;
    bool current = strcmp(shown.current, ssid) == 0;

    lv_obj_t* row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, ROW_WIDTH, ROW_HEIGHT);
    lv_obj_set_style_radius(row, 20, 0);
    lv_obj_set_style_pad_hor(row, 22, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(asking ? COL_BAD : COL_ROW), 0);
    if (!asking)
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_PRESSED), LV_STATE_PRESSED);
    /* Short click: letting go after holding is not a tap */
    lv_obj_add_event_cb(row, row_tapped_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)i);
    lv_obj_add_event_cb(row, row_held_cb, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);

    lv_obj_t* name = make_label(row, COL_TEXT, &lv_font_montserrat_24);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(name, asking ? 190 : 310, lv_font_get_line_height(&lv_font_montserrat_24));
    lv_label_set_text(name, ssid);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);

    if (!asking && !current)
        return;
    lv_obj_t* mark = make_label(row,
                                asking                           ? COL_TEXT
                                : shown.state == RADIO_CONNECTED ? COL_OK
                                                                 : COL_WORKING,
                                &lv_font_montserrat_20);
    lv_label_set_text(mark, asking                           ? "Tap to forget"
                            : shown.state == RADIO_CONNECTED ? LV_SYMBOL_OK
                                                             : LV_SYMBOL_REFRESH);
    lv_obj_align(mark, LV_ALIGN_RIGHT_MID, 0, 0);
}

static void set_note(void) {
    char text[96];
    uint32_t color = COL_DIM;
    if (shown.fail != WIFI_FAIL_NONE) {
        const char* why = shown.fail == WIFI_FAIL_PASSWORD    ? "wrong password"
                          : shown.fail == WIFI_FAIL_NOT_FOUND ? "not in range"
                                                              : "could not connect";
        snprintf(text, sizeof(text), "%s: %s", shown.fail_ssid, why);
        color = COL_WORKING;
    } else if (shown.state == RADIO_CONNECTED) {
        snprintf(text, sizeof(text), "Connected");
        color = COL_OK;
    } else if (shown.current[0]) {
        snprintf(text, sizeof(text), "Connecting...");
    } else if (shown.count) {
        snprintf(text, sizeof(text), "Looking for networks...");
    } else {
        text[0] = '\0';
    }
    lv_label_set_text(note, text);
    lv_obj_set_style_text_color(note, lv_color_hex(color), 0);
}

static void draw(void) {
    int32_t scrolled = lv_obj_get_scroll_y(list);
    lv_obj_clean(list);
    set_note();
    add_update_row();
    for (int i = 0; i < shown.count; i++) add_row(i);
    if (shown.count == 0) {
        lv_obj_t* empty = make_label(list, COL_TEXT, &lv_font_montserrat_24);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(empty, "\nNo networks yet.\nPlug in and run\ndot-host setup");
    }
    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, scrolled, LV_ANIM_OFF);
}

static bool touching(void) {
    for (lv_indev_t* indev = lv_indev_get_next(NULL); indev; indev = lv_indev_get_next(indev))
        if (lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED)
            return true;
    return false;
}

static void poll_cb(lv_timer_t* timer) {
    if (app_is_idle()) {
        close_overlay();
        return;
    }
    wifi_snapshot_t now;
    wifi_get(&now);
    update_snapshot_t update;
    update_get(&update);
    /* Rows must not move under a finger that is about to tap one */
    if (!redraw && (touching() || (memcmp(&now, &shown, sizeof(now)) == 0 &&
                                   memcmp(&update, &shown_update, sizeof(update)) == 0)))
        return;
    redraw = false;
    shown = now;
    shown_update = update;
    draw();
}

void wifi_ui_open(void) {
    if (overlay)
        return;
    app_set_covered(true);
    forgetting[0] = '\0';
    redraw = false;

    overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(overlay, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);

    lv_obj_t* title = make_label(overlay, COL_TEXT, &lv_font_montserrat_24);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  Wi-Fi");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 38);

    lv_obj_t* done = make_label(overlay, COL_TEXT, &lv_font_montserrat_24);
    lv_label_set_text(done, LV_SYMBOL_CLOSE);
    lv_obj_align(done, LV_ALIGN_TOP_RIGHT, -46, 38);
    lv_obj_add_flag(done, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(done, 26);
    lv_obj_add_event_cb(done, close_cb, LV_EVENT_CLICKED, NULL);

    note = make_label(overlay, COL_DIM, &lv_font_montserrat_20);
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(note, ROW_WIDTH, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(note, LV_ALIGN_TOP_MID, 0, 78);

    list = lv_obj_create(overlay);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, ROW_WIDTH, LIST_HEIGHT);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, LIST_TOP);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(list, 10, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    lv_obj_t* hint = make_label(overlay, COL_DIM, &lv_font_montserrat_16);
    lv_label_set_text_fmt(hint, "Tap to switch, hold to forget   |   %.15s",
                          update_running_version());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -34);

    wifi_get(&shown);
    update_get(&shown_update);
    draw();
    poll_timer = lv_timer_create(poll_cb, POLL_MS, NULL);
}

#else

void wifi_ui_open(void) {
}

#endif
