/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Independent ABI; does not extend LiftVcProfile/Snapshots. All times use the
 * renderer Profile::Now monotonic domain. Runtime must convert/accredit its
 * request_ns in that domain, otherwise leave LRS_REQUEST_TIME clear.
 * Runtime provider must lock its writers, increment revision on EVERY change
 * (including A->B->A), and return size/version=1; absent provider stays unknown. */
enum {LRS_DIAGNOSTIC=1,LRS_FPS_REQUEST=2,LRS_FPS_EFFECTIVE=4,LRS_RESOLUTION=8,LRS_REQUEST_TIME=16,LRS_HUD=32};
enum {LRS_UNKNOWN=0,LRS_PENDING=1,LRS_OBSERVED_MATCH=2,LRS_OBSERVED_OTHER=3};
enum {LRS_COHERENT=1,LRS_RUNTIME_AVAILABLE=2,LRS_CHANGED=4,LRS_PASS_VALID=8,LRS_OUTPUT_VALID=16};
typedef struct {
 uint32_t size,version;uint64_t revision,request_ns;
 uint32_t valid,diagnostic,fps_requested,fps_effective,hud;
 uint32_t requested_width,requested_height,boot_height,config_status;
} LiftRendererRuntimeSettings;
typedef struct {uint64_t revision;uint32_t option[6],known_mask,effective_mask;uint32_t mrt_remap,lds_barriers,requires_restart;} LiftRendererDiagSettings;
typedef struct {
 uint32_t size,version;uint64_t sampled_ns;uint32_t flags,dimension_state;
 LiftRendererDiagSettings diag;
 LiftRendererRuntimeSettings runtime;
 uint32_t pass_width,pass_height,pass_origin,output_width,output_height;
 uint64_t pass_ns,output_ns;
} LiftRendererSettings;
/* Runtime implementation optional. 1=coherent snapshot, 0=unavailable. */
int lift_runtime_renderer_settings_snapshot(LiftRendererRuntimeSettings*) __attribute__((weak));
/* Coordinator initializes out.size/version. Returns 1 for valid ABI even when
 * partial/changed: inspect flags, valid masks and timestamps. Missing != zero.
 * Effective_mask excludes PREALLOC64: requested bit is not allocator evidence.
 * Pass origin=3 is unclassified, not established scene/camera resolution.
 * OBSERVED_MATCH means dimensions match, never proof the config was applied.
 * Compare diag/runtime revisions at phase endpoints; do not accept CHANGED. */
int lift_vc_renderer_settings_snapshot(LiftRendererSettings*);
int t8_diag_settings_snapshot(LiftRendererDiagSettings*);
#ifdef __cplusplus
}
#endif
