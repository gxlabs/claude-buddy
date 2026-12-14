#pragma once

#include <stdint.h>
#include <stdbool.h>

/* Clawd, the Claude Code mascot, as pixel art. Pure C with no LVGL in it, so
   it also compiles on a Mac for previews.

   The terminal logo is three rows of quarter-block characters:

        ▐▛███▜▌
       ▝▜█████▛▘
         ▘▘ ▝▝

   Each character is 2x2 "pixels", and terminal cells are twice as tall as
   they are wide. Doubling every pixel row gives the same shape on square
   pixels: 18 wide by 10 tall. */

#define CLAWD_W 18
#define CLAWD_H 10

typedef enum { CLAWD_ARMS_LEVEL, CLAWD_ARMS_LEFT_UP, CLAWD_ARMS_RIGHT_UP } clawd_arms_t;
typedef enum { CLAWD_LEGS_STAND, CLAWD_LEGS_WALK_A, CLAWD_LEGS_WALK_B, CLAWD_LEGS_TUCKED } clawd_legs_t;

typedef struct {
    uint8_t arms;    /* clawd_arms_t */
    uint8_t legs;    /* clawd_legs_t; tucked = sitting on the ground */
    int8_t  look;    /* eyes shifted -1, 0 or +1 pixels */
    uint8_t shut;    /* eyes closed */
} clawd_pose_t;

/* Draws one Clawd with its top-left corner at (x, y), `cell` screen pixels per
   sprite pixel, into an RGB565 buffer. Clips to the buffer. */
void clawd_art_draw(uint16_t *buf, int buf_w, int buf_h, int x, int y, int cell,
                    const clawd_pose_t *pose, uint16_t body, uint16_t eye);

/* Clipped filled rectangle, for backgrounds and markers. */
void clawd_art_fill(uint16_t *buf, int buf_w, int buf_h, int x, int y, int w, int h, uint16_t color);

/* ── A whole scene: every agent at once ──────────────────────────
   Working agents are drawn big, as large as fits; idle ones line up as a
   strip of minis along the bottom. One of them can carry the selection
   marker. A big one running a /loop carries a circular arrow. */

#define CLAWD_MAX_BIG   12
#define CLAWD_MAX_MINI  8

typedef enum { CLAWD_TONE_ACTIVE, CLAWD_TONE_MUTED, CLAWD_TONE_ASLEEP, CLAWD_TONE__COUNT } clawd_tone_t;

typedef struct {
    clawd_pose_t pose;
    uint8_t tone;                      /* clawd_tone_t */
    uint8_t loop;                      /* big only: circular arrow at its shoulder */
} clawd_actor_t;

typedef struct {
    uint8_t n_big, n_mini;
    int8_t marked_big, marked_mini;    /* index carrying the marker, or -1 */
    clawd_actor_t big[CLAWD_MAX_BIG];
    clawd_actor_t mini[CLAWD_MAX_MINI];
} clawd_scene_t;

typedef struct {
    uint16_t bg, eye, marker;
    uint16_t tone[CLAWD_TONE__COUNT];
} clawd_palette_t;

/* Clears the buffer and draws the scene. */
void clawd_scene_draw(uint16_t *buf, int buf_w, int buf_h, const clawd_scene_t *scene,
                      const clawd_palette_t *pal);
