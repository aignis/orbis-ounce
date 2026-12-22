/* SPDX-License-Identifier: MIT */
#ifndef LIFT_VIDEOCORE_ABI_H
#define LIFT_VIDEOCORE_ABI_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Data is immutable and valid only until submit returns. guest_addr is an arena offset.
 * Submit vectors have equal counts and matching indices: dcb[i] pairs with ccb[i].
 * Every DCB is nonempty; an absent CCB is {0, NULL, 0}. Zero pairs is valid.
 * Reject an invalid pair; never compact vectors independently. */
typedef struct { uint64_t guest_addr; const uint32_t *words; uint32_t dwords; } LiftVcSpan;
typedef struct { uint32_t pixel_format, tiling_mode, width, height, pitch; } LiftVcBufferAttr;
/* register_buffers and invalidate_memory can be called by the guest while the
 * command-processor thread submits and presents; implementations must synchronize. */
int lift_vc_init(void *nwindow, uint32_t width, uint32_t height, void *guest_base, size_t guest_size);
int lift_vc_register_buffers(uint32_t start_index, uint32_t count, const uint64_t *addrs, const LiftVcBufferAttr *attr);
/* Capture once, then enqueue bounded asynchronous CP work. GPU resources retain timeline lifetime. */
int lift_vc_submit_gfx(const LiftVcSpan *dcb_spans, uint32_t dcb_count, const LiftVcSpan *ccb_spans, uint32_t ccb_count);
/* Called under backend admission lock, after aggregate budget reservation and before publication.
 * Capture replaces span.words with its immutable allocation and returns its owner.
 * On failure, capture releases its own partial allocations. Backend consumes a successful
 * owner on every return path, including a retained fault after partial publication. */
 typedef int (*LiftVcCapture)(void*, LiftVcSpan*, uint32_t, LiftVcSpan*, uint32_t, void**);
 typedef void (*LiftVcRelease)(void*);
 int lift_vc_submit_gfx_capture(const LiftVcSpan*, uint32_t, const LiftVcSpan*, uint32_t,
                              LiftVcCapture, LiftVcRelease, void*);
int lift_vc_present(uint32_t buffer_index, uint64_t flip_arg);
/* T4098: presentation watermark fixed when the guest admitted the flip. The backend
 * waits only CP batches published at or before it; UINT64_MAX keeps lift_vc_present
 * semantics (wait every ticket pending at present entry). */
int lift_vc_present_at(uint32_t buffer_index, uint64_t flip_arg, uint64_t wait_generation);
/* Lock-free read of the publication watermark; safe from the guest thread (no lock,
 * does not touch the renderer context). Returns UINT64_MAX when unavailable. */
uint64_t lift_vc_presentation_generation(void);
/* Value descriptor copied before admission. Callback runs exactly once, including
 * rejection/skipped FIFO work (success=0). No borrowed runtime/job pointers. */
typedef struct {
    uint64_t generation, sequence, submitted_ns;
    int32_t handle, index;
    int64_t arg;
} LiftVcFlip;
typedef void (*LiftVcFlipDone)(const LiftVcFlip*, int success, uint64_t cp_ticket, uint64_t wait_ns);
int lift_vc_present_flip(uint32_t index, uint64_t arg, const LiftVcFlip*, LiftVcFlipDone);
void lift_vc_invalidate_memory(uint64_t guest_addr, size_t size);
int lift_vc_drain_cp(void);
void lift_vc_shutdown(void);
#ifdef __cplusplus
}
#endif
#endif
