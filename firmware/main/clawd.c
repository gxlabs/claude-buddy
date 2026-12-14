#include "clawd.h"
#include "clawd_art.h"

#include <stdlib.h>
#include <string.h>

/* Turns the agent list into a clawd_scene_t ten times a second and repaints
   the canvas only when the scene actually changed. No easing anywhere: every
   movement is a discrete step on a slow clock. */

#define TICK_MS         100
#define WALK_STEP_MS    300              /* working: legs and arms */
#define LOOK_STEP_MS    1600             /* working: eyes glance */
#define BLINK_MS        150
#define HOP_MS          300
#define HOP_PX          4

#define MAX_AGENTS      (CLAWD_MAX_BIG + CLAWD_MAX_MINI)

static lv_obj_t *s_canvas;
static uint16_t s_buf[CLAWD_SCENE_W * CLAWD_SCENE_H] __attribute__((aligned(4)));
static clawd_palette_t s_pal;
static clawd_scene_t s_prev;
static int s_base_y;

static bool s_asleep = true;
static bool s_working[MAX_AGENTS], s_loop[MAX_AGENTS];
static int s_count, s_selected;

static uint32_t s_next_blink, s_blink_until, s_hop_until;
static int s_blinker;                      /* which actor blinks this time */

static clawd_pose_t working_pose(uint32_t now, int i)
{
    static const uint8_t arms[4] = { CLAWD_ARMS_LEVEL, CLAWD_ARMS_LEFT_UP, CLAWD_ARMS_LEVEL, CLAWD_ARMS_RIGHT_UP };
    static const int8_t looks[4] = { 0, 1, 0, -1 };
    /* Offset each one by its index so a crowd doesn't move in unison. */
    uint32_t step = now / WALK_STEP_MS + (uint32_t)i;
    return (clawd_pose_t){
        .arms = arms[step & 3],
        .legs = (step & 1) ? CLAWD_LEGS_WALK_A : CLAWD_LEGS_WALK_B,
        .look = looks[(now / LOOK_STEP_MS + (uint32_t)i) & 3],
    };
}

static void build_scene(clawd_scene_t *sc, uint32_t now)
{
    memset(sc, 0, sizeof(*sc));
    sc->marked_big = sc->marked_mini = -1;

    if (s_asleep) {
        sc->n_big = 1;
        sc->big[0] = (clawd_actor_t){ .pose = { .legs = CLAWD_LEGS_TUCKED, .shut = 1 }, .tone = CLAWD_TONE_ASLEEP };
        return;
    }

    int n_working = 0;
    for (int i = 0; i < s_count; i++) n_working += s_working[i];

    for (int i = 0; i < s_count; i++) {
        if (s_working[i]) {
            if (sc->n_big >= CLAWD_MAX_BIG) continue;
            if (i == s_selected && s_count > 1) sc->marked_big = sc->n_big;
            sc->big[sc->n_big] = (clawd_actor_t){ .pose = working_pose(now, sc->n_big), .tone = CLAWD_TONE_ACTIVE,
                                                 .loop = s_loop[i] };
            sc->n_big++;
        } else if (s_count > 1) {
            if (sc->n_mini >= CLAWD_MAX_MINI) continue;
            bool sel = i == s_selected;
            if (sel) sc->marked_mini = sc->n_mini;
            sc->mini[sc->n_mini++].tone = sel ? CLAWD_TONE_ACTIVE : CLAWD_TONE_MUTED;
        }
    }

    /* Nobody working: one Clawd stands in, idle (for the selected agent, or
       for no agents at all). */
    if (n_working == 0) sc->n_big = 1;

    int actors = sc->n_big + sc->n_mini;
    if ((int32_t)(now - s_next_blink) >= 0) {
        s_blinker = rand() % actors;
        s_blink_until = now + BLINK_MS;
        s_next_blink = now + 2000 + (uint32_t)(rand() % 3000);
    }
    if ((int32_t)(s_blink_until - now) > 0 && s_blinker < actors) {
        clawd_actor_t *a = s_blinker < sc->n_big ? &sc->big[s_blinker] : &sc->mini[s_blinker - sc->n_big];
        a->pose.shut = 1;
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get();

    lv_obj_set_y(s_canvas, s_base_y - ((int32_t)(s_hop_until - now) > 0 ? HOP_PX : 0));

    clawd_scene_t sc;
    build_scene(&sc, now);
    if (memcmp(&sc, &s_prev, sizeof(sc)) != 0) {
        s_prev = sc;
        clawd_scene_draw(s_buf, CLAWD_SCENE_W, CLAWD_SCENE_H, &sc, &s_pal);
        lv_obj_invalidate(s_canvas);
    }
}

lv_obj_t *clawd_create(lv_obj_t *parent)
{
    s_pal = (clawd_palette_t){
        .bg     = lv_color_to_u16(lv_color_hex(0x141413)),
        .eye    = lv_color_to_u16(lv_color_hex(0x141413)),
        .marker = lv_color_to_u16(lv_color_hex(0xF0EEE6)),
        .tone = {
            [CLAWD_TONE_ACTIVE] = lv_color_to_u16(lv_color_hex(0xD97757)),
            [CLAWD_TONE_MUTED]  = lv_color_to_u16(lv_color_hex(0x7D5346)),
            [CLAWD_TONE_ASLEEP] = lv_color_to_u16(lv_color_hex(0x5A5550)),
        },
    };
    srand(lv_tick_get() ^ 0x5eed);

    s_canvas = lv_canvas_create(parent);
    lv_canvas_set_buffer(s_canvas, s_buf, CLAWD_SCENE_W, CLAWD_SCENE_H, LV_COLOR_FORMAT_RGB565);
    lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);

    s_next_blink = lv_tick_get() + 2000;
    memset(&s_prev, 0xff, sizeof(s_prev));     /* force the first paint */
    tick_cb(NULL);
    lv_timer_create(tick_cb, TICK_MS, NULL);
    return s_canvas;
}

void clawd_set_base_y(int y)
{
    s_base_y = y;
    lv_obj_set_y(s_canvas, y);
}

void clawd_set_asleep(void)
{
    s_asleep = true;
}

void clawd_set_agents(const bool *working, const bool *loop, int count, int selected)
{
    if (count > MAX_AGENTS) count = MAX_AGENTS;
    s_asleep = false;
    s_count = count;
    s_selected = selected;
    for (int i = 0; i < count; i++) {
        s_working[i] = working[i];
        s_loop[i] = loop[i];
    }
}

void clawd_hop(void)
{
    s_hop_until = lv_tick_get() + HOP_MS;
}
