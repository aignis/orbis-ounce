#ifndef ME1_OVERLAY_H
#define ME1_OVERLAY_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define OVERLAY_LINES 20
#define OVERLAY_COLS 80
#define OVERLAY_SCALE 2
struct overlay_snapshot { char lines[OVERLAY_LINES][OVERLAY_COLS + 1]; };
struct overlay_rect { uint32_t x, y, w, h; };
void overlay_log_append(const char *text, size_t len);
void overlay_snapshot(struct overlay_snapshot *out);
void overlay_ime_name(const char *name);
int overlay_ime_snapshot(struct overlay_snapshot *out);
size_t overlay_rects(const struct overlay_snapshot *snapshot, struct overlay_rect *out, size_t capacity, unsigned width, unsigned height);
#ifdef __cplusplus
}
#endif
#endif
