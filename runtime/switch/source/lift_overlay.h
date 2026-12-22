// SPDX-License-Identifier: MIT
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { unsigned hud, apm, fps, refresh_ms, resolution; } LiftOverlayConfig;
typedef struct { uint64_t chord_start, previous, next_frame, io_last; unsigned capture_until_release, chord_armed, open, submenu, selected, marker, count, cursor; uint64_t interval_ns, interval_frames; uint64_t frame_ns[120]; LiftOverlayConfig config; unsigned resolution_applied; } LiftOverlay;
enum { OVERLAY_ZL=1u<<0, OVERLAY_ZR=1u<<1, OVERLAY_MINUS=1u<<2, OVERLAY_UP=1u<<3, OVERLAY_DOWN=1u<<4, OVERLAY_LEFT=1u<<5, OVERLAY_RIGHT=1u<<6, OVERLAY_A=1u<<7, OVERLAY_B=1u<<8 };
void lift_overlay_init(LiftOverlay *s);
/* Call once after loading config, before guest startup. Never changed by input. */
void lift_overlay_boot_resolution(LiftOverlay *s);
int lift_overlay_resolution_line(char *,size_t,unsigned pending,unsigned applied);
/* Selected boot profile, not a claim about observed render-target dimensions. */
unsigned lift_overlay_resolution_mode(void);
void lift_overlay_resolution_result(int accepted);
uint32_t lift_overlay_input(LiftOverlay *s,uint32_t buttons,uint64_t now_ns);
unsigned lift_overlay_refresh_ms(void);
/* Neutralize the guest pad while open and until the closing buttons are released. */
void lift_overlay_filter_pad(LiftOverlay *,uint64_t *,int32_t *,int32_t *,int32_t *,int32_t *);
void lift_overlay_runtime_filter_pad(uint64_t *,int32_t *,int32_t *,int32_t *,int32_t *);
void lift_overlay_frame(LiftOverlay *s,uint64_t duration_ns);
uint64_t lift_overlay_low_ns(const LiftOverlay *s);
uint64_t lift_overlay_pace(LiftOverlay *s,uint64_t now_ns);
int lift_overlay_auto_boost(const LiftOverlay *s,uint64_t now_ns);
int lift_overlay_apm_want(unsigned mode,int recent_io);
int lift_overlay_parse(LiftOverlayConfig *cfg,const char *text);
int lift_overlay_format(const LiftOverlayConfig *cfg,char *dst,size_t n);
int lift_overlay_save(const LiftOverlayConfig *cfg,const char *path);
int lift_overlay_load(LiftOverlayConfig *cfg,const char *path);
int lift_overlay_format_change(char *,size_t,uint64_t,const char *,unsigned,unsigned);
int lift_overlay_format_mark(char *dst,size_t n,unsigned marker,uint64_t timestamp);

/* Runtime facade. Input masks use the OVERLAY_* bits above. */
/* Internal mark admission; exported for full-source input regression bank. */
int lift_overlay_commit_mark(LiftOverlay*, unsigned previous, uint64_t now_ns);
void lift_overlay_runtime_init(void);
void lift_overlay_log(const char *format, ...);
uint32_t lift_overlay_runtime_input(uint32_t buttons, uint64_t now_ns);
void lift_overlay_note_disk_read(size_t bytes);
uint64_t lift_overlay_disk_read_bytes(void);
void lift_overlay_present(uint64_t now_ns);
void lift_overlay_get_hud_lines(char *dst, size_t size);
int lift_overlay_capture_lines(char *,size_t,uint64_t now_ns);
unsigned lift_overlay_hud_mode(void);
unsigned lift_overlay_revision(void);
unsigned lift_overlay_selected_row(void);
unsigned lift_overlay_is_open(void);
uint64_t lift_overlay_clk_gpu_mhz(void);
unsigned lift_overlay_apm_mode(void);
void lift_overlay_set_apm_result(int active, unsigned rc);

/* Optional diagnostic menu supplied by T471. */
unsigned lift_overlay_diagnostic_count(void);
void lift_overlay_diagnostic_action(unsigned index, int delta);
void lift_overlay_diagnostic_line(unsigned index, char *dst, size_t size);

#ifdef __cplusplus
}
#endif
