#include "usage_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "sdkconfig.h"
#include "usage.h"
#include "usage_bar.h"
#include "usage_buddy.h"
#include "usage_digits.h"
#include "usage_math.h"

LV_FONT_DECLARE(usage_font_92);
LV_FONT_DECLARE(usage_font_34);

#define COL_BG 0x121212
#define COL_PANEL 0x1f1f1e
#define COL_TEXT 0xfaf9f5
#define COL_DIM 0xb0aea5
#define COL_AMBER 0xd97757
#define COL_OK 0x9db37f

#define PANEL_X 40
#define PANEL_W 400
#define PANEL_PAD 18
#define PANEL_RADIUS 16
#define BIG_Y 64
#define BIG_H 226
#define SMALL_Y 302
#define SMALL_H 108
#define FULL_X 16
#define FULL_W 448
#define FULL_BIG_Y 16
#define FULL_BIG_H 284
#define FULL_SMALL_Y 312
#define FULL_SMALL_H 152
/* The AMOLED's corners have a radius of about 92 px (measured off Waveshare's dimension drawing).
 * The cards' outer corners follow it, FULL_X in; the content moves in to stay clear of them. */
#define FULL_RADIUS (92 - FULL_X)
#define FULL_PAD 28
#define FULL_PRINT_X 40 /* the small print sits right in the corners */
#define FIVE_HOURS_MIN (5 * 60)
#define WEEK_MIN (7 * 24 * 60)

/* Far beyond any real reading, and small enough that the arithmetic on them cannot overflow */
#define PCT_MAX 999
#define RESET_MAX_MIN 99999

#define ROLL_MS 900
#define FRAME_MS 40
#define SWEEP_EVERY_MS 3000
#define SWEEP_MS 1200
#define SWEEP_REACH 2
#define SCAN_MS 700 /* one way across, while a tap's refresh is on its way */
#define SCAN_REACH 3
#define HEADER_MS 40000 /* how often the window's name pops in over its reset time */
#define NAME_MS 4000    /* and how long it stays */
#define FADE_MS 300

/* The home view: the critter over a slim bar, the percentage and when it resets */
#define HOME_CELL 20
#define HOME_FLOOR_Y 298
#define HOME_ROAM 56 /* to each side of the middle */
#define HOME_BAR_Y 324
#define HOME_BAR_W 240
#define HOME_BAR_H 14
#define HOME_PCT_Y 357
#define HOME_NOTE_Y 406
#define HOME_DRIFT 4 /* moved about by this much from time to time, to spare the AMOLED */
#define VISIT_EVERY_MS (5 * 60 * 1000) /* the meter comes by this often on its own */
#define VISIT_MS 30000                 /* and stays this long */
#define LINGER_MS 60000 /* how long a touched meter fills the screen before going home */

#define BUDDY_CELL 8 /* the critter on the meter */
#if CONFIG_DOT_BOARD_AMOLED_2_16
#define EDGE_X 480
#else
#define EDGE_X 462 /* the round glass, at the height of the bar */
#endif

/* What a card shows, in thousandths of a percent, so it can glide from one reading to the next. */
typedef struct {
    int32_t value, projected;
} shown_t;

typedef struct {
    lv_obj_t* panel;
    lv_obj_t* square; /* full screen: keeps the two corners facing the other card tight */
    usage_digits_t digits;
    usage_bar_t bar;
    const char* name;
    lv_obj_t* header;  /* takes turns showing the window's name and `detail` */
    char detail[32];   /* when it resets; empty until there is a reading */
    lv_obj_t* outlook; /* where the current pace leads */
    shown_t from, now, to;
} window_t;

static lv_obj_t* summary_label;
static char title[48] = "Claude tokens today"; /* the reading's own top line */
static char status[48];                        /* replaces it while something is wrong */
static lv_timer_t* tap_timer;                  /* running while a tap's message is up */
static lv_timer_t* frame_timer;
static bool scanning;   /* a refresh is on its way */
static bool dimmed;     /* the reading is old */
static bool left_alone; /* the framework asked for the full screen */
static bool filling;    /* and the cards have it */
static window_t five_hours_win;
static window_t week_win;

