#include "spark.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The little Claude as an 8-bit sprite: an orange starburst with a face,
   rasterised onto a GRID x GRID block of chunky pixels and only redrawn when
   its frame actually changes. No easing anywhere: every movement is a
   discrete step on a slow clock. */

#define GRID        20
#define CELL        5                    /* screen px per sprite pixel */
#define SIZE        (GRID * CELL)        /* 100 px */
#define N_RAYS      11
#define TICK_MS     100

#define TWO_PI      6.2831853f

/* Step timings */
#define SPIN_STEP_MS    400              /* working: one notch per step */
#define SPIN_NOTCHES    (N_RAYS * 3)     /* notches per full turn */
#define LOOK_STEP_MS    1600             /* working: eyes glance */
#define BREATHE_MS      2000             /* idle: two-frame breathe */
#define BLINK_MS        150
#define HOP_MS          300

static lv_color_t COLOR_CLAUDE, COLOR_SLEEP, COLOR_EYE, COLOR_BG;

static lv_obj_t *s_canvas;
static uint16_t s_buf[SIZE * SIZE] __attribute__((aligned(4)));
static uint8_t s_cells[GRID][GRID];       /* 0 bg, 1 body/ray, 2 eye */
static uint8_t s_prev_cells[GRID][GRID];
static lv_color_t s_prev_color;
static int s_base_y;

static spark_mode_t s_mode = SPARK_SLEEP;
static int s_notch;                        /* rotation, in notches */
static int s_look;                         /* -1, 0, +1 cells */
static bool s_breathe_out;
static uint32_t s_next_spin, s_next_look, s_next_breathe, s_next_blink, s_blink_until, s_hop_until;

static const float JITTER[N_RAYS] = {
    1.00f, 0.82f, 0.95f, 0.78f, 0.98f, 0.86f, 0.92f, 0.80f, 1.00f, 0.84f, 0.90f,
};

/* Distance from point p to segment a-b. */
static float seg_dist(float px, float py, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay;
    float t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    float qx = ax + t * dx - px, qy = ay + t * dy - py;
    return sqrtf(qx * qx + qy * qy);
}

static void rasterise(float scale, bool eyes_shut)
{
    memset(s_cells, 0, sizeof(s_cells));
    const float c = GRID / 2.0f;
    const float half_w = 0.85f;
    const float body_r = 3.3f * (0.7f + 0.3f * scale);
    float angle = TWO_PI * s_notch / SPIN_NOTCHES;

    float ex[N_RAYS], ey[N_RAYS];
    for (int i = 0; i < N_RAYS; i++) {
        float a = angle + TWO_PI * i / N_RAYS;
        float len = (GRID / 2.0f - 0.6f) * scale * JITTER[i];
        ex[i] = c + cosf(a) * len;
        ey[i] = c + sinf(a) * len;
    }

    for (int y = 0; y < GRID; y++) {
        for (int x = 0; x < GRID; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float dc = sqrtf((px - c) * (px - c) + (py - c) * (py - c));
            if (dc <= body_r) { s_cells[y][x] = 1; continue; }
            for (int i = 0; i < N_RAYS; i++) {
                if (seg_dist(px, py, c, c, ex[i], ey[i]) <= half_w) { s_cells[y][x] = 1; break; }
            }
        }
    }

    /* Face: two 1x2 eyes either side of centre (cells 8 and 11 of 20). */
    int lx = 8 + s_look, rx = 11 + s_look;
    if (eyes_shut) {
        s_cells[9][lx] = s_cells[9][rx] = 2;
    } else {
        s_cells[8][lx] = s_cells[9][lx] = 2;
        s_cells[8][rx] = s_cells[9][rx] = 2;
    }
}

static void paint(lv_color_t body)
{
    uint16_t cols[3] = { lv_color_to_u16(COLOR_BG), lv_color_to_u16(body), lv_color_to_u16(COLOR_EYE) };
    for (int gy = 0; gy < GRID; gy++) {
        for (int gx = 0; gx < GRID; gx++) {
            uint16_t v = cols[s_cells[gy][gx]];
            uint16_t *row = &s_buf[(gy * CELL) * SIZE + gx * CELL];
            for (int y = 0; y < CELL; y++) {
                for (int x = 0; x < CELL; x++) row[y * SIZE + x] = v;
            }
        }
    }
    lv_obj_invalidate(s_canvas);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get();
    float scale;
    bool shut = false;

    switch (s_mode) {
    case SPARK_WORKING:
        if ((int32_t)(now - s_next_spin) >= 0) {
            s_notch = (s_notch + 1) % SPIN_NOTCHES;
            s_next_spin = now + SPIN_STEP_MS;
        }
        if ((int32_t)(now - s_next_look) >= 0) {
            static const int8_t path[4] = { 0, 1, 0, -1 };
            static int step;
            step = (step + 1) & 3;
            s_look = path[step];
            s_next_look = now + LOOK_STEP_MS;
        }
        scale = 1.0f;
        break;
    case SPARK_IDLE:
        if ((int32_t)(now - s_next_breathe) >= 0) {
            s_breathe_out = !s_breathe_out;
            s_next_breathe = now + BREATHE_MS;
        }
        s_look = 0;
        scale = s_breathe_out ? 0.92f : 0.86f;
        break;
    default:
        s_look = 0;
        scale = 0.66f;
        shut = true;
        break;
    }

    if (s_mode != SPARK_SLEEP && (int32_t)(now - s_next_blink) >= 0) {
        s_blink_until = now + BLINK_MS;
        s_next_blink = now + 3000 + (uint32_t)(rand() % 4000);
    }
    if ((int32_t)(s_blink_until - now) > 0) shut = true;

    lv_obj_set_y(s_canvas, s_base_y - ((int32_t)(s_hop_until - now) > 0 ? CELL : 0));

    lv_color_t col = s_mode == SPARK_SLEEP ? COLOR_SLEEP : COLOR_CLAUDE;
    rasterise(scale, shut);
    if (memcmp(s_cells, s_prev_cells, sizeof(s_cells)) != 0 || !lv_color_eq(col, s_prev_color)) {
        memcpy(s_prev_cells, s_cells, sizeof(s_cells));
        s_prev_color = col;
        paint(col);
    }
}

lv_obj_t *spark_create(lv_obj_t *parent, int radius)
{
    (void)radius;  /* fixed sprite size */
    COLOR_CLAUDE = lv_color_hex(0xD97757);
    COLOR_SLEEP  = lv_color_hex(0x5A5550);
    COLOR_EYE    = lv_color_hex(0x1A1A1A);
    COLOR_BG     = lv_color_hex(0x141413);
    srand(lv_tick_get() ^ 0x5eed);

    s_canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(s_canvas, s_buf, SIZE, SIZE, LV_COLOR_FORMAT_RGB565);
    lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);

    uint32_t now = lv_tick_get();
    s_next_blink = now + 2000;
    s_prev_color = lv_color_hex(0x000000);
    memset(s_prev_cells, 0xff, sizeof(s_prev_cells));
    lv_timer_create(tick_cb, TICK_MS, NULL);
    return s_canvas;
}

void spark_set_base_y(int y)
{
    s_base_y = y;
    lv_obj_set_y(s_canvas, y);
}

void spark_set_mode(spark_mode_t mode)
{
    s_mode = mode;
}

void spark_hop(void)
{
    s_hop_until = lv_tick_get() + HOP_MS;
}
