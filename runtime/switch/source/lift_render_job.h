/* SPDX-License-Identifier: MIT
 *
 * Render-job interface: every VideoOut flip produces one job made of the PM4 streams the
 * guest enqueued since the previous flip (the pm4 ring) plus the guest memory they refer to.
 * No files are involved: a consumer (the PC replay renderer today, a Vulkan backend on the
 * Switch later) gets pointers, not paths.
 *
 *   producer side (runtime):  lift_pm4_queue.c  -> lift_render_note_pm4(addr, dwords)   per stream
 *                             lift_videoout.c   -> lift_render_flip(index, arg)         per flip
 *   consumer side:            lift_render_set_sink(fn, user); fn(const LiftRenderJob *, user)
 *
 * Both producer hooks are weak calls: a build that does not link lift_render_job.c behaves
 * exactly as before. The job and its private span snapshot are valid only during the sink call.
 * Sink/guest binding lifetime must outlive in-flight calls; rebinding requires caller quiescence.
 * Written to be valid C and C++ (the PC replay includes it directly).
 */
#ifndef LIFT_RENDER_JOB_H
#define LIFT_RENDER_JOB_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t addr;       /* guest address of the PM4 stream */
    uint32_t dwords;     /* length in dwords */
} LiftRenderSpan;

typedef struct {
    uint64_t flip_id;            /* 1-based count of flips, including blank ones */
    int32_t buffer_index;        /* VideoOut buffer shown by this flip, -1 = blank */
    int64_t flip_arg;
    uint64_t buffer_addr;        /* guest address of the VideoOut buffer shown (0 = unknown) */
    uint32_t span_count;
    const LiftRenderSpan *spans; /* every stream enqueued since the previous flip, in order */
    const uint8_t *guest;        /* guest address A is guest[A] */
    uint64_t guest_size;
    uint32_t incident_dialog;   /* records the first flip after an IME close or Term */
    uint64_t wait_generation;   /* T4098: publication watermark fixed at flip admission */
} LiftRenderJob;

typedef void (*LiftRenderSink)(const LiftRenderJob *job, void *user);

void lift_render_set_sink(LiftRenderSink sink, void *user);
void lift_render_set_guest(const uint8_t *guest, uint64_t guest_size);
void lift_render_note_pm4(uint64_t addr, uint32_t dwords);
void lift_render_flip(int32_t buffer_index, int64_t flip_arg);
void lift_render_flip_at(int32_t buffer_index,int64_t flip_arg,uint64_t addr); /* atomic address+job capture */
/* T4098: same capture but carrying the publication watermark read at admission;
 * UINT64_MAX means "wait every ticket pending when the worker starts" (old path). */
void lift_render_flip_at_gen(int32_t buffer_index,int64_t flip_arg,uint64_t addr,uint64_t wait_generation);
void lift_render_set_flip_addr(uint64_t addr);   /* VideoOut: address of the buffer of the next lift_render_flip */
/* Counters for diagnostics/tests. */
uint64_t lift_render_flips(void);
uint64_t lift_render_dropped_spans(void);   /* spans lost because the ring was full */

#ifdef __cplusplus
}
#endif
#endif
