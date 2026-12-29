#include "usage_buddy.h"

#include <math.h>
#include <string.h>

#define COL_LEAF 0x7ddc5a
#define COL_LEAF_BACK 0x4fa23a
#define COL_CARD 0x1f1f1e /* its colours are toned down towards the cards */
#define COL_EYE 0x1b1622
#define COL_EYE_WHITE 0xf6efe6
#define COL_LIGHT 0xfff6c8
#define COL_BLANKET 0x6f7fa8
#define COL_BLANKET_TRIM 0xa9b6d6
#define COL_Z 0xfaf9f5

#define CELLS_PER_S 4 /* walking */
#define RECT_MAX 48
#define ROWS_MAX 8
#define TAU 6.2831853f

typedef enum {
    ACT_STAND,
    ACT_WALK,
    ACT_HOP,
    ACT_STRETCH,
    ACT_TRICK, /* each has its own */
    ACT_NAP,
    ACT_LEAVE, /* off the right edge; one of the next three follows */
    ACT_ENTER,
    ACT_FLY_IN,
    ACT_PEEK_SIDE,
    ACT_PEEK_CARD,
} act_t;

/* A body is rows of cells. What sits on top (Tuft's leaves, Blip's light) and Bop's mitts are drawn
 * separately. */
typedef struct {
    uint32_t color;
    int cols, rows;
    const char* body[ROWS_MAX];
    int leg_row;   /* from here down the body is legs, which step; 0 if it has none */
    int eye_row;   /* eyes are two cells tall */
    float eye_gap; /* from the middle to each eye; 0 for a single large one */
} sprite_t;

static const sprite_t sprites[BUDDY_COUNT] = {
    [BUDDY_TUFT] = {0xffd84a,
                    9,
                    6,
                    {".XXXXXXX.", "XXXXXXXXX", "XXXXXXXXX", "XXXXXXXXX", "XXXXXXXXX", ".XXXXXXX."},
                    0,
                    2,
                    2},
    [BUDDY_BLIP] = {0x5fdcc4,
                    8,
                    8,
                    {"...XX...", "...XX...", "..XXXX..", ".XXXXXX.", "XXXXXXXX", "XXXXXXXX",
                     "XXXXXXXX", ".XXXXXX."},
                    0,
                    4,
                    1.5f},
    [BUDDY_NOOK] = {0xa78bfa,
                    8,
                    8,
                    {"..XXXX..", ".XXXXXX.", "XXXXXXXX", "XXXXXXXX", "XXXXXXXX", "XXXXXXXX",
                     "XXX..XXX", "XXX..XXX"},
                    6,
                    3,
                    1.5f},
    [BUDDY_WINK] = {0xff8cc3,
                    8,
                    8,
                    {"X......X", "XX....XX", "XXXXXXXX", "XXXXXXXX", "XXXXXXXX", "XXXXXXXX",
                     ".XXXXXX.", ".XX..XX."},
                    7,
                    3,
                    0},
    [BUDDY_BOP] = {0x5aa9ff,
                   9,
                   8,
                   {"..XXXXX..", ".XXXXXXX.", "XXXXXXXXX", "XXXXXXXXX", "XXXXXXXXX", "XXXXXXXXX",
                    "XXXXXXXXX", "XXXXXXXXX"},
                   0,
                   2,
                   2},
};

typedef struct {
    int16_t x, y, w, h;
    uint32_t color;
} rect_t;

/* A picture of it: flat rectangles, so that two can be compared to see what to redraw */
typedef struct {
    rect_t rects[RECT_MAX];
    int count;
    bool behind;
} picture_t;

typedef enum { EYES_OPEN, EYES_HALF, EYES_SHUT } eyes_t;

typedef struct {
    float x, y;     /* its feet */
    float sx, sy;   /* stretched about its feet */
    float lean;     /* how far the top is shifted sideways */
    float nod;      /* and down */
    float look;     /* the eyes, sideways */
    float step;     /* -1 to 1: which foot is up; only when `walking` */
    float turn;     /* Blip, spinning: how far round, in radians */
    float hands[2]; /* Bop: how far up, in cells */
    eyes_t eyes;
    bool walking, flying, behind, blanket, snoring;
} pose_t;

