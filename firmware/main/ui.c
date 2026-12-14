#include "ui.h"
#include "clawd.h"
#include "display.h"
#include "link.h"

#include <stdio.h>
#include <string.h>
#include "esp_lvgl_port.h"
#include "esp_log.h"

/* 240x240 round panel.

        "2 working"          headline
       (Clawd) (Clawd)       one Clawd per agent; one alone gets a whole scene
     Fix login redirect      selected agent, up to two lines
       Editing · 2m          what it's doing

   Swipe left or right to step through the agents; a tap also moves to the
   next. Left alone, the selection rotates through whoever is working.

   The headline and status words are fixed and were measured against the
   fonts (see README). The name comes from the Mac, wraps at word boundaries
   and is clipped to two lines; it never scrolls or ellipsizes.

   Plugged into a computer that sends nothing, the scene and agent line give
   way to a QR code for the install instructions. */

static const char *TAG = "ui";

LV_FONT_DECLARE(montserrat_ext_12);
LV_FONT_DECLARE(montserrat_ext_14);
LV_FONT_DECLARE(montserrat_ext_16);
LV_FONT_DECLARE(montserrat_ext_20);

#define COLOR_BG        lv_color_hex(0x141413)
#define COLOR_CLAUDE    lv_color_hex(0xD97757)
#define COLOR_TEXT      lv_color_hex(0xF0EEE6)
#define COLOR_MUTED     lv_color_hex(0x8F8B84)

#define ROTATE_MS        5000
#define ROTATE_HOLD_MS    30000              /* no auto-rotate this long after a touch */
#define DISCONNECT_MS    6000
#define DIM_IDLE_MS      (10 * 60 * 1000)   /* nothing working this long -> dim */
#define BL_FULL          255
#define BL_DIM           30
#define BL_ASLEEP        8

/* A computer on the port but no frames for this long: nothing is feeding us,
   so offer the install instructions. Long enough to ride out the feeder
   restarting or the Mac waking up. */
#define SETUP_AFTER_MS   15000
#define SETUP_BRIGHT_MS  (2 * 60 * 1000)    /* then the QR dims, until a touch */
#define SETUP_URL        "https://github.com/gxlabs/claude-buddy#mac-side"
#define SETUP_QR_PX      132                /* version 4, 33 modules of 4 px */

static lv_obj_t *s_headline;
static lv_obj_t *s_name;
static lv_obj_t *s_activity;
static lv_obj_t *s_clawd;
static lv_obj_t *s_text;
static lv_obj_t *s_setup;            /* the QR card */
static lv_obj_t *s_setup_note;

static buddy_state_t s_state;
static int s_sel;
static uint32_t s_next_rotate_ms;
static uint32_t s_last_frame_ms;     /* 0 = never connected */
static uint32_t s_last_busy_ms;      /* last time anything was working / touched */
static bool s_connected;
static int s_prev_working = -1;
static uint8_t s_bl = BL_FULL;
static bool s_want_setup;
static uint32_t s_host_since_ms;     /* when a USB host last appeared */
static bool s_host;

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

/* An empty name gives up its line, so the status sits centred on its own. */
static void set_name(const char *name)
{
    lv_label_set_text(s_name, name);
    if (name[0]) lv_obj_remove_flag(s_name, LV_OBJ_FLAG_HIDDEN);
    else         lv_obj_add_flag(s_name, LV_OBJ_FLAG_HIDDEN);
}

/* What Clawd is shown doing for each kind of work: building for changes to
   the project, posting a letter for words going out, cooking otherwise. */
