// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum T8DiagOption { T8_DIAG_EOP, T8_DIAG_HASH, T8_DIAG_COMPUTE, T8_DIAG_GC, T8_DIAG_BINK_FINISH, T8_DIAG_PREALLOC64 };
enum T8DiagEop { T8_EOP_DEFERRED, T8_EOP_FINISH };
enum T8DiagHash { T8_HASH_SCOPED, T8_HASH_FULL, T8_HASH_SAMPLED, T8_HASH_OFF, T8_HASH_TRACKED };
enum T8DiagCompute { T8_COMPUTE_BASE_ADDR, T8_COMPUTE_RANGE_OVERLAP };
enum T8DiagGc { T8_GC_DEFAULT, T8_GC_AGGRESSIVE, T8_GC_RELAXED };
// Times are means per published frame; game_ms is residual frame wall time,
// not an independent guest CPU timer. Bytes hashed and EOP finishes are cumulative.
// GPU dirty marks belong to the current frame; compiling is an instantaneous gauge.
typedef struct T8DiagBreakdown {
 double game_ms, cp_ms, gpu_ms, drain_ms, finish_ms, scan_ms, bytes_hashed_mb;
 uint64_t eop_finishes, gpu_dirty_marks, shaders_compiling;
 double vma_mb;
 uint64_t submits; uint64_t fin_eop; uint64_t fin_relmem; uint64_t fin_buf; uint64_t fin_img; uint64_t fin_present; uint64_t fin_other; uint64_t img_upload_bytes; uint64_t rt_reuploads; uint64_t t450_gpu_dirty_marks; uint64_t stencil_refreshes;
} T8DiagBreakdown;
typedef struct T8DiagShaderOptions {
 uint32_t mrt_remap, lds_barriers, requires_restart;
} T8DiagShaderOptions;
void t8_diag_reset(void);
int t8_diag_set(uint32_t option, uint32_t value); // 0 success; -1 invalid
uint32_t t8_diag_get(uint32_t option); // UINT32_MAX invalid
T8DiagShaderOptions t8_diag_shader_options(void); // Read-only: never hot mutable.
int t8_diag_get_breakdown(T8DiagBreakdown* out);
int t8_diag_dump_snapshot(void); // 0 success, negative errno; optional PM4 hook below.
// Optional provider: captures the next complete PM4 frame. No provider => telemetry only.
void t8_diag_capture_pm4_one_frame(void);
#ifdef __cplusplus
}
#include <atomic>
namespace T8::Diag {
// PREALLOC64 is sampled once during CreateAllocator; set before renderer startup.
#ifndef T537_PREALLOC64_DEFAULT
#define T537_PREALLOC64_DEFAULT 0
#endif
#ifndef T537_BINK_FINISH_DEFAULT
#define T537_BINK_FINISH_DEFAULT 0
#endif
inline std::atomic<uint32_t> options[6]{0, T8_HASH_TRACKED, 0, 0, T537_BINK_FINISH_DEFAULT, T537_PREALLOC64_DEFAULT};
inline std::atomic<uint64_t> hash_revision{}, frame{}, compiling{};
inline uint32_t Get(uint32_t option) { return options[option].load(std::memory_order_relaxed); }
inline uint64_t GcThreshold(uint64_t base) {
 auto mode=Get(T8_DIAG_GC);
 if(mode==T8_GC_AGGRESSIVE) return base*3/4;
 if(mode==T8_GC_RELAXED) return base+base/10;
 return base;
}
struct Compiling { Compiling(){++compiling;} ~Compiling(){--compiling;} };
}
#endif