static lv_obj_t* layers[2]; /* in front, behind */
static usage_spot_t spot;
static usage_mood_t mood;
static act_t act;
static usage_critter_t critter, next_critter;
static uint32_t act_start, act_ms, now;
static float x, from_x, to_x;
static picture_t shown;

static float ease(float u) {
    u = u < 0 ? 0 : u > 1 ? 1 : u;
    return u * u * (3 - 2 * u);
}

/* In at the start, out at the end, 1 in between */
static float in_out(float u, float edge) {
    return u < 0.5f ? ease(u / edge) : ease((1 - u) / edge);
}

/* A slow sine that stays exact however long the device has been on */
static float wave(uint32_t period_ms) {
    return sinf(TAU * (now % period_ms) / period_ms);
}

static uint32_t mix(uint32_t color, uint32_t into, int percent) {
    return lv_color_to_u32(lv_color_mix(lv_color_hex(into), lv_color_hex(color),
                                        (uint8_t)(percent * 255 / 100))) &
           0xffffff;
}

/* ---- Deciding what to do ---- */

static void start(act_t next, uint32_t ms) {
    act = next;
    act_start = now;
    act_ms = ms;
    from_x = to_x = x;
}

/* Walk, or fly, to `target` at a stroll */
static void start_towards(act_t next, float target) {
    float cells = fabsf(target - x) / spot.cell;
    float per_s = mood == BUDDY_AWAKE ? CELLS_PER_S : CELLS_PER_S * 0.7f;
    start(next, (uint32_t)(cells / per_s * 1000) + 400);
    to_x = target;
}

static float somewhere(int min, int max) {
    return max > min ? (float)lv_rand(min, max) : (float)min;
}

static float off_screen(void) {
    return spot.edge_x + (BUDDY_HALF_CELLS + 0.5f) * spot.cell;
}

static void peek_over_card(void) {
    x = somewhere(spot.peek_min_x, spot.peek_max_x);
    start(ACT_PEEK_CARD, lv_rand(7000, 10000));
}

static void walk_in(void) {
    x = off_screen();
    start_towards(ACT_ENTER, somewhere(spot.min_x, spot.max_x));
}

static void come_back(void) {
    uint32_t dice = lv_rand(0, 99);
    if (spot.peek_y && dice < 40) {
        peek_over_card();
    } else if (dice < 65) {
        x = off_screen();
        start(ACT_PEEK_SIDE, lv_rand(5000, 7000));
    } else if (dice < 80 && mood == BUDDY_AWAKE && critter == BUDDY_TUFT) {
        x = somewhere(spot.min_x, spot.max_x);
        start(ACT_FLY_IN, 4500);
    } else {
        walk_in();
    }
}

static void next_act(void) {
    bool relieved = critter != next_critter;
    if (mood == BUDDY_ASLEEP) {
        critter = next_critter;
        /* Wherever it was, bed is on the floor */
        x = (spot.min_x + spot.max_x) / 2;
        start(ACT_STAND, 60000);
        return;
    }
    bool away = act == ACT_LEAVE || act == ACT_PEEK_SIDE || act == ACT_PEEK_CARD;
    if (relieved && away) {
        critter = next_critter;
        walk_in();
        return;
    }
    if (relieved) {
        start_towards(ACT_LEAVE, off_screen());
        return;
    }
    if (act == ACT_LEAVE) {
        come_back();
        return;
    }
    if (away) {
        walk_in();
        return;
    }
    if (act != ACT_STAND) { /* a pause after everything */
        start(ACT_STAND, lv_rand(2500, 6000));
        return;
    }

    uint32_t dice = lv_rand(0, 99);
    if (mood == BUDDY_DROWSY) {
        if (dice < 45)
            start(ACT_NAP, lv_rand(8000, 14000));
        else if (dice < 70)
            start(ACT_STRETCH, 3200);
        else
            start_towards(ACT_WALK, somewhere(spot.min_x, spot.max_x));
    } else if (dice < 40) {
        start_towards(ACT_WALK, somewhere(spot.min_x, spot.max_x));
    } else if (dice < 55) {
        start(ACT_STRETCH, 3200);
    } else if (dice < (spot.peek_y ? 70 : 59)) { /* seldom from home: it leaves it empty */
        start_towards(ACT_LEAVE, off_screen());
    } else if (mood == BUDDY_SETTLED) {
        start(ACT_STAND, lv_rand(3000, 6000));
    } else if (dice < 85) {
        start(ACT_HOP, 1500);
    } else {
        start(ACT_TRICK, 5500);
        if (critter == BUDDY_TUFT) /* it flies somewhere */
            to_x = somewhere(spot.min_x, spot.max_x);
    }
}

