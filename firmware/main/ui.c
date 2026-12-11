#include "ui.h"
#include "spark.h"
#include "display.h"

#include <stdio.h>
#include <string.h>
#include "esp_lvgl_port.h"
#include "esp_log.h"

/* 240x240 round panel.

        "2 working"          headline
          (spark)            the little Claude
        zoey-baby            selected session
     Editing · 2m            what it's doing
         • • ○ •             one dot per session

   The selected session rotates every few seconds; a tap moves to the next.

   Every string here is fixed and was measured against the fonts (see
   README): nothing the Mac sends can make a line overflow. Labels clip as a
   last resort; they never scroll or ellipsize. */

static const char *TAG = "ui";

LV_FONT_DECLARE(montserrat_ext_16);
LV_FONT_DECLARE(montserrat_ext_20);

#define COLOR_BG        lv_color_hex(0x141413)
#define COLOR_CLAUDE    lv_color_hex(0xD97757)
#define COLOR_TEXT      lv_color_hex(0xF0EEE6)
#define COLOR_MUTED     lv_color_hex(0x8F8B84)
#define COLOR_DOT_IDLE  lv_color_hex(0x4A4743)

#define ROTATE_MS        5000
#define DISCONNECT_MS    6000
#define DIM_IDLE_MS      (10 * 60 * 1000)   /* nothing working this long -> dim */
#define BL_FULL          255
#define BL_DIM           30
#define BL_ASLEEP        8

static lv_obj_t *s_headline;
static lv_obj_t *s_name;
static lv_obj_t *s_activity;
static lv_obj_t *s_dots_row;
static lv_obj_t *s_dots[BUDDY_MAX_SESSIONS];

static buddy_state_t s_state;
static int s_sel;
static uint32_t s_last_rotate_ms;
static uint32_t s_last_frame_ms;     /* 0 = never connected */
static uint32_t s_last_busy_ms;      /* last time anything was working / touched */
static bool s_connected;
static int s_prev_working = -1;
static uint8_t s_bl = BL_FULL;

static uint32_t now_ms(void) { return lv_tick_get(); }

static const char *const KIND_WORDS[KIND__COUNT] = {
    [KIND_IDLE] = "Idle",           [KIND_WORKING] = "Working",
    [KIND_THINKING] = "Thinking",   [KIND_WRITING] = "Writing",
    [KIND_EDITING] = "Editing",     [KIND_READING] = "Reading",
    [KIND_RUNNING] = "Running",     [KIND_SEARCHING] = "Searching",
    [KIND_BROWSING] = "Browsing",   [KIND_DELEGATING] = "Delegating",
};

/* "45s" / "12m" / "5h" / "3d" / "9d+": never more than three characters. */
static void fmt_dur(char *out, size_t cap, uint32_t s)
{
    if (s < 60)            snprintf(out, cap, "%lus", (unsigned long)s);
    else if (s < 3600)     snprintf(out, cap, "%lum", (unsigned long)(s / 60));
    else if (s < 86400)    snprintf(out, cap, "%luh", (unsigned long)(s / 3600));
    else if (s < 10*86400) snprintf(out, cap, "%lud", (unsigned long)(s / 86400));
    else                   snprintf(out, cap, "9d+");
}

static void set_backlight(uint8_t v)
{
    if (v == s_bl) return;
    s_bl = v;
    display_set_backlight(v);
}

/* ── Rendering ───────────────────────────────────────────────── */

