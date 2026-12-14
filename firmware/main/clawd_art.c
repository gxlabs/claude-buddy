#include "clawd_art.h"
#include "clawd_sprites.h"

#include <math.h>

/* ── Pixels ──────────────────────────────────────────────────── */

static void fill(uint16_t *buf, int buf_w, int buf_h, int x, int y, int w, int h, uint16_t color)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > buf_w ? buf_w : x + w, y1 = y + h > buf_h ? buf_h : y + h;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = &buf[py * buf_w];
        for (int px = x0; px < x1; px++) row[px] = color;
    }
}

static uint16_t blend(uint16_t dst, uint16_t src, uint32_t a)
{
    uint32_t dr = dst >> 11, dg = (dst >> 5) & 0x3F, db = dst & 0x1F;
    uint32_t sr = src >> 11, sg = (src >> 5) & 0x3F, sb = src & 0x1F;
    uint32_t r = (dr * (255 - a) + sr * a + 127) / 255;
    uint32_t g = (dg * (255 - a) + sg * a + 127) / 255;
    uint32_t b = (db * (255 - a) + sb * a + 127) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* A dim grey of the same lightness, for the Clawd that is asleep. */
static uint16_t grey(uint16_t c)
{
    uint32_t r = (c >> 11) << 3, g = ((c >> 5) & 0x3F) << 2, b = (c & 0x1F) << 3;
    uint32_t l = (r * 77 + g * 150 + b * 29) >> 8;
    l = l * 3 / 5;
    return (uint16_t)(((l >> 3) << 11) | ((l >> 2) << 5) | (l >> 3));
}

static void blit(uint16_t *buf, int buf_w, int buf_h, const clawd_sprite_t *s, int x, int y, uint8_t tone)
{
    int x0 = x < 0 ? -x : 0, y0 = y < 0 ? -y : 0;
    int x1 = x + s->w > buf_w ? buf_w - x : s->w, y1 = y + s->h > buf_h ? buf_h - y : s->h;
    for (int sy = y0; sy < y1; sy++) {
        const uint16_t *rgb = &s->rgb[sy * s->w];
        const uint8_t *al = &s->a[sy * s->w];
        uint16_t *row = &buf[(y + sy) * buf_w + x];
        for (int sx = x0; sx < x1; sx++) {
            uint32_t a = al[sx];
            if (!a) continue;
            uint16_t c = rgb[sx];
            if (tone == CLAWD_TONE_ASLEEP) c = grey(c);
            else if (tone == CLAWD_TONE_MUTED) a = a * 9 / 20;
            row[sx] = a == 255 ? c : blend(row[sx], c, a);
        }
    }
}

/* Anti-aliased filled circle; centre and radius in 1/16 px. */
static void disc(uint16_t *buf, int buf_w, int buf_h, int ox, int oy, const clawd_disc_t *d)
{
    float cx = ox + d->x / 16.0f, cy = oy + d->y / 16.0f, r = d->r / 16.0f;
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > buf_w - 1) x1 = buf_w - 1;
    if (y1 > buf_h - 1) y1 = buf_h - 1;
    for (int py = y0; py <= y1; py++) {
        for (int px = x0; px <= x1; px++) {
            float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            float cover = r + 0.5f - sqrtf(dx * dx + dy * dy);
            if (cover <= 0) continue;
            uint16_t *p = &buf[py * buf_w + px];
            *p = cover >= 1 ? d->color : blend(*p, d->color, (uint32_t)(cover * 255));
        }
    }
}

/* Circular arrow, 7x7, bit n = column n; `u` screen pixels per bit. */
static const uint8_t LOOP_ROWS[7] = { 0x5C, 0x62, 0x71, 0x01, 0x41, 0x22, 0x1C };

static void draw_loop(uint16_t *buf, int buf_w, int buf_h, int x, int y, int u, uint16_t color)
{
    for (int r = 0; r < 7; r++) {
        for (int c = 0; c < 7; c++) {
            if (LOOP_ROWS[r] & (1u << c)) fill(buf, buf_w, buf_h, x + c * u, y + r * u, u, u, color);
        }
    }
}

/* ── Scene layout ────────────────────────────────────────────── */

#define MINI_SIZE     (CLAWD_PET_SIZES - 1)
#define MINI_GAP      3
#define BIG_SIZES     (CLAWD_PET_SIZES - 1)
#define MINI_STRIP_H  (clawd_pets[MINI_SIZE].h + 6)   /* mini + marker + padding */

/* Per size: the gap to the next Clawd, the room below for the marker, and
   the scale of the loop arrow. */
static const uint8_t GAP_X[CLAWD_PET_SIZES]  = { 10, 8, 6, 4, MINI_GAP };
static const uint8_t ROOM_Y[CLAWD_PET_SIZES] = { 8, 7, 5, 4, 4 };
static const uint8_t LOOP_U[CLAWD_PET_SIZES] = { 2, 1, 1, 1, 1 };

static bool solo(const clawd_scene_t *scene)
{
    return scene->n_big == 1 && scene->n_mini == 0 && scene->big[0].tone == CLAWD_TONE_ACTIVE;
}

static const clawd_scene_def_t *solo_def(const clawd_scene_t *scene)
{
    static const uint8_t by_act[CLAWD_ACT__COUNT] = {
        [CLAWD_ACT_COOK] = CLAWD_SCENE_COOK, [CLAWD_ACT_BUILD] = CLAWD_SCENE_BUILD,
        [CLAWD_ACT_SEND] = CLAWD_SCENE_SEND,
    };
    if (scene->relaxing) return &clawd_scenes[CLAWD_SCENE_RELAX];
    uint8_t act = scene->big[0].act;
    return &clawd_scenes[by_act[act < CLAWD_ACT__COUNT ? act : CLAWD_ACT_COOK]];
}