/* ---- The pose at this moment ---- */

/* What each does to show off */
static void add_trick(pose_t* p, float u) {
    float c = spot.cell, along = in_out(u, 0.2f);
    float beat = sinf(TAU * (now - act_start) / 1400.0f) * along;
    switch (critter) {
        case BUDDY_TUFT: /* hovers under its sprout */
            p->flying = true;
            p->x = from_x + (to_x - from_x) * ease((u - 0.2f) / 0.6f);
            p->y -= in_out(u, 0.22f) * (c * 1.7f + wave(1900) * c * 0.25f);
            p->lean = (to_x > from_x ? 1 : -1) * in_out(u, 0.4f) * c * 0.5f;
            break;
        case BUDDY_BLIP: /* turns like a top, winding up and down */
            p->turn = TAU * 3 * ease(u);
            p->lean = sinf(u * TAU * 1.5f) * c * 0.6f * along;
            p->look = 0;
            break;
        case BUDDY_NOOK: /* dances from foot to foot */
            p->walking = true;
            p->step = beat;
            p->lean = beat * c * 1.1f;
            p->look = beat * c * 0.4f;
            break;
        case BUDDY_WINK: /* a metronome, eye first */
            p->lean = beat * c * 2.4f;
            p->look = beat * c * 0.8f;
            break;
        case BUDDY_BOP: /* waves its mitts in turn */
            p->hands[0] = fmaxf(0, beat) * 4;
            p->hands[1] = fmaxf(0, -beat) * 4;
            p->lean = beat * c * 0.5f;
            break;
        default:
            break;
    }
}

