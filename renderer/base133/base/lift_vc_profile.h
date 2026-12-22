/* SPDX-License-Identifier: MIT */
#ifndef LIFT_VC_PROFILE_H
#define LIFT_VC_PROFILE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Cumulative completed intervals, no live estimates; R/S/W overlap (see report).
 * Readers copy in bounded time; caller owns periodic logging outside hot locks. */
typedef struct {uint64_t frames,F_ns,R_cp_ns,S_scan_ns,S_upload_ns,W_drain_ns,W_finish_ns,api_fail,api_wait_ns,bytes_hashed,invalidations,gen_skips,scan_unmapped,never_gpu_modified,upload_unscanned;} LiftVcProfile;
typedef struct {uint64_t try_fail,wait_ns,errors;} LiftVcBridgeProfile;
typedef struct {uint64_t count;char operation[48],message[192];} LiftVcProfileError;
/* Both failure messages survive independently. Fatal drain failure abandons resources
 * and aborts (no destructors); optional sink persists this record before abort. */
typedef struct {
 uint32_t apply_attempted,apply_failed,drain_attempted,drain_completed,drain_failed,resources_abandoned;
 char apply_error[192],drain_error[192];
} LiftVcShutdownStatus;
typedef void (*LiftVcShutdownFatalSink)(const LiftVcShutdownStatus*,void*);
void lift_vc_shutdown_set_fatal_sink(LiftVcShutdownFatalSink sink,void *context);
int lift_vc_shutdown_snapshot(LiftVcShutdownStatus *out);
int lift_vc_profile_error_snapshot(LiftVcProfileError *out);
int lift_vc_profile_snapshot(LiftVcProfile *out);
/* state: 0 unpublished/unarmed, 1 valid, 2 failed, 4 loss, 8 discontinuity. */
typedef struct {LiftVcProfile profile;uint64_t generation,present_id,state;} LiftVcPresentSnapshot;
/* Version 1: coherent cumulative renderer outcomes, NOT guest frames/scanout.
 * generation/last_sequence identify terminal attempts (including failures).
 * completed == images + blanks. host_sequence counts successful image Presents.
 * Blank means accepted VideoOut index -1: no swapchain Present is performed.
 * Duplicate/old attempts change nothing; state=8 marks a sequence gap.
 * profile retains the historical lift_vc_present publication count unchanged. */
typedef struct {
 uint64_t size,version,generation,last_sequence,completed,images,blanks,failed,host_sequence,state;
 LiftVcProfile profile;
} LiftVcPresentationSnapshot;
int lift_vc_presentation_snapshot(LiftVcPresentationSnapshot *out);
int lift_vc_present_snapshot(LiftVcPresentSnapshot *out);
void lift_vc_bridge_profile_snapshot(LiftVcBridgeProfile *out);
#ifdef __cplusplus
}
#endif
#endif
