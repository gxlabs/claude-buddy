#pragma once

#include <stdbool.h>
#include "lvgl.h"

/* The Clawd scene: one pixel-art Claude Code mascot per agent. Working agents
   are big, orange and busy (legs scurrying, arms typing); idle ones wait in a
   strip of minis along the bottom. See clawd_art.h for the art itself. */

#define CLAWD_SCENE_W 180
#define CLAWD_SCENE_H 100

/* Creates the scene canvas; position it horizontally with lv_obj_align and
   vertically with clawd_set_base_y (the hop moves it relative to that). */
lv_obj_t *clawd_create(lv_obj_t *parent);
void clawd_set_base_y(int y);

/* Mac not connected: one grey Clawd, sat down with its eyes shut. */
void clawd_set_asleep(void);

/* working[i] says whether agent i is working and loop[i] whether it runs a
   /loop (it gets a circular arrow); `selected` gets the marker. count == 0
   shows a single idle Clawd. */
void clawd_set_agents(const bool *working, const bool *loop, int count, int selected);

/* Little hop, e.g. when an agent finishes. */
void clawd_hop(void);
