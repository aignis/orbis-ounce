/* SPDX-License-Identifier: MIT */
#ifndef LIFT_CAPTURE_EXIT_H
#define LIFT_CAPTURE_EXIT_H
#include <stdio.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* E3 begins once at admitted joint capture, with exact required stream count.
 * Do not enable until HUD actually calls presented after drawing final result. */
int lift_capture_exit_begin(unsigned expected_streams);
/* Call arm after begin, BEFORE streams close. Adds image+receipt to exit gate.
 * ready only after ALL measurement windows end; claim is one-shot. */
int lift_capture_image_arm(uint64_t mark);
/* Ready/unclaimed images expire after 10s of exit polling; late claims/saves
 * are rejected. Claimed GPU callbacks remain owned until save/fail returns. */
void lift_capture_image_ready(void);
int lift_capture_image_claim(uint64_t *mark);
void lift_capture_image_fail(const char *stage,int cause);
int lift_capture_image_save(const unsigned char*,unsigned,unsigned,int,uint64_t,uint64_t,uint64_t);
int lift_capture_io_adopt(FILE*);
void lift_capture_io_fail(const char*,int);
FILE *lift_capture_io_open(const char *,const char *);
int lift_capture_io_close(FILE *);
void lift_capture_io_report(const char *stage,int cause);
int lift_capture_fd_close(int fd,const char *stage);
int lift_capture_io_close_untracked(FILE *);
int lift_capture_exit_active(void);
int lift_capture_exit_error(void);
const char *lift_capture_exit_error_stage(void);
int lift_capture_exit_closed(void);
const char *lift_capture_exit_text(void);
unsigned lift_capture_exit_revision(void);
/* Snapshot revision BEFORE reading final text; ack only that rendered revision. */
void lift_capture_exit_presented_revision(uint64_t now_ms,unsigned revision);
void lift_capture_exit_presented(uint64_t now_ms);
int lift_capture_exit_poll(uint64_t now_ms);
enum { LIFT_PPM_KIND_TRAMO = 1, LIFT_PPM_KIND_STATE = 2 };
enum { LIFT_PPM_FMT_RGBA8 = 0, LIFT_PPM_FMT_BGRA8 = 1, LIFT_PPM_FMT_A2R10G10B10 = 2 };
typedef struct {
 unsigned kind;
 unsigned index;
 uint64_t seq;
 char tag[48];
} LiftCapturePpmRequest;
void lift_capture_ppm_prepare(void);
void lift_capture_state_snapshot(const char *tag);
int lift_capture_ppm_peek(uint64_t now_ns,uint64_t mark_ns,unsigned phase,LiftCapturePpmRequest *out);
void lift_capture_ppm_commit_request(const LiftCapturePpmRequest *req);
void lift_capture_ppm_store(const LiftCapturePpmRequest *req,const void *pixels,uint32_t w,uint32_t h,unsigned fmt_kind);
void lift_capture_ppm_finalize(void);
#ifdef __cplusplus
}
#endif
#endif
