#pragma once

#include "lvgl.h"

/* The little Claude: an 8-bit orange starburst with a face. */

typedef enum {
    SPARK_SLEEP,     /* Mac not connected: grey, shrunk, eyes shut */
    SPARK_IDLE,      /* sessions exist, none working: two-frame breathe, blinks */
    SPARK_WORKING,   /* at least one session working: ticks round, glances */
} spark_mode_t;

/* Creates the 100x100 sprite; position it horizontally with lv_obj_align and
   vertically with spark_set_base_y (the hop moves it relative to that). */
lv_obj_t *spark_create(lv_obj_t *parent, int radius);
void spark_set_base_y(int y);
void spark_set_mode(spark_mode_t mode);
/* Little hop, e.g. when a session finishes. */
void spark_hop(void);
