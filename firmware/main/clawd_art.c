#include "clawd_art.h"

/* Columns a..b inclusive as a row bitmask (bit n = column n). */
#define COLS(a, b)  (((1u << ((b) - (a) + 1)) - 1u) << (a))

#define BODY        COLS(3, 14)
#define ARM_LEFT    COLS(1, 2)
#define ARM_RIGHT   COLS(15, 16)
#define EYE_LEFT    5
#define EYE_RIGHT   12

static const uint8_t LEG_X[4] = { 4, 6, 11, 13 };

void clawd_art_fill(uint16_t *buf, int buf_w, int buf_h, int x, int y, int w, int h, uint16_t color)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > buf_w ? buf_w : x + w, y1 = y + h > buf_h ? buf_h : y + h;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = &buf[py * buf_w];
        for (int px = x0; px < x1; px++) row[px] = color;
    }
}

void clawd_art_draw(uint16_t *buf, int buf_w, int buf_h, int x, int y, int cell,
                    const clawd_pose_t *pose, uint16_t body, uint16_t eye)
{
    uint32_t solid[CLAWD_H] = { 0 }, eyes[CLAWD_H] = { 0 };
    bool tucked = pose->legs == CLAWD_LEGS_TUCKED;
    int top = tucked ? 2 : 0;            /* sitting: the body rests on the ground */

    for (int r = 0; r < 8; r++) solid[top + r] = BODY;

    int arm_l = top + 4 - (pose->arms == CLAWD_ARMS_LEFT_UP);
    int arm_r = top + 4 - (pose->arms == CLAWD_ARMS_RIGHT_UP);
    solid[arm_l] |= ARM_LEFT;   solid[arm_l + 1] |= ARM_LEFT;
    solid[arm_r] |= ARM_RIGHT;  solid[arm_r + 1] |= ARM_RIGHT;

    if (!tucked) {
        for (int i = 0; i < 4; i++) {
            /* Walking lifts alternate legs by one pixel. */
            bool lifted = (pose->legs == CLAWD_LEGS_WALK_A && (i & 1)) ||
                          (pose->legs == CLAWD_LEGS_WALK_B && !(i & 1));
            solid[8] |= 1u << LEG_X[i];
            if (!lifted) solid[9] |= 1u << LEG_X[i];
        }
    }

    uint32_t eye_bits = (1u << (EYE_LEFT + pose->look)) | (1u << (EYE_RIGHT + pose->look));
    if (!pose->shut) eyes[top + 2] = eye_bits;
    eyes[top + 3] = eye_bits;

    for (int r = 0; r < CLAWD_H; r++) {
        for (int c = 0; c < CLAWD_W; c++) {
            uint32_t bit = 1u << c;
            if (!(solid[r] & bit)) continue;
            clawd_art_fill(buf, buf_w, buf_h, x + c * cell, y + r * cell, cell, cell,
                           (eyes[r] & bit) ? eye : body);
        }
    }
}

/* ── Scene layout ────────────────────────────────────────────── */

#define MINI_GAP      4
#define MINI_STRIP_H  18     /* mini (10) + gap + marker + padding */

/* Each big Clawd gets a slot: the sprite, a gap of two sprite pixels to its
   neighbour, and two sprite pixels below for the marker. */
static int slot_w(int cell) { return (CLAWD_W + 2) * cell; }
static int slot_h(int cell) { return (CLAWD_H + 2) * cell; }

/* Circular arrow, 7x7, bit n = column n. */
static const uint8_t LOOP_ROWS[7] = { 0x5C, 0x62, 0x71, 0x01, 0x41, 0x22, 0x1C };

/* Drawn over the top right corner of a big Clawd, one sprite pixel above it,
   on a patch of background so it stays clear of the body. */
static void draw_loop(uint16_t *buf, int buf_w, int buf_h, int x, int y, int cell, const clawd_palette_t *pal)
{
    int u = cell >= 5 ? 3 : cell >= 3 ? 2 : 1;
    int bx = x + CLAWD_W * cell - 7 * u, by = y - cell;
    clawd_art_fill(buf, buf_w, buf_h, bx - u, by - u, 9 * u, 9 * u, pal->bg);
    for (int r = 0; r < 7; r++) {
        for (int c = 0; c < 7; c++) {
            if (LOOP_ROWS[r] & (1u << c)) clawd_art_fill(buf, buf_w, buf_h, bx + c * u, by + r * u, u, u, pal->marker);
        }
    }
}

void clawd_scene_draw(uint16_t *buf, int buf_w, int buf_h, const clawd_scene_t *scene,
                      const clawd_palette_t *pal)
{
    clawd_art_fill(buf, buf_w, buf_h, 0, 0, buf_w, buf_h, pal->bg);

    int n_mini = scene->n_mini > CLAWD_MAX_MINI ? CLAWD_MAX_MINI : scene->n_mini;
    int n_big = scene->n_big > CLAWD_MAX_BIG ? CLAWD_MAX_BIG : scene->n_big;
    int big_h = buf_h - (n_mini ? MINI_STRIP_H : 0);

    /* Largest size at which every big Clawd fits. */
    int cell = 2, cols = 1;
    for (int c = 5; c >= 2; c--) {
        cols = (buf_w + 2 * c) / slot_w(c);
        int rows = big_h / slot_h(c);
        if (cols * rows >= n_big || c == 2) { cell = c; break; }
    }

    int rows = (n_big + cols - 1) / cols;
    int y = (big_h - rows * slot_h(cell)) / 2 + cell / 2;
    for (int i = 0; i < n_big; i += cols) {
        int in_row = n_big - i < cols ? n_big - i : cols;
        int x = (buf_w - (in_row * slot_w(cell) - 2 * cell)) / 2;
        for (int j = 0; j < in_row; j++, x += slot_w(cell)) {
            const clawd_actor_t *a = &scene->big[i + j];
            clawd_art_draw(buf, buf_w, buf_h, x, y, cell, &a->pose, pal->tone[a->tone], pal->eye);
            if (a->loop) draw_loop(buf, buf_w, buf_h, x, y, cell, pal);
            if (scene->marked_big == i + j) {
                clawd_art_fill(buf, buf_w, buf_h, x + 5 * cell, y + CLAWD_H * cell + (cell + 1) / 2,
                               8 * cell, (cell + 1) / 2, pal->marker);
            }
        }
        y += slot_h(cell);
    }

    int x = (buf_w - (n_mini * (CLAWD_W + MINI_GAP) - MINI_GAP)) / 2;
    int my = buf_h - MINI_STRIP_H + 4;
    for (int i = 0; i < n_mini; i++, x += CLAWD_W + MINI_GAP) {
        const clawd_actor_t *a = &scene->mini[i];
        clawd_art_draw(buf, buf_w, buf_h, x, my, 1, &a->pose, pal->tone[a->tone], pal->eye);
        if (scene->marked_mini == i) {
            clawd_art_fill(buf, buf_w, buf_h, x + 4, my + CLAWD_H + 2, 10, 2, pal->marker);
        }
    }
}
