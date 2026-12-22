/*
 * l2_scene_ring.h - Intra-frame SPSC slice/pass ring with non-dropping backpressure.
 *
 * Attribution (#849):
 *   Slot-ring state pattern (Free / Writing / Ready / InUse per-frame slots)
 *   adapted from junminlee2004/GR2port (src/graphics/gr2port/scene_ring.{h,cpp},
 *   Copyright 2026 GR2port) and 203Null/GR2port-NX2, both licensed under
 *   GPL-2.0-or-later. Unlike GR2port's frame-dropping policy, this C11 SPSC
 *   implementation applies strict backpressure without dropping frames/slices
 *   and adds explicit occlusion-query and real-flip barriers.
 */
#ifndef ME1_L2_SCENE_RING_H
#define ME1_L2_SCENE_RING_H

#include <stdatomic.h>
#include <stdint.h>

#ifndef ME1_L2_EARLY_CONSUME
#define ME1_L2_EARLY_CONSUME 1
#endif

#ifndef L2_SCENE_RING_FRAME_SLOTS
#define L2_SCENE_RING_FRAME_SLOTS 4u
#endif

#ifndef L2_SCENE_RING_SLICE_CAP
#define L2_SCENE_RING_SLICE_CAP 64u
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    L2_RING_OK = 0,
    L2_RING_EMPTY = 1,
    L2_RING_FULL = 2,
    L2_RING_DISABLED = -1,
    L2_RING_EINVAL = -2
} L2RingStatus;

typedef enum {
    L2_SLOT_FREE = 0,
    L2_SLOT_WRITING = 1,
    L2_SLOT_READY = 2,
    L2_SLOT_IN_USE = 3
} L2SlotState;

typedef enum {
    L2_SLICE_PASS_DRAW = 0,
    L2_SLICE_PASS_COMPUTE = 1,
    L2_SLICE_PASS_BARRIER_QUERIES = 2,
    L2_SLICE_FLIP = 3
} L2SliceKind;

enum {
    L2_SLICE_FLAG_NONE = 0u,
    L2_SLICE_FLAG_HAS_QUERY = 1u << 0,
    L2_SLICE_FLAG_END_OF_PASS = 1u << 1
};

typedef struct {
    uint64_t frame_id;
    uint32_t slice_idx;
    uint32_t kind;
    uint32_t flags;
    uint32_t slot_idx;
    uint64_t dcb_offset;
    uint64_t dcb_bytes;
    uint64_t submit_tsc;
} L2SceneSlice;

typedef struct {
    _Atomic uint32_t state;
    _Atomic uint32_t slices_published;
    _Atomic uint32_t slices_consumed;
    _Atomic uint32_t flip_requested;
    _Atomic uint32_t flip_committed;
    _Atomic uint32_t queries_pending;
    uint64_t frame_id;
} L2SceneFrameSlot;

typedef struct {
    /* SPSC slice ring indices (cacheline-friendly separation). */
    _Atomic uint64_t tail;
    _Atomic uint64_t head;
    _Atomic uint64_t next_retire_frame;
    _Atomic uint64_t backpressure_slice_stalls;
    _Atomic uint64_t backpressure_slot_stalls;
    _Atomic uint64_t query_barrier_stalls;
    _Atomic uint64_t total_published;
    _Atomic uint64_t total_consumed;
    _Atomic uint64_t total_retired;
    _Atomic uint32_t closed;
    L2SceneFrameSlot slots[L2_SCENE_RING_FRAME_SLOTS];
    L2SceneSlice slices[L2_SCENE_RING_SLICE_CAP];
} L2SceneRing;

int l2_scene_ring_enabled(void);

int l2_scene_ring_init(L2SceneRing *ring);
void l2_scene_ring_close(L2SceneRing *ring);

/* Producer API (single producer thread). */
int l2_scene_ring_begin_frame(L2SceneRing *ring, uint64_t frame_id);
int l2_scene_ring_publish_slice(L2SceneRing *ring, const L2SceneSlice *slice);
int l2_scene_ring_try_publish_slice(L2SceneRing *ring, const L2SceneSlice *slice);
int l2_scene_ring_add_queries(L2SceneRing *ring, uint64_t frame_id, uint32_t count);
int l2_scene_ring_publish_flip(L2SceneRing *ring, uint64_t frame_id, uint64_t submit_tsc);

/* Query resolution (may be called by producer or consumer/host). */
int l2_scene_ring_resolve_queries(L2SceneRing *ring, uint64_t frame_id, uint32_t count);
uint32_t l2_scene_ring_queries_pending(const L2SceneRing *ring, uint64_t frame_id);

/* Consumer API (single consumer thread). */
int l2_scene_ring_consume_slice(L2SceneRing *ring, L2SceneSlice *out_slice);
int l2_scene_ring_try_consume_slice(L2SceneRing *ring, L2SceneSlice *out_slice);
int l2_scene_ring_wait_queries_barrier(L2SceneRing *ring, uint64_t frame_id);
int l2_scene_ring_retire_frame(L2SceneRing *ring, uint64_t frame_id);

#ifdef __cplusplus
}
#endif

#endif /* ME1_L2_SCENE_RING_H */