static pose_t pose_now(void) {
    static const uint16_t breath_ms[] = {5400, 6300, 7400, 9000};
    static const uint16_t blink_every_ms[] = {5000, 4200, 3600};
    static const uint16_t blink_ms[] = {160, 400, 900};
    float c = spot.cell;
    float u = act_ms ? (float)(now - act_start) / act_ms : 1;
    float breath = wave(breath_ms[mood]) * 0.022f;

    pose_t p = {.x = x, .y = spot.floor_y, .sx = 1 - breath / 2, .sy = 1 + breath};
    if (mood == BUDDY_ASLEEP) {
        p.sx *= 1.08f;
        p.sy *= 0.86f;
        p.eyes = EYES_SHUT;
        p.blanket = p.snoring = true;
        return p;
    }

    p.lean = wave(10400) * c * 0.35f;
    p.look = mood == BUDDY_DROWSY ? 0 : roundf(wave(13900) * c * 0.35f);
    p.eyes = now % blink_every_ms[mood] < blink_ms[mood] ? EYES_SHUT
             : mood == BUDDY_DROWSY                      ? EYES_HALF
                                                         : EYES_OPEN;
    if (mood == BUDDY_DROWSY)
        p.nod = fmaxf(0, wave(7800)) * c * 0.5f;
    else /* Bop's mitts are never quite still */
        for (int i = 0; i < 2; i++) p.hands[i] = fmaxf(0, i ? wave(7000) : -wave(7000)) * 0.8f;

    switch (act) {
        case ACT_WALK:
        case ACT_LEAVE:
        case ACT_ENTER: {
            float dir = to_x > from_x ? 1 : -1;
            p.x = from_x + (to_x - from_x) * u;
            p.walking = true;
            p.step = sinf(TAU * (now - act_start) / 900.0f);
            p.lean = dir * c * 0.4f + p.step * c * 0.3f; /* a waddle */
            p.hands[0] = fmaxf(0, p.step) * 0.8f;
            p.hands[1] = fmaxf(0, -p.step) * 0.8f;
            p.look = dir * c * 0.5f;
            break;
        }
        case ACT_HOP: {
            float v = u * 2 - (int)(u * 2); /* two hops */
            float up = v < 0.25f || v > 0.85f ? 0 : (v - 0.25f) / 0.6f;
            float squash = v < 0.25f   ? sinf(v / 0.25f * TAU / 2)
                           : v > 0.85f ? sinf((v - 0.85f) / 0.15f * TAU / 2)
                                       : 0;
            p.y -= 4 * up * (1 - up) * c * 2.6f;
            p.sy *= 1 - 0.14f * squash + (up > 0 ? 0.05f : 0);
            p.sx *= 1 + 0.1f * squash;
            break;
        }
        case ACT_STRETCH: {
            float reach = in_out(u, 0.4f);
            p.sy *= 1 + 0.14f * reach;
            p.sx *= 1 - 0.07f * reach;
            p.lean = sinf(u * TAU) * c * reach;
            if (u > 0.15f && u < 0.8f)
                p.eyes = EYES_SHUT;
            break;
        }
        case ACT_TRICK:
            add_trick(&p, u);
            break;
        case ACT_FLY_IN: {
            float left = 1 - ease(u);
            p.flying = true;
            p.y -= left * (spot.floor_y + c);
            p.lean = sinf(u * TAU * 1.5f) * c * left;
            break;
        }
        case ACT_NAP: {
            float down = in_out(u, 0.15f);
            p.sy *= 1 - 0.14f * down;
            p.sx *= 1 + 0.08f * down;
            p.eyes = EYES_SHUT;
            p.nod = 0;
            p.snoring = u > 0.15f && u < 0.9f;
            break;
        }
        case ACT_PEEK_SIDE: {
            float in = in_out(u, 0.2f);
            /* Far enough to show an eye */
            float at = spot.edge_x + (sprites[critter].eye_gap > 0 ? 0.2f : -1.4f) * c;
            p.x = off_screen() + (at - off_screen()) * in;
            p.lean = -c * 1.2f * in;
            p.look = u > 0.35f && u < 0.7f ? -c * 0.5f : 0;
            break;
        }
        case ACT_PEEK_CARD: {
            /* Up to just below the eyes, with one quick duck on the way */
            float up = in_out(u, 0.14f) * (1 - 0.75f * in_out((u - 0.42f) / 0.16f, 0.5f));
            const sprite_t* s = &sprites[critter];
            float hidden = spot.peek_y + 10 * c;
            float peeking = spot.peek_y + c * (s->rows - s->eye_row - 2 - 0.7f);
            p.behind = true;
            p.y = hidden + (peeking - hidden) * up;
            p.look = (u < 0.4f ? -1 : 1) * c * 0.5f;
            break;
        }
        default:
            break;
    }
    return p;
}

/* ---- Drawing ---- */

static void add(picture_t* pic, float x1, float y1, float x2, float y2, uint32_t color) {
    int left = (int)roundf(x1), top = (int)roundf(y1);
    int w = (int)roundf(x2) - left, h = (int)roundf(y2) - top;
    if (w <= 0 || h <= 0 || pic->count == RECT_MAX)
        return;
    pic->rects[pic->count++] = (rect_t){left, top, w, h, color};
}

static void add_box(picture_t* pic, float left, float top, float w, float h, uint32_t color) {
    add(pic, left, top, left + w, top + h, color);
}

static void add_leaves(picture_t* pic, const pose_t* p, float stem_x, float top) {
    float c = spot.cell;
    uint32_t leaf = mix(COL_LEAF, COL_CARD, 20), back = mix(COL_LEAF_BACK, COL_CARD, 20);

    add_box(pic, stem_x - c / 2, top - c, c, c + 1, leaf);
    if (p->flying) {
        float turn = cosf(TAU * (now % 520) / 520.0f), len = c * (0.6f + 2.2f * fabsf(turn));
        float y = top - c * 1.5f;
        add_box(pic, stem_x - len, y, len, c * 0.55f, turn > 0 ? leaf : back);
        add_box(pic, stem_x, y, len, c * 0.55f, turn > 0 ? back : leaf);
        return;
    }
    float flap = roundf(wave(7000) * c * 0.4f), droop = mood >= BUDDY_DROWSY ? c * 0.4f : 0;
    add_box(pic, stem_x - c * 2.5f, top - 2 * c + flap + droop, 2 * c, c, leaf);
    add_box(pic, stem_x + c * 0.5f, top - 2 * c - flap + droop, 2 * c, c, leaf);
}

