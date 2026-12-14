#pragma once

#include <stdint.h>
#include <stdbool.h>

/* Draws Clawd, the Claude Code mascot, into an RGB565 buffer. Pure C with no
   LVGL in it, so it also compiles on a Mac for previews. The art itself is in
   clawd_sprites.c.

   One working agent on its own gets a whole scene: Clawd cooking, building or
   posting a letter, by what the agent is doing. With nothing working, Clawd
   juggles. Several agents share the screen as plain Clawds, as large as fits,
   and idle ones line up as a strip of small ones along the bottom. One of
   them can carry the selection marker, and one running a /loop carries a
   circular arrow. */

#define CLAWD_MAX_BIG   12
#define CLAWD_MAX_MINI  8

typedef enum { CLAWD_TONE_ACTIVE, CLAWD_TONE_MUTED, CLAWD_TONE_ASLEEP, CLAWD_TONE__COUNT } clawd_tone_t;

/* What a working Clawd is shown doing when it has the screen to itself. */
typedef enum { CLAWD_ACT_COOK, CLAWD_ACT_BUILD, CLAWD_ACT_SEND, CLAWD_ACT__COUNT } clawd_act_t;

typedef struct {
    uint8_t tone;                      /* clawd_tone_t */
    uint8_t loop;                      /* big only: carries the circular arrow */
    uint8_t act;                       /* big only: clawd_act_t */
} clawd_actor_t;

typedef struct {
    uint8_t n_big, n_mini;
    int8_t marked_big, marked_mini;    /* index carrying the marker, or -1 */
    uint8_t relaxing;                  /* nothing working: the one big Clawd juggles */
    uint32_t step;                     /* animation step, from clawd_scene_step */
    clawd_actor_t big[CLAWD_MAX_BIG];
    clawd_actor_t mini[CLAWD_MAX_MINI];
} clawd_scene_t;

typedef struct {
    uint16_t bg, marker;
} clawd_palette_t;

/* The animation step for `scene` at `now_ms`. It changes exactly when the
   drawing would, so a scene with the same step needs no repaint. */
uint32_t clawd_scene_step(const clawd_scene_t *scene, uint32_t now_ms);

/* Clears the buffer and draws the scene. */
void clawd_scene_draw(uint16_t *buf, int buf_w, int buf_h, const clawd_scene_t *scene,
                      const clawd_palette_t *pal);
