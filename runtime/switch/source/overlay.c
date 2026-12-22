/* Bitmap: Daniel Hepper, font8x8_basic.h, public domain,
 * https://github.com/dhepper/font8x8/blob/master/font8x8_basic.h */
#include "overlay.h"
#include <stdio.h>
#include <string.h>
#include "overlay_font8x8.h"
static char lines[OVERLAY_LINES][OVERLAY_COLS + 1];
static char ime_name[OVERLAY_COLS + 1];
static int ime_visible;
static unsigned current, column;
static volatile int lock;
static void acquire(void) { while (__atomic_test_and_set(&lock, __ATOMIC_ACQUIRE)) {} }
static void release(void) { __atomic_clear(&lock, __ATOMIC_RELEASE); }
static void next_line(void) { current = (current + 1) % OVERLAY_LINES; column = 0; lines[current][0] = 0; }
void overlay_log_append(const char *text, size_t len) {
    acquire();
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\n') { next_line(); continue; }
        if (c == '\r') continue;
        if (c < 32 || c > 126) c = '?';
        if (column == OVERLAY_COLS) next_line();
        lines[current][column++] = (char)c;
        lines[current][column] = 0;
    }
    release();
}
void overlay_snapshot(struct overlay_snapshot *out) {
    acquire();
    for (unsigned i = 0; i < OVERLAY_LINES; ++i)
        memcpy(out->lines[i], lines[(current + 1 + i) % OVERLAY_LINES], OVERLAY_COLS + 1);
    release();
}
void overlay_ime_name(const char *name) {
    acquire();
    ime_visible = name != NULL;
    if (name) snprintf(ime_name, sizeof ime_name, "%s", name);
    release();
}
int overlay_ime_snapshot(struct overlay_snapshot *out) {
    acquire();
    int visible = ime_visible;
    if (visible) {
        memset(out, 0, sizeof *out);
        snprintf(out->lines[0], sizeof out->lines[0], "Confirm your first name");
        snprintf(out->lines[1], sizeof out->lines[1], "First name: %.68s", ime_name);
        snprintf(out->lines[2], sizeof out->lines[2], "A / ZR / +: Accept   B: Cancel");
    }
    release();
    return visible;
}
size_t overlay_rects(const struct overlay_snapshot *s, struct overlay_rect *out, size_t capacity, unsigned width, unsigned height) {
    size_t count = 0;
    for (unsigned row = 0; row < OVERLAY_LINES; ++row) {
        for (unsigned col = 0; col < OVERLAY_COLS && s->lines[row][col]; ++col) {
            unsigned char c = (unsigned char)s->lines[row][col];
            if (c > 127) c = '?';
            for (unsigned y = 0; y < 8; ++y) {
                unsigned bits = (unsigned char)font8x8_basic[c][y];
                for (unsigned x = 0; x < 8;) {
                    if (!(bits & (1u << x))) { ++x; continue; }
                    unsigned start = x;
                    while (x < 8 && (bits & (1u << x))) ++x;
                    unsigned px = (col * 8 + start) * OVERLAY_SCALE, py = (row * 8 + y) * OVERLAY_SCALE;
                    if (px >= width || py >= height) continue;
                    unsigned w = (x - start) * OVERLAY_SCALE, h = OVERLAY_SCALE;
                    if (w > width - px) w = width - px;
                    if (h > height - py) h = height - py;
                    if (count < capacity) out[count] = (struct overlay_rect){px, py, w, h};
                    ++count;
                }
            }
        }
    }
    return count;
}
