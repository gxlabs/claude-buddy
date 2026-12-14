#pragma once

#include <stdbool.h>
#include "lvgl.h"
#include "clawd_art.h"

/* The Clawd scene: the Claude Code mascot, one per agent. A single working
   agent gets a whole animated scene; several share the screen. See
   clawd_art.h for the drawing and clawd_sprites.h for the art. */

#define CLAWD_SCENE_W 196
#define CLAWD_SCENE_H 110

/* Creates the scene canvas; position it horizontally with lv_obj_align and
   vertically with clawd_set_base_y (the hop moves it relative to that). */
lv_obj_t *clawd_create(lv_obj_t *parent);
void clawd_set_base_y(int y);

/* Mac not connected: one grey Clawd, sat down with its eyes shut. */
void clawd_set_asleep(void);

/* working[i] says whether agent i is working, loop[i] whether it runs a
   /loop (it gets a circular arrow) and act[i] (clawd_act_t) what it is shown
   doing when it has the screen to itself; `selected` gets the marker.
   count == 0 shows a single Clawd, juggling. */
void clawd_set_agents(const bool *working, const bool *loop, const uint8_t *act, int count, int selected);

/* Little hop, e.g. when an agent finishes. */
void clawd_hop(void);