uint32_t clawd_scene_step(const clawd_scene_t *scene, uint32_t now_ms)
{
    if (scene->n_big == 1 && scene->big[0].tone == CLAWD_TONE_ASLEEP) return 0;
    return now_ms / (solo(scene) ? solo_def(scene)->step_ms : CLAWD_PET_STEP_MS);
}

static void draw_solo(uint16_t *buf, int buf_w, int buf_h, const clawd_scene_t *scene, const clawd_palette_t *pal)
{
    const clawd_scene_def_t *def = solo_def(scene);
    const clawd_step_t *st = &def->steps[scene->step % def->n_steps];
    int ox = (buf_w - def->w) / 2, oy = (buf_h - def->h) / 2;

    blit(buf, buf_w, buf_h, &def->bodies[st->body], ox + st->bx, oy + st->by, CLAWD_TONE_ACTIVE);
    if (st->prop >= 0) blit(buf, buf_w, buf_h, &def->props[st->prop], ox + st->px, oy + st->py, CLAWD_TONE_ACTIVE);
    if (def->discs) {
        const clawd_disc_t *d = &def->discs[(scene->step % def->n_steps) * def->discs_per_step];
        for (int i = 0; i < def->discs_per_step; i++) disc(buf, buf_w, buf_h, ox, oy, &d[i]);
    }
    /* Props are on Clawd's right in every scene, so the arrow goes left. */
    if (scene->big[0].loop) {
        int x = ox + def->body_x - 7 * 2 - 6;
        draw_loop(buf, buf_w, buf_h, x < 0 ? 0 : x, oy + def->body_y, 2, pal->marker);
    }
}

static void draw_pet(uint16_t *buf, int buf_w, int buf_h, int size, int x, int y, const clawd_actor_t *a,
                     uint32_t step, int index, bool marked, const clawd_palette_t *pal)
{
    const clawd_pet_t *pet = &clawd_pets[size];
    /* Offset each one by its index so a crowd doesn't move in unison. */
    uint32_t t = step + (uint32_t)index * 5;
    int frame = a->tone == CLAWD_TONE_ASLEEP ? clawd_pet_shut : clawd_pet_loop[t % CLAWD_PET_STEPS];
    int bob = a->tone == CLAWD_TONE_ACTIVE && ((t / 3) & 1) ? -1 : 0;    /* working: a little bounce */

    blit(buf, buf_w, buf_h, &pet->frames[frame], x, y + bob, a->tone);
    /* The sprite's top corners are empty (the arms sit lower), so the arrow
       fits in the right one. */
    if (a->loop) draw_loop(buf, buf_w, buf_h, x + pet->w - 7 * LOOP_U[size], y, LOOP_U[size], pal->marker);
    if (marked) {
        int bar = size == 0 ? 2 : 1;
        fill(buf, buf_w, buf_h, x + pet->w / 4, y + pet->h + 2, pet->w / 2, bar, pal->marker);
    }
}

void clawd_scene_draw(uint16_t *buf, int buf_w, int buf_h, const clawd_scene_t *scene,
                      const clawd_palette_t *pal)
{
    fill(buf, buf_w, buf_h, 0, 0, buf_w, buf_h, pal->bg);

    if (solo(scene)) {
        draw_solo(buf, buf_w, buf_h, scene, pal);
        return;
    }

    int n_mini = scene->n_mini > CLAWD_MAX_MINI ? CLAWD_MAX_MINI : scene->n_mini;
    int n_big = scene->n_big > CLAWD_MAX_BIG ? CLAWD_MAX_BIG : scene->n_big;
    int big_h = buf_h - (n_mini ? MINI_STRIP_H : 0);

    /* Largest size at which every big Clawd fits. */
    int size = BIG_SIZES - 1, cols = 1;
    for (int s = 0; s < BIG_SIZES; s++) {
        int c = (buf_w + GAP_X[s]) / (clawd_pets[s].w + GAP_X[s]);
        int r = big_h / (clawd_pets[s].h + ROOM_Y[s]);
        if (c * r >= n_big || s == BIG_SIZES - 1) { size = s; cols = c; break; }
    }
    const clawd_pet_t *pet = &clawd_pets[size];
    int slot_w = pet->w + GAP_X[size], slot_h = pet->h + ROOM_Y[size];
    if (cols > n_big && n_big > 0) cols = n_big;
    /* Spread over even rows rather than leaving one Clawd alone on the last. */
    int rows = cols ? (n_big + cols - 1) / cols : 0;
    if (rows > 1) cols = (n_big + rows - 1) / rows;

    int y = (big_h - rows * slot_h) / 2 + 1;
    for (int i = 0; i < n_big; i += cols) {
        int in_row = n_big - i < cols ? n_big - i : cols;
        int x = (buf_w - (in_row * slot_w - GAP_X[size])) / 2;
        for (int j = 0; j < in_row; j++, x += slot_w) {
            draw_pet(buf, buf_w, buf_h, size, x, y, &scene->big[i + j], scene->step, i + j,
                     scene->marked_big == i + j, pal);
        }
        y += slot_h;
    }

    const clawd_pet_t *mini = &clawd_pets[MINI_SIZE];
    int x = (buf_w - (n_mini * (mini->w + MINI_GAP) - MINI_GAP)) / 2;
    if (x < 0) x = 0;
    for (int i = 0; i < n_mini; i++, x += mini->w + MINI_GAP) {
        draw_pet(buf, buf_w, buf_h, MINI_SIZE, x, buf_h - MINI_STRIP_H + 1, &scene->mini[i], 0, 0,
                 scene->marked_mini == i, pal);
    }
}