static bool home = true;    /* showing the critter alone rather than the meter */
static bool swapping;       /* on the way from one to the other */
static uint32_t view_since; /* tick at which the present view came up, or was last left alone */
static uint32_t stay_ms;    /* how long after that the meter gives way to home */
static lv_obj_t* home_group;
static usage_bar_t home_bar;
static lv_obj_t* home_pct;
static lv_obj_t* home_note; /* when it resets, or what is wrong */

static lv_obj_t* make_label(lv_obj_t* parent, uint32_t color, const lv_font_t* font) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

/* A card: its reset time, or now and then the window's name, at top right, the figure at left, the
 * bar, and beneath it where the current pace leads. */
static void make_window(lv_obj_t* scr, window_t* win, const char* name, bool big) {
    lv_obj_t* panel = lv_obj_create(scr);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(panel, PANEL_X, big ? BIG_Y : SMALL_Y);
    lv_obj_set_size(panel, PANEL_W, big ? BIG_H : SMALL_H);
    lv_obj_set_style_bg_color(panel, lv_color_hex(COL_PANEL), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, PANEL_RADIUS, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    win->panel = panel;

    /* Created first, so it lies behind the card's contents */
    win->square = lv_obj_create(panel);
    lv_obj_remove_style_all(win->square);
    lv_obj_remove_flag(win->square, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(win->square, lv_color_hex(COL_PANEL), 0);
    lv_obj_set_style_bg_opa(win->square, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(win->square, PANEL_RADIUS, 0);
    lv_obj_add_flag(win->square, LV_OBJ_FLAG_HIDDEN);

    const int inner = PANEL_W - 2 * PANEL_PAD;
    usage_digits_create(&win->digits, panel, big ? &usage_font_92 : &usage_font_34, &usage_font_34,
                        PANEL_PAD, big ? 76 : 26, big ? 260 : 200, lv_color_hex(COL_TEXT));

    usage_bar_create(&win->bar, panel, PANEL_PAD, big ? 126 : 48, inner, big ? 46 : 16);

    const lv_font_t* small_print = big ? &lv_font_montserrat_20 : &lv_font_montserrat_16;
    win->name = name;
    win->header = make_label(panel, COL_TEXT, small_print);
    lv_label_set_text(win->header, name);
    lv_obj_align(win->header, LV_ALIGN_TOP_RIGHT, -PANEL_PAD, big ? 14 : 16);
    win->outlook = make_label(panel, COL_OK, small_print);
    lv_label_set_text(win->outlook, "");
    lv_obj_align(win->outlook, LV_ALIGN_BOTTOM_RIGHT, -PANEL_PAD, big ? -8 : -6);

    win->now = win->to = (shown_t){0, 0};
}

static void set_text(lv_obj_t* label, const char* text) {
    if (strcmp(lv_label_get_text(label), text) != 0)
        lv_label_set_text(label, text);
}

/* The home view's copy of the 5-hour card */
static void show_home(void) {
    const window_t* win = &five_hours_win;
    char buf[16];
    const char* pct = win->digits.text; /* a token count, or nothing */
    if (!pct[0] && win->detail[0]) {
        snprintf(buf, sizeof(buf), "%d%%", LV_MIN((int)((win->now.value + 500) / 1000), PCT_MAX));
        pct = buf;
    }
    usage_bar_set(&home_bar, win->now.value, 0);
    set_text(home_pct, pct);
    set_text(home_note, status[0] ? status : win->detail[0] ? win->detail : "Waiting for usage");
}

static void show(window_t* win) {
    usage_bar_set(&win->bar, win->now.value, win->now.projected);
    if (win == &five_hours_win)
        show_home();
    if (!win->digits.text[0])
        usage_digits_set_value(&win->digits, win->now.value);
}

static int32_t between(int32_t from, int32_t to, int32_t k) {
    return from + (int32_t)((int64_t)(to - from) * k / 1000);
}

static void roll_cb(void* var, int32_t k) {
    window_t* win = var;
    win->now.value = between(win->from.value, win->to.value, k);
    win->now.projected = between(win->from.projected, win->to.projected, k);
    show(win);
}

static void glide_to(window_t* win, shown_t to) {
    if (to.value == win->to.value && to.projected == win->to.projected) {
        show(win);
        return;
    }
    win->from = win->now;
    win->to = to;

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, win);
    lv_anim_set_exec_cb(&anim, roll_cb);
    lv_anim_set_values(&anim, 0, 1000);
    lv_anim_set_duration(&anim, ROLL_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}

/* The light on one bar: a scan back and forth while refreshing, else a sweep along the filled
 * blocks every few seconds, else (an old reading) nothing. */
static void light(window_t* win, uint32_t now_ms) {
    if (scanning) {
        int32_t k = now_ms % (2 * SCAN_MS);
        if (k > SCAN_MS)
            k = 2 * SCAN_MS - k;
        usage_bar_set_light(&win->bar, k * (USAGE_BAR_BLOCKS - 1) * 1000 / SCAN_MS, SCAN_REACH,
                            false);
        return;
    }
    int32_t at = USAGE_BAR_NO_LIGHT;
    uint32_t phase = now_ms % SWEEP_EVERY_MS;
    if (!dimmed && phase < SWEEP_MS) {
        int filled = win->now.value * USAGE_BAR_BLOCKS / 100000;
        at = -SWEEP_REACH * 1000 + (int32_t)phase * (filled + 2 * SWEEP_REACH) * 1000 / SWEEP_MS;
    }
    usage_bar_set_light(&win->bar, at, SWEEP_REACH, true);
}

/* The reset time, giving way to the window's name now and then; both cards together, fading out
 * and back in. Before the first reading there is only the name. */
static void show_header(window_t* win, uint32_t now_ms) {
    uint32_t into = now_ms % HEADER_MS;
    bool detail = into >= NAME_MS && win->detail[0];
    const char* text = detail ? win->detail : win->name;
    if (strcmp(lv_label_get_text(win->header), text) != 0) {
        lv_label_set_text(win->header, text);
        lv_obj_set_style_text_color(win->header, lv_color_hex(detail ? COL_DIM : COL_TEXT), 0);
    }

    /* How far from the nearest changeover: into the name, or back to the time */
    uint32_t edge = into < NAME_MS
                        ? (into < NAME_MS - into ? into : NAME_MS - into)
                        : (into - NAME_MS < HEADER_MS - into ? into - NAME_MS : HEADER_MS - into);
    lv_opa_t opa = edge < FADE_MS && win->detail[0] ? LV_OPA_COVER * edge / FADE_MS : LV_OPA_COVER;
    if (lv_obj_get_style_text_opa(win->header, LV_PART_MAIN) != opa)
        lv_obj_set_style_text_opa(win->header, opa, 0);
}

static void set_home(bool on);

static void frame_cb(lv_timer_t* timer) {
    uint32_t now_ms = lv_tick_get();
    usage_buddy_frame(now_ms);
    /* The meter visits now and then, if it has something to show, and goes home after a while.
     * Once touched, it stays until the framework says the screen has been left alone again. */
    if (left_alone && !swapping) {
        uint32_t shown_ms = now_ms - view_since;
        if (home && shown_ms >= VISIT_EVERY_MS && five_hours_win.detail[0] && !status[0]) {
            stay_ms = VISIT_MS;
            set_home(false);
        } else if (!home && shown_ms >= stay_ms)
            set_home(true);
    }
    if (home)
        return;
    light(&five_hours_win, now_ms);
    light(&week_win, now_ms);
    show_header(&five_hours_win, now_ms);
    show_header(&week_win, now_ms);
}

/* The cards' places: the usual ones, or filling the screen. */
static void place_window(window_t* win, bool big, bool full) {
    int x = full ? FULL_X : PANEL_X, w = full ? FULL_W : PANEL_W;
    int y = big ? (full ? FULL_BIG_Y : BIG_Y) : (full ? FULL_SMALL_Y : SMALL_Y);
    int h = big ? (full ? FULL_BIG_H : BIG_H) : (full ? FULL_SMALL_H : SMALL_H);
    int pad = full ? FULL_PAD : PANEL_PAD;
    lv_obj_set_pos(win->panel, x, y);
    lv_obj_set_size(win->panel, w, h);
    lv_obj_set_style_radius(win->panel, full ? FULL_RADIUS : PANEL_RADIUS, 0);
    if (full) {
        /* The big card's lower corners and the small card's upper ones */
        int square_h = h - FULL_RADIUS + PANEL_RADIUS;
        lv_obj_set_pos(win->square, 0, big ? h - square_h : 0);
        lv_obj_set_size(win->square, w, square_h);
        lv_obj_remove_flag(win->square, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(win->square, LV_OBJ_FLAG_HIDDEN);
    }
    usage_digits_place(&win->digits, pad, big ? (full ? 100 : 76) : (full ? 44 : 26));
    usage_bar_place(&win->bar, pad, big ? (full ? 160 : 126) : (full ? 76 : 48), w - 2 * pad,
                    big ? (full ? 60 : 46) : (full ? 24 : 16));
    int print_x = full ? FULL_PRINT_X : PANEL_PAD;
    lv_obj_align(win->header, LV_ALIGN_TOP_RIGHT, -print_x, full ? 24 : (big ? 14 : 16));
    lv_obj_align(win->outlook, LV_ALIGN_BOTTOM_RIGHT, -print_x, full ? -20 : (big ? -8 : -6));
}

/* Where the critter can be on the view that is up */
static void place_buddy(bool enter) {
    if (swapping)
        return; /* show_view() does it, in the dark */
    usage_spot_t spot = {.cell = HOME_CELL,
                         .floor_y = HOME_FLOOR_Y,
                         .min_x = 240 - HOME_ROAM,
                         .max_x = 240 + HOME_ROAM,
                         .edge_x = EDGE_X};
    if (!home) {
        const int half = (int)(BUDDY_CELL * BUDDY_HALF_CELLS);
        const usage_digits_t* digits = &five_hours_win.digits;
        /* On the bar, right of the figure at its widest on the way to the new reading */
        int32_t most = LV_MAX(five_hours_win.now.value, five_hours_win.to.value);
        int glyphs = most >= 100000 ? 4 : most >= 10000 ? 3 : 2;
        int figure = digits->text[0] ? 200 : glyphs * lv_font_get_glyph_width(digits->font, '0', 0);
        int left = (filling ? FULL_X + FULL_PAD : PANEL_X + PANEL_PAD);
        int right = (filling ? FULL_X + FULL_W - FULL_PAD : PANEL_X + PANEL_W - PANEL_PAD);
        spot.cell = BUDDY_CELL;
        spot.floor_y = filling ? FULL_BIG_Y + 160 : BIG_Y + 126;
        spot.min_x = left + figure + half;
        spot.max_x = right - half;
        /* A dimmed card is see-through: no hiding behind it */
        spot.peek_y = dimmed ? 0 : filling ? FULL_SMALL_Y : SMALL_Y;
        spot.peek_min_x = left + half;
        spot.peek_max_x = 160; /* clear of where the pace leads */
    }
    usage_buddy_place(&spot, enter);
}

static void set_hidden(lv_obj_t* obj, bool hidden) {
    if (hidden)
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

/* The top line stays whenever it says something is wrong, or answers a tap. */
static void apply_layout(void) {
#if CONFIG_DOT_BOARD_AMOLED_2_16 /* the round screen has no room to grow into */
    bool full = left_alone && !status[0] && !tap_timer;
    if (home || swapping || full == filling)
        return;
    filling = full;
    set_hidden(summary_label, full);
    place_window(&five_hours_win, true, full);
    place_window(&week_win, false, full);
    lv_obj_update_layout(lv_obj_get_parent(summary_label));
    show(&five_hours_win);
    show(&week_win);
    place_buddy(false);
#endif
}

void usage_ui_fullscreen(bool on) {
    left_alone = on;
    if (on && !home) { /* fill the screen for a while before going home */
        view_since = lv_tick_get();
        stay_ms = LINGER_MS;
    }
    apply_layout();
}

static void show_top_line(void) {
    lv_label_set_text(summary_label, status[0] ? status : title);
}

static void end_tap_message(void) {
    scanning = false;
    if (tap_timer) {
        lv_timer_delete(tap_timer);
        tap_timer = NULL;
    }
}

/* Put the view `home` asks for on screen. */
static void show_view(void) {
    swapping = false;
    view_since = lv_tick_get();
    if (home) {
        end_tap_message();
        show_top_line();
        lv_obj_align(home_group, LV_ALIGN_TOP_MID, (int)lv_rand(0, 2 * HOME_DRIFT) - HOME_DRIFT,
                     (int)lv_rand(0, HOME_DRIFT));
    }
    set_hidden(home_group, !home);
    set_hidden(five_hours_win.panel, home);
    set_hidden(week_win.panel, home);
    set_hidden(summary_label, home || filling);
    apply_layout();
    place_buddy(true);
}

static void set_home(bool on) {
    if (on == home)
        return;
    home = on;
    swapping = true;
    app_fade(show_view);
}

static void tap_timeout_cb(lv_timer_t* timer) {
    end_tap_message();
    show_top_line();
    apply_layout();
}

/* A tap at home brings up the meter. A tap there refreshes the usage; the top line says what came
 * of it until the next reading replaces it. Swipes never get here: the app switcher cancels the
 * press first. */
static void tapped_cb(lv_event_t* e) {
    char buf[48];
    uint32_t wait_s = 0;
    if (swapping)
        return;
    if (home) {
        left_alone = false; /* the framework is about to say so too */
        set_home(false);
        return;
    }
    usage_buddy_poke();
    usage_refresh_t result = usage_refresh(&wait_s);
    switch (result) {
        case USAGE_REFRESH_STARTED:
            snprintf(buf, sizeof(buf), "Refreshing...");
            break;
        case USAGE_REFRESH_LIMITED:
            if (wait_s < 120)
                snprintf(buf, sizeof(buf), "Easy: try again in %us", (unsigned)wait_s);
            else
                snprintf(buf, sizeof(buf), "Easy: try again in %um", (unsigned)(wait_s + 59) / 60);
            break;
        default:
            return;
    }
    lv_label_set_text(summary_label, buf);
    /* If no reading arrives (the request failed), do not leave the message up */
    bool was_scanning = scanning;
    end_tap_message();
    /* A second, too-early tap does not stop the scan the first one started */
    scanning = was_scanning || result == USAGE_REFRESH_STARTED;
    tap_timer = lv_timer_create(tap_timeout_cb, 6000, NULL);
    apply_layout();
}

static void make_home(lv_obj_t* scr) {
    home_group = lv_obj_create(scr);
    lv_obj_remove_style_all(home_group);
    lv_obj_remove_flag(home_group, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(home_group, 320, 460);
    usage_bar_create(&home_bar, home_group, (320 - HOME_BAR_W) / 2, HOME_BAR_Y, HOME_BAR_W,
                     HOME_BAR_H);
    home_pct = make_label(home_group, COL_TEXT, &usage_font_34);
    lv_label_set_text(home_pct, "");
    lv_obj_align(home_pct, LV_ALIGN_TOP_MID, 0, HOME_PCT_Y);
    home_note = make_label(home_group, COL_DIM, &lv_font_montserrat_20);
    lv_label_set_text(home_note, "Waiting for usage");
    lv_obj_align(home_note, LV_ALIGN_TOP_MID, 0, HOME_NOTE_Y);
}

void usage_ui_create(lv_obj_t* scr) {
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);

    summary_label = make_label(scr, COL_DIM, &lv_font_montserrat_20);
    lv_label_set_text(summary_label, "Claude tokens today");
    lv_obj_align(summary_label, LV_ALIGN_TOP_MID, 0, 28);

    lv_obj_add_event_cb(scr, tapped_cb, LV_EVENT_CLICKED, NULL);
    make_window(scr, &five_hours_win, "5 hours", true);
    usage_buddy_create_layer(scr, true);
    make_window(scr, &week_win, "7 days", false);
    make_home(scr);
    usage_buddy_create_layer(scr, false);
    show_view();
    lv_obj_update_layout(scr); /* the bars need their positions to redraw single blocks */
    frame_timer = lv_timer_create(frame_cb, FRAME_MS, NULL);
}

void usage_ui_suspend(void) {
    if (!frame_timer)
        return;
    lv_timer_pause(frame_timer);
    end_tap_message();
    /* Jump to where each card was heading: nothing should move off screen */
    window_t* wins[] = {&five_hours_win, &week_win};
    for (int i = 0; i < 2; i++) {
        lv_anim_delete(wins[i], roll_cb);
        wins[i]->now = wins[i]->to;
        usage_bar_set_light(&wins[i]->bar, USAGE_BAR_NO_LIGHT, SWEEP_REACH, true);
        show(wins[i]);
        show_header(wins[i], NAME_MS + FADE_MS); /* back to the reset time */
        lv_obj_set_style_text_opa(wins[i]->header, LV_OPA_COVER, 0);
    }
    show_top_line();
}

void usage_ui_resume(void) {
    if (!frame_timer)
        return;
    home = true;
    show_view();
    lv_timer_resume(frame_timer);
}

static void format_duration(char* out, size_t size, int minutes) {
    if (minutes < 60)
        snprintf(out, size, "%dm", minutes);
    else if (minutes < 1440)
        snprintf(out, size, "%dh %dm", minutes / 60, minutes % 60);
    else
        snprintf(out, size, "%dd %dh", minutes / 1440, (minutes % 1440) / 60);
}

/* Where the pace leads, from the reading as it arrived. Nothing for an old reading. */
static void set_outlook(window_t* win, int pct, int left_at_reading, int window_min, int age_min) {
    int projected = usage_projected_pct(pct, left_at_reading, window_min);
    char buf[32] = "", time[16];
    uint32_t color = COL_OK;

    if (pct >= 100) {
        snprintf(buf, sizeof(buf), "Full");
        color = COL_AMBER;
    } else if (age_min >= USAGE_STALE_MIN || projected < 0) {
        /* too old, or too early, to say */
    } else if (projected > 100) {
        int to_full = usage_minutes_to_full(pct, left_at_reading, window_min) - age_min;
        format_duration(time, sizeof(time), to_full > 0 ? to_full : 0);
        snprintf(buf, sizeof(buf), "Full in %s", time);
        color = COL_AMBER;
    } else {
        snprintf(buf, sizeof(buf), "On pace for %d%%", projected);
    }
    lv_label_set_text(win->outlook, buf);
    lv_obj_set_style_text_color(win->outlook, lv_color_hex(color), 0);
}

/* Show a window as a percentage of its budget, with the reset time beside it. With
 * no budget (a negative percentage) the token count takes the place of the percentage. */
static void set_window(window_t* win, const char* tokens, const char* pct_text,
                       const char* reset_text, int window_min, int age_min) {
    char buf[32], time[16];
    int pct = LV_MIN(atoi(pct_text), PCT_MAX);
    int left_at_reading = LV_CLAMP(-1, atoi(reset_text), RESET_MAX_MIN);
    int left = usage_minutes_left(left_at_reading, age_min);

    if (pct < 0) {
        lv_anim_delete(win, roll_cb);
        win->now = win->to = (shown_t){0, 0};
        usage_digits_set_text(&win->digits, tokens);
        snprintf(win->detail, sizeof(win->detail), "No usage data");
        lv_label_set_text(win->outlook, "");
        show(win);
        place_buddy(false);
        return;
    }

    if (left < 0)
        snprintf(buf, sizeof(buf), "%s tokens", tokens);
    else if (left == 0)
        snprintf(buf, sizeof(buf), "Reset due");
    else {
        format_duration(time, sizeof(time), left);
        snprintf(buf, sizeof(buf), "Resets in %s", time);
    }
    snprintf(win->detail, sizeof(win->detail), "%s", buf);
    set_outlook(win, pct, left_at_reading, window_min, age_min);

    int projected =
        age_min >= USAGE_STALE_MIN ? -1 : usage_projected_pct(pct, left_at_reading, window_min);
    shown_t to = {
        .value = pct * 1000,
        .projected = projected < 0 ? 0 : (projected > 100 ? 100 : projected) * 1000,
    };
    if (win->digits.text[0])
        usage_digits_set_value(&win->digits, win->now.value);
    glide_to(win, to);
}

void usage_ui_set_critter(unsigned turn) {
    usage_buddy_set_critter((usage_critter_t)(turn % BUDDY_COUNT));
}

void usage_ui_update(const char* today, const char* five_hours, const char* week,
                     const char* messages, const char* pct_5h, const char* pct_7d,
                     const char* reset_5h, const char* reset_7d, int age_min) {
    if (!summary_label)
        return;

    if (today[0] == '-') /* standalone: no transcripts, so no token counts */
        snprintf(title, sizeof(title), "Claude plan usage");
    else
        snprintf(title, sizeof(title), "Today: %s tokens, %s msgs", today, messages);

    set_window(&five_hours_win, five_hours, pct_5h, reset_5h, FIVE_HOURS_MIN, age_min);
    set_window(&week_win, week, pct_7d, reset_7d, WEEK_MIN, age_min);

    place_buddy(false); /* first, so that it goes to bed clear of the figure */
    int32_t used = five_hours_win.to.value / 1000;
    usage_buddy_set_mood(used >= 100  ? BUDDY_ASLEEP
                         : used >= 80 ? BUDDY_DROWSY
                         : used >= 50 ? BUDDY_SETTLED
                                      : BUDDY_AWAKE);
}

/* Short enough for the top of the round display. */
static const char* problem_text(usage_problem_t problem) {
    switch (problem) {
        case USAGE_NOT_SET_UP:
            return "Plug in, run dot-host setup";
        case USAGE_NO_HOST:
            return "Start dot-host on computer";
        case USAGE_NO_WIFI:
            return "No Wi-Fi";
        case USAGE_TOKEN_REJECTED:
            return "Token rejected";
        case USAGE_UNREACHABLE:
            return "Can't reach Claude";
        default:
            return NULL;
    }
}

void usage_ui_set_status(usage_problem_t problem, bool stale, int age_min, bool new_reading) {
    if (!summary_label)
        return;

    const char* wrong = problem_text(problem);
    if (wrong)
        snprintf(status, sizeof(status), "%s", wrong);
    else if (stale)
        snprintf(status, sizeof(status), "Updated %dm ago", age_min);
    else
        status[0] = '\0';

    dimmed = stale;
    lv_opa_t opa = stale ? LV_OPA_50 : LV_OPA_COVER;
    lv_obj_set_style_opa(five_hours_win.panel, opa, 0);
    lv_obj_set_style_opa(week_win.panel, opa, 0);
    lv_obj_set_style_opa(home_group, opa, 0);
    lv_obj_set_style_text_color(home_note, lv_color_hex(wrong ? COL_AMBER : COL_DIM), 0);
    show_home();
    place_buddy(false);

    if (new_reading)
        end_tap_message();
    if (!tap_timer)
        show_top_line();
    apply_layout();
}
