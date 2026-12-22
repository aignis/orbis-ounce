/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
int lift_capture_mark_prepare(unsigned,uint64_t);
void lift_capture_mark_commit(void);
void lift_capture_observe_phase(unsigned,uint64_t);
uint64_t lift_capture_reserved_id(void);
uint64_t lift_capture_marker_tramo(void);
uint64_t lift_capture_reserved_generation(void);
int lift_capture_mark_ready(void);
int lift_capture_write_identity(FILE*);
enum { LIFT_CAPTURE_IDLE,LIFT_CAPTURE_OFF,LIFT_CAPTURE_TRANSITION,LIFT_CAPTURE_JOINT,LIFT_CAPTURE_DRAIN,LIFT_CAPTURE_CLOSED,LIFT_CAPTURE_FAILED };
unsigned lift_capture_phase(void);
const char *lift_capture_phase_reason(void);
unsigned lift_capture_phase_revision(void);
void lift_capture_sequence_start(uint64_t now_ms);
void lift_capture_sequence_poll(uint64_t now_ms);
void lift_capture_sequence_abort(uint64_t now_ms,const char *reason);
/* E3 replaces begin(8) with this check. OFF owns begin(9), once. */
int lift_capture_joint_streams_begin(void);
/* E3: transition drains/discards old intervals; status requires 3 tickets AND
 * C0..C3 plus the post-DONE cut. Cancel must not wait on a worker. */
int lift_capture_image_arm(uint64_t mark);
void lift_capture_image_ready(void);
/* T3436 minimal capture.cpp contract (serialized presentation API).
 * Runtime records REQUESTED before request_capture. The provider retains a
 * coherent snapshot for this generation until CLOSED; zero means unavailable.
 * CONSUMED must be published when exchange consumes the request, including busy
 * rejection. ACCEPTED only follows successful r0v3_begin, never a void arm call.
 * config is the parsed ASCII digit (0 absent/invalid); mode is effective r0p_mode;
 * error is errno (nonzero on REJECTED). admitted counts distinct selected tickets.
 * No fabricated admission: accepted+0 until the first real admit. State and count
 * are monotonic; reject bad/missing config and any mode other than joint mode 6.
 * Missing hook/snapshot, stale generation and rejection are explicit failures.
 * CP/writers must not call runtime logging; snapshot publication must be thread safe.
 */
enum { LIFT_ARM_REQUESTED=1,LIFT_ARM_CONSUMED,LIFT_ARM_ACCEPTED,LIFT_ARM_REJECTED };
typedef struct {
 uint64_t generation;
 unsigned state,admitted;
 int config,mode,error;
} LiftCaptureArm;
int lift_capture_cp_arm_snapshot(LiftCaptureArm *out);
int lift_capture_cp_transition(uint64_t generation);
int lift_capture_cp_status(void);
void lift_capture_cp_cancel(const char *reason);
int lift_capture_cp_drained(void);
#ifdef __cplusplus
}
#endif