/* One of a pair: `w` narrows it as it turns away */
static void add_eye(picture_t* pic, eyes_t eyes, float middle, float top, float w) {
    float c = spot.cell, left = middle - w / 2;
    if (eyes == EYES_SHUT) {
        add_box(pic, left - w * 0.25f, top + c, w * 1.5f, fmaxf(2, c * 0.3f), COL_EYE);
        return;
    }
    float lid = eyes == EYES_HALF ? c : mood == BUDDY_SETTLED ? c * 0.4f : 0;
    add_box(pic, left, top + lid, w, 2 * c - lid, COL_EYE);
    if (eyes == EYES_OPEN)
        add_box(pic, left + w * 0.15f, top + lid + c * 0.2f, w * 0.35f, c * 0.35f, 0xffffff);
}

static void add_big_eye(picture_t* pic, const pose_t* p, float middle, float top) {
    float c = spot.cell;
    if (p->eyes == EYES_SHUT) {
        add_box(pic, middle - 1.75f * c, top + c, 3.5f * c, fmaxf(2, c * 0.3f), COL_EYE);
        return;
    }
    float lid = p->eyes == EYES_HALF ? c : mood == BUDDY_SETTLED ? c * 0.4f : 0;
    float look = LV_CLAMP(-c, p->look * 1.3f, c);
    add_box(pic, middle - 1.5f * c, top + lid, 3 * c, 2 * c - lid, COL_EYE_WHITE);
    add_box(pic, middle - c / 2 + look, top + lid, c, 2 * c - lid, COL_EYE);
}

static void add_eyes(picture_t* pic, const pose_t* p, uint32_t body, float middle, float top) {
    float c = spot.cell, gap = sprites[critter].eye_gap * c;
    if (gap == 0) {
        add_big_eye(pic, p, middle, top);
        return;
    }
    if (p->turn == 0) {
        for (int side = -1; side <= 1; side += 2)
            add_eye(pic, p->eyes, middle + side * gap + p->look, top, c);
        return;
    }
    /* Spinning: the eyes, and a stripe on its back, slide round and show only from the front */
    float radius = 3.7f * c, away = asinf(gap / radius);
    float back = cosf(p->turn + TAU / 2);
    if (back > 0.1f)
        add_box(pic, middle + sinf(p->turn + TAU / 2) * radius * 0.85f - back * c / 2, top,
                back * c, 3 * c, mix(body, 0xffffff, 35));
    for (int side = -1; side <= 1; side += 2) {
        float facing = cosf(p->turn + side * away);
        if (facing > 0.15f)
            add_eye(pic, p->eyes, middle + sinf(p->turn + side * away) * radius, top, facing * c);
    }
}

/* Bop's: they float beside it, `base` being where it stands */
static void add_mitts(picture_t* pic, const pose_t* p, uint32_t body, float base) {
    float c = spot.cell;
    uint32_t color = mix(body, 0xffffff, 30);
    for (int i = 0; i < 2; i++) {
        float middle = p->x + (i ? 5 : -5) * c, bottom = base - (0.2f + p->hands[i]) * c;
        add_box(pic, middle - 1.3f * c, bottom - 2 * c, 2.6f * c, 2 * c, color);
        add_box(pic, middle - c, bottom - 2.4f * c, 2 * c, c * 0.4f, color);
    }
}