static uint8_t kind_act(uint8_t kind)
{
    switch (kind) {
    case KIND_EDITING: case KIND_RUNNING:      return CLAWD_ACT_BUILD;
    case KIND_WRITING: case KIND_DELEGATING:   return CLAWD_ACT_SEND;
    default:                                   return CLAWD_ACT_COOK;
    }
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void render(void)
{
    bool setup = !s_connected && s_want_setup;
    set_hidden(s_setup, !setup);
    set_hidden(s_setup_note, !setup);
    set_hidden(s_clawd, setup);
    set_hidden(s_text, setup);
    if (setup) {
        lv_label_set_text(s_headline, "set me up");
        lv_obj_set_style_text_color(s_headline, COLOR_CLAUDE, 0);
        return;
    }

    if (!s_connected) {
        clawd_set_asleep();
        lv_label_set_text(s_headline, "zzz");
        lv_obj_set_style_text_color(s_headline, COLOR_MUTED, 0);
        set_name("");
        lv_label_set_text(s_activity, s_last_frame_ms ? "Mac went quiet" : "Waiting for Mac");
        return;
    }

    if (s_sel >= s_state.count) s_sel = 0;
    int working = 0;
    bool is_working[BUDDY_MAX_SESSIONS], is_loop[BUDDY_MAX_SESSIONS];
    uint8_t act[BUDDY_MAX_SESSIONS];
    for (int i = 0; i < s_state.count; i++) {
        is_working[i] = buddy_working(&s_state.s[i]);
        working += is_working[i];
        is_loop[i] = s_state.s[i].loop;
        act[i] = kind_act(s_state.s[i].kind);
    }
    clawd_set_agents(is_working, is_loop, act, s_state.count, s_sel);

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

    if (s_state.count == 0) {
        set_name("");
        lv_label_set_text(s_activity, "Nothing running");
        return;
    }

    const buddy_session_t *cur = &s_state.s[s_sel];
    set_name(cur->name);
    lv_obj_set_style_text_color(s_name, buddy_working(cur) ? COLOR_TEXT : COLOR_MUTED, 0);

    char dur[8];
    fmt_dur(dur, sizeof(dur), cur->secs);
    lv_label_set_text_fmt(s_activity, "%s \u00b7 %s",
                          KIND_WORDS[cur->kind < KIND__COUNT ? cur->kind : KIND_WORKING], dur);
}

/* ── Selection ───────────────────────────────────────────────── */

static void select_step(int dir)
{
    if (s_state.count < 2) return;
    s_sel = (s_sel + dir + s_state.count) % s_state.count;
    render();
}

/* Auto-rotate: the next working agent, or just the next one if all are idle. */
static void select_next_auto(void)
{
    for (int n = 1; n <= s_state.count; n++) {
        int i = (s_sel + n) % s_state.count;
        if (buddy_working(&s_state.s[i])) {
            if (i != s_sel) { s_sel = i; render(); }
            return;
        }
    }
    select_step(1);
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

    bool host = link_host_present();
    if (host != s_host) {
        s_host = host;
        s_host_since_ms = now;
    }
    uint32_t quiet_since = s_last_frame_ms > s_host_since_ms ? s_last_frame_ms : s_host_since_ms;
    bool want_setup = !alive && host && now - quiet_since > SETUP_AFTER_MS;
    if (want_setup != s_want_setup) {
        s_want_setup = want_setup;
        s_last_busy_ms = now;
        ESP_LOGI(TAG, "setup QR %s", want_setup ? "shown" : "hidden");
        render();
    }

    if (s_connected && s_state.count > 1 && (int32_t)(now - s_next_rotate_ms) >= 0) {
        s_next_rotate_ms = now + ROTATE_MS;
        select_next_auto();
    }

    /* Backlight: bright while anything works, dim after a long quiet spell,
       nearly off when the Mac is gone. The QR stays bright long enough to
       scan. */
    if (s_want_setup) {
        set_backlight(now - s_last_busy_ms > SETUP_BRIGHT_MS ? BL_DIM : BL_FULL);
    } else if (!s_connected) {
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
    s_next_rotate_ms = now_ms() + ROTATE_HOLD_MS;
    select_step(1);
}

/* Swipe left for the next agent, right for the previous one. */
static void screen_gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) return;
    lv_indev_wait_release(indev);      /* so the swipe doesn't also count as a tap */
    s_next_rotate_ms = now_ms() + ROTATE_HOLD_MS;
    select_step(dir == LV_DIR_LEFT ? 1 : -1);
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

    /* Keep the same agent selected across updates if it's still there. */
    int prev_sel = s_sel;
    char sel_id[sizeof(st->s[0].id)] = "";
    if (s_sel < s_state.count) strcpy(sel_id, s_state.s[s_sel].id);

    s_state = *st;
    s_last_frame_ms = now_ms();

    int working = 0;
    for (int i = 0; i < st->count; i++) working += buddy_working(&st->s[i]);
    if (working) s_last_busy_ms = s_last_frame_ms;
    if (s_prev_working > 0 && working < s_prev_working) clawd_hop();  /* someone finished */
    s_prev_working = working;

    if (sel_id[0]) {
        s_sel = 0;
        for (int i = 0; i < st->count; i++) {
            if (strcmp(st->s[i].id, sel_id) == 0) { s_sel = i; break; }
        }
    } else {
        s_sel = prev_sel < st->count ? prev_sel : 0;   /* no ids: hold the position */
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
    lv_obj_add_event_cb(scr, screen_gesture_cb, LV_EVENT_GESTURE, NULL);

    /* Widths are the measured worst cases plus margin: headline "no sessions"
       116px @20, activity "Delegating · 59m" about 123px @14. The headline
       sits as high as the round edge lets its worst case go. */
    s_headline = make_label(scr, &montserrat_ext_20, COLOR_MUTED, 150, 14, LV_LABEL_LONG_CLIP);

    s_clawd = clawd_create(scr);
    lv_obj_align(s_clawd, LV_ALIGN_TOP_MID, 0, 0);
    clawd_set_base_y(40);

    /* Name (one or two lines) and status, centred together in the space
       below the scene. The name wraps on words and anything past two lines
       is clipped away whole. */
    lv_obj_t *text = s_text = lv_obj_create(scr);
    lv_obj_remove_style_all(text);
    lv_obj_set_size(text, 184, 63);
    lv_obj_align(text, LV_ALIGN_TOP_MID, 0, 150);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(text, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(text, 0, 0);
    lv_obj_remove_flag(text, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_name = make_label(text, &montserrat_ext_16, COLOR_TEXT, 184, 0, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(s_name, 0, 0);
    lv_obj_set_style_max_height(s_name, 2 * lv_font_get_line_height(&montserrat_ext_16), 0);
    s_activity = make_label(text, &montserrat_ext_14, COLOR_MUTED, 150, 0, LV_LABEL_LONG_CLIP);

    /* The QR on a light card, which is also its quiet zone, and a note under
       it ("Scan to install", 99px @14). Hidden until render() wants them. */
    s_setup = lv_obj_create(scr);
    lv_obj_remove_style_all(s_setup);
    lv_obj_set_size(s_setup, SETUP_QR_PX + 16, SETUP_QR_PX + 16);
    lv_obj_align(s_setup, LV_ALIGN_TOP_MID, 0, 44);
    lv_obj_set_style_bg_color(s_setup, COLOR_TEXT, 0);
    lv_obj_set_style_bg_opa(s_setup, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_setup, 10, 0);
    lv_obj_remove_flag(s_setup, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *qr = lv_qrcode_create(s_setup);
    lv_qrcode_set_size(qr, SETUP_QR_PX);
    lv_qrcode_set_dark_color(qr, COLOR_BG);
    lv_qrcode_set_light_color(qr, COLOR_TEXT);
    lv_qrcode_update(qr, SETUP_URL, strlen(SETUP_URL));
    lv_obj_center(qr);

    s_setup_note = make_label(scr, &montserrat_ext_14, COLOR_MUTED, 150, 193, LV_LABEL_LONG_CLIP);
    lv_label_set_text(s_setup_note, "Scan to install");

    render();
    lv_timer_create(tick_cb, 250, NULL);
    lvgl_port_unlock();
}