static void render(void)
{
    if (!s_connected) {
        spark_set_mode(SPARK_SLEEP);
        lv_label_set_text(s_headline, "zzz");
        lv_obj_set_style_text_color(s_headline, COLOR_MUTED, 0);
        lv_label_set_text(s_name, "");
        lv_label_set_text(s_activity, s_last_frame_ms ? "Mac went quiet" : "Waiting for Mac");
        lv_obj_add_flag(s_dots_row, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    int working = 0;
    for (int i = 0; i < s_state.count; i++) working += buddy_working(&s_state.s[i]);

    char head[32];
    if (s_state.count == 0) {
        snprintf(head, sizeof(head), "no sessions");
    } else if (working == 0) {
        snprintf(head, sizeof(head), s_state.count == 1 ? "idle" : "all %d idle", s_state.count);
    } else {
        snprintf(head, sizeof(head), "%d working", working);
    }
    lv_label_set_text(s_headline, head);
    lv_obj_set_style_text_color(s_headline, working ? COLOR_CLAUDE : COLOR_MUTED, 0);
    spark_set_mode(working ? SPARK_WORKING : SPARK_IDLE);

    if (s_state.count == 0) {
        lv_label_set_text(s_name, "");
        lv_label_set_text(s_activity, "Nothing running");
        lv_obj_add_flag(s_dots_row, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    if (s_sel >= s_state.count) s_sel = 0;
    const buddy_session_t *cur = &s_state.s[s_sel];
    lv_label_set_text(s_name, cur->name);
    lv_obj_set_style_text_color(s_name, buddy_working(cur) ? COLOR_TEXT : COLOR_MUTED, 0);

    char dur[8];
    fmt_dur(dur, sizeof(dur), cur->secs);
    lv_label_set_text_fmt(s_activity, "%s \u00b7 %s",
                          KIND_WORDS[cur->kind < KIND__COUNT ? cur->kind : KIND_WORKING], dur);

    if (s_state.count > 1) {
        lv_obj_remove_flag(s_dots_row, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < BUDDY_MAX_SESSIONS; i++) {
            lv_obj_t *d = s_dots[i];
            if (i >= s_state.count) {
                lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            lv_obj_remove_flag(d, LV_OBJ_FLAG_HIDDEN);
            int sz = (i == s_sel) ? 10 : 6;
            lv_obj_set_size(d, sz, sz);
            lv_obj_set_style_bg_color(d, buddy_working(&s_state.s[i]) ? COLOR_CLAUDE : COLOR_DOT_IDLE, 0);
            lv_obj_set_style_border_width(d, i == s_sel ? 2 : 0, 0);
        }
    } else {
        lv_obj_add_flag(s_dots_row, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ── Timers ──────────────────────────────────────────────────── */

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = now_ms();

    bool alive = s_last_frame_ms && (now - s_last_frame_ms) < DISCONNECT_MS;
    if (alive != s_connected) {
        s_connected = alive;
        s_last_busy_ms = now;
        ESP_LOGI(TAG, "%s", alive ? "connected" : "disconnected");
        render();
    }

    if (s_connected && s_state.count > 1 && now - s_last_rotate_ms >= ROTATE_MS) {
        s_last_rotate_ms = now;
        s_sel = (s_sel + 1) % s_state.count;
        render();
    }

    /* Backlight: bright while anything works, dim after a long quiet spell,
       nearly off when the Mac is gone. */
    if (!s_connected) {
        set_backlight(now - s_last_busy_ms > 60000 ? BL_ASLEEP : BL_DIM);
    } else if (now - s_last_busy_ms > DIM_IDLE_MS) {
        set_backlight(BL_DIM);
    } else {
        set_backlight(BL_FULL);
    }
}

static void screen_click_cb(lv_event_t *e)
{
    (void)e;
    if (s_state.count > 1) {
        s_sel = (s_sel + 1) % s_state.count;
        s_last_rotate_ms = now_ms();
        render();
    }
}

/* ── Public ──────────────────────────────────────────────────── */

bool ui_mark_activity(void)
{
    /* Runs inside the LVGL task (touch read callback), so no lock needed. */
    s_last_busy_ms = now_ms();
    if (s_bl != BL_FULL) {
        set_backlight(BL_FULL);
        return true;
    }
    return false;
}

void ui_set_state(const buddy_state_t *st)
{
    if (!lvgl_port_lock(100)) return;

    /* Keep the same session selected across updates if it's still there. */
    char sel_name[sizeof(st->s[0].name)] = "";
    if (s_sel < s_state.count) strcpy(sel_name, s_state.s[s_sel].name);

    s_state = *st;
    s_last_frame_ms = now_ms();

    int working = 0;
    for (int i = 0; i < st->count; i++) working += buddy_working(&st->s[i]);
    if (working) s_last_busy_ms = s_last_frame_ms;
    if (s_prev_working > 0 && working < s_prev_working) spark_hop();  /* someone finished */
    s_prev_working = working;

    s_sel = 0;
    for (int i = 0; i < st->count; i++) {
        if (strcmp(st->s[i].name, sel_name) == 0) { s_sel = i; break; }
    }

    if (!s_connected) {
        s_connected = true;
        s_last_busy_ms = s_last_frame_ms;
    }
    render();
    lvgl_port_unlock();
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int width, int y,
                            lv_label_long_mode_t mode)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, mode);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

void ui_init(void)
{
    if (!lvgl_port_lock(0)) return;

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr, screen_click_cb, LV_EVENT_CLICKED, NULL);

    /* Widths are the measured worst cases plus margin: headline "no sessions"
       116px @20, name 10 x W = 180px @16, activity "Delegating · 59m" 139px
       @16. */
    s_headline = make_label(scr, &montserrat_ext_20, COLOR_MUTED, 150, 22, LV_LABEL_LONG_CLIP);

    lv_obj_t *spark = spark_create(scr, 0);
    lv_obj_align(spark, LV_ALIGN_TOP_MID, 0, 0);
    spark_set_base_y(50);

    s_name     = make_label(scr, &montserrat_ext_16, COLOR_TEXT, 184, 152, LV_LABEL_LONG_CLIP);
    s_activity = make_label(scr, &montserrat_ext_16, COLOR_MUTED, 170, 176, LV_LABEL_LONG_CLIP);

    s_dots_row = lv_obj_create(scr);
    lv_obj_remove_style_all(s_dots_row);
    lv_obj_set_size(s_dots_row, 150, 14);
    lv_obj_align(s_dots_row, LV_ALIGN_TOP_MID, 0, 204);
    lv_obj_set_flex_flow(s_dots_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_dots_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_dots_row, 7, 0);
    lv_obj_remove_flag(s_dots_row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < BUDDY_MAX_SESSIONS; i++) {
        lv_obj_t *d = lv_obj_create(s_dots_row);
        lv_obj_remove_style_all(d);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(d, COLOR_TEXT, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        s_dots[i] = d;
    }

    render();
    lv_timer_create(tick_cb, 250, NULL);
    lvgl_port_unlock();
}