/* A z made of four strokes, drifting up and fading */
static void add_snore(picture_t* pic, float left, float top) {
    float c = spot.cell;
    for (int i = 0; i < 2; i++) {
        float u = (float)((now + i * 4000) % 8000) / 8000;
        float s = fmaxf(1, roundf(c * (0.16f + 0.14f * u)));
        float zx = left + c * u * 2, zy = top - c * u * 3.5f;
        uint32_t color = mix(COL_Z, COL_CARD, 100 - (int)(sinf(u * TAU / 2) * 80));
        add_box(pic, zx, zy, 4 * s, s, color);
        add_box(pic, zx + 2 * s, zy + s, s, s, color);
        add_box(pic, zx + s, zy + 2 * s, s, s, color);
        add_box(pic, zx, zy + 3 * s, 4 * s, s, color);
    }
}

/* One row of the body, a rectangle for each run of cells; `lift` raises its bottom edge on the left
 * and right half. */
static void add_row(picture_t* pic, const char* row, float left, float cell, float top,
                    float bottom, const float lift[2], uint32_t color) {
    for (int i = 0; row[i]; i++) {
        if (row[i] != 'X')
            continue;
        int first = i;
        while (row[i + 1] == 'X') i++;
        add(pic, left + first * cell, top, left + (i + 1) * cell,
            bottom - lift[first * 2 >= (int)strlen(row)], color);
    }
}

static void paint(picture_t* pic, const pose_t* p) {
    static const uint8_t tone[] = {12, 18, 24, 32};
    const sprite_t* s = &sprites[critter];
    float c = spot.cell;
    uint32_t body = mix(s->color, COL_CARD, tone[mood]);
    float lift[2] = {0}, no_lift[2] = {0};
    if (p->walking) {
        lift[0] = fmaxf(0, -p->step) * c * 0.5f;
        lift[1] = fmaxf(0, p->step) * c * 0.5f;
    }
    /* Those without legs put out small feet to walk on */
    float feet = p->walking && !s->leg_row ? c * 0.5f : 0;
    float base = p->y - feet;

    pic->count = 0;
    pic->behind = p->behind;
    for (int i = 0; feet > 0 && i < 2; i++)
        add_box(pic, p->x + (i ? 1 : -1) * s->eye_gap * c - c, base - 1 - lift[i], 2 * c, feet + 1,
                mix(body, 0x000000, 30));

    float row_y[ROWS_MAX + 1], shift[ROWS_MAX + 1];
    for (int j = 0; j <= s->rows; j++) {
        int up = s->rows - j;
        row_y[j] = base - up * c * p->sy + p->nod * up / ROWS_MAX;
        shift[j] = p->lean * up / ROWS_MAX;
    }
    /* Legs are drawn in one piece, so that a raised foot does not swallow its row */
    int rows = s->leg_row ? s->leg_row + 1 : s->rows;
    for (int j = 0; j < rows; j++) {
        bool legs = s->leg_row && j == s->leg_row;
        add_row(pic, s->body[j], p->x + shift[j] - s->cols * c * p->sx / 2, c * p->sx, row_y[j],
                legs ? base : row_y[j + 1], legs ? lift : no_lift, body);
    }

    if (critter == BUDDY_TUFT) {
        add_leaves(pic, p, p->x + p->lean, row_y[0]);
    } else if (critter == BUDDY_BLIP) {
        int glow = mood == BUDDY_ASLEEP ? 10 : 50 + (int)(wave(4800) * 50);
        add_box(pic, p->x + shift[0] - c / 2, row_y[0] - c, c, c,
                mix(mix(body, COL_CARD, 50), COL_LIGHT, glow));
    }
    add_eyes(pic, p, body, p->x + shift[s->eye_row], row_y[s->eye_row]);

    float half = (s->cols + 1.6f) / 2 * c * p->sx;
    if (p->blanket) {
        float top = row_y[s->rows - 2] - c * 0.2f;
        add(pic, p->x - half, top, p->x + half, base, COL_BLANKET);
        add_box(pic, p->x - half, top, 2 * half, c * 0.6f, COL_BLANKET_TRIM);
        for (int i = -1; i <= 1; i++)
            add_box(pic, p->x + i * 3 * c - c * 0.35f, top + c * 1.1f, c * 0.7f, c * 0.6f,
                    COL_BLANKET_TRIM);
    }
    if (critter == BUDDY_BOP) /* over the card's edge when peeking, else at its sides */
        add_mitts(pic, p, body, p->behind ? row_y[s->eye_row + 2] + 1.3f * c : base);
    if (p->snoring)
        add_snore(pic, p->x + half, row_y[0]);
}

static void grow(lv_area_t* area, const rect_t* r) {
    if (r->x < area->x1)
        area->x1 = r->x;
    if (r->y < area->y1)
        area->y1 = r->y;
    if (r->x + r->w - 1 > area->x2)
        area->x2 = r->x + r->w - 1;
    if (r->y + r->h - 1 > area->y2)
        area->y2 = r->y + r->h - 1;
}

/* Swap in the new picture and redraw around the rectangles that differ. */
static void show(const picture_t* next) {
    lv_area_t dirty = {LV_COORD_MAX, LV_COORD_MAX, LV_COORD_MIN, LV_COORD_MIN};
    int most = LV_MAX(next->count, shown.count);
    for (int i = 0; i < most; i++) {
        const rect_t* a = i < shown.count ? &shown.rects[i] : NULL;
        const rect_t* b = i < next->count ? &next->rects[i] : NULL;
        if (a && b && next->behind == shown.behind && memcmp(a, b, sizeof(*a)) == 0)
            continue;
        if (a)
            grow(&dirty, a);
        if (b)
            grow(&dirty, b);
    }
    shown = *next;
    if (dirty.x1 <= dirty.x2)
        lv_obj_invalidate_area(layers[0], &dirty);
}

static void draw_cb(lv_event_t* e) {
    if (lv_event_get_current_target(e) != layers[shown.behind])
        return;
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    for (int i = 0; i < shown.count; i++) {
        const rect_t* r = &shown.rects[i];
        lv_area_t area = {r->x, r->y, r->x + r->w - 1, r->y + r->h - 1};
        rect.bg_color = lv_color_hex(r->color);
        lv_draw_rect(layer, &rect, &area);
    }
}

/* ---- The outside ---- */

void usage_buddy_create_layer(lv_obj_t* screen, bool behind) {
    lv_obj_t* layer = lv_obj_create(screen);
    lv_obj_remove_style_all(layer);
    lv_obj_remove_flag(layer, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(layer, LV_PCT(100), LV_PCT(100));
    lv_obj_add_event_cb(layer, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    layers[behind] = layer;
}

void usage_buddy_place(const usage_spot_t* new_spot, bool enter) {
    bool moved = memcmp(&spot, new_spot, sizeof(spot)) != 0;
    spot = *new_spot;
    if (enter) {
        now = lv_tick_get();
        critter = next_critter; /* nobody saw the last one go */
        if (mood == BUDDY_ASLEEP) {
            next_act();
        } else if (spot.peek_y) {
            come_back();
        } else { /* at home it is simply there */
            x = (spot.min_x + spot.max_x) / 2;
            start(ACT_STAND, 3000);
        }
    } else if (moved && act != ACT_STAND) {
        act = ACT_WALK; /* whatever it was doing, end up standing within the new limits */
        next_act();
    }
    if (act == ACT_STAND)
        x = LV_CLAMP(spot.min_x, x, spot.max_x);
}

void usage_buddy_set_mood(usage_mood_t new_mood) {
    if (new_mood == mood)
        return;
    bool bed = new_mood == BUDDY_ASLEEP || mood == BUDDY_ASLEEP;
    mood = new_mood;
    if (bed && spot.cell) {
        now = lv_tick_get();
        act = ACT_WALK;
        next_act();
    }
}

void usage_buddy_set_critter(usage_critter_t new_critter) {
    if (new_critter == next_critter)
        return;
    next_critter = new_critter;
    if (mood == BUDDY_ASLEEP) /* it would lie there for a while yet */
        critter = next_critter;
}

void usage_buddy_poke(void) {
    if (act == ACT_STAND && mood <= BUDDY_SETTLED) {
        now = lv_tick_get();
        start(ACT_HOP, 1500);
    }
}

void usage_buddy_frame(uint32_t now_ms) {
    if (!spot.cell)
        return;
    now = now_ms;
    if (now - act_start >= act_ms) {
        x = to_x;
        next_act();
    }
    pose_t pose = pose_now();
    static picture_t next; /* large for the stack */
    paint(&next, &pose);
    show(&next);
}
