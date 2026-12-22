/*
 * l2_scene_ring.c - Intra-frame SPSC slice/pass ring with non-dropping backpressure.
 *
 * Attribution (#849):
 *   Slot-ring state pattern adapted from junminlee2004/GR2port and
 *   203Null/GR2port-NX2 (GPL-2.0-or-later). Pure C11, -mgeneral-regs-only safe.
 */
#include "l2_scene_ring.h"

#include <stddef.h>

static inline void l2_cpu_relax(void) {
#if defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("pause" ::: "memory");
#else
    atomic_signal_fence(memory_order_seq_cst);
#endif
}

int l2_scene_ring_enabled(void) {
#if ME1_L2_EARLY_CONSUME
    return 1;
#else
    return 0;
#endif
}

#if ME1_L2_EARLY_CONSUME

/* Slice capacity must be a power of two for mask indexing. */
typedef char l2_cap_pow2_check[(L2_SCENE_RING_SLICE_CAP & (L2_SCENE_RING_SLICE_CAP - 1u)) == 0u ? 1 : -1];

static inline uint32_t l2_slot_index(uint64_t frame_id) {
    return (uint32_t)(frame_id % (uint64_t)L2_SCENE_RING_FRAME_SLOTS);
}

static L2SceneFrameSlot *l2_find_slot(L2SceneRing *ring, uint64_t frame_id) {
    L2SceneFrameSlot *slot = &ring->slots[l2_slot_index(frame_id)];
    uint32_t st = atomic_load_explicit(&slot->state, memory_order_acquire);
    if (st == L2_SLOT_FREE || slot->frame_id != frame_id) {
        return NULL;
    }
    return slot;
}

static const L2SceneFrameSlot *l2_find_slot_const(const L2SceneRing *ring, uint64_t frame_id) {
    const L2SceneFrameSlot *slot = &ring->slots[l2_slot_index(frame_id)];
    uint32_t st = atomic_load_explicit(&slot->state, memory_order_acquire);
    if (st == L2_SLOT_FREE || slot->frame_id != frame_id) {
        return NULL;
    }
    return slot;
}

int l2_scene_ring_init(L2SceneRing *ring) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    atomic_store_explicit(&ring->tail, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->head, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->next_retire_frame, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->backpressure_slice_stalls, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->backpressure_slot_stalls, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->query_barrier_stalls, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->total_published, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->total_consumed, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->total_retired, 0u, memory_order_relaxed);
    atomic_store_explicit(&ring->closed, 0u, memory_order_relaxed);

    for (uint32_t i = 0u; i < L2_SCENE_RING_FRAME_SLOTS; ++i) {
        L2SceneFrameSlot *s = &ring->slots[i];
        atomic_store_explicit(&s->state, L2_SLOT_FREE, memory_order_relaxed);
        atomic_store_explicit(&s->slices_published, 0u, memory_order_relaxed);
        atomic_store_explicit(&s->slices_consumed, 0u, memory_order_relaxed);
        atomic_store_explicit(&s->flip_requested, 0u, memory_order_relaxed);
        atomic_store_explicit(&s->flip_committed, 0u, memory_order_relaxed);
        atomic_store_explicit(&s->queries_pending, 0u, memory_order_relaxed);
        s->frame_id = 0u;
    }
    atomic_thread_fence(memory_order_release);
    return L2_RING_OK;
}

void l2_scene_ring_close(L2SceneRing *ring) {
    if (!ring) {
        return;
    }
    atomic_store_explicit(&ring->closed, 1u, memory_order_release);
}

int l2_scene_ring_begin_frame(L2SceneRing *ring, uint64_t frame_id) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    L2SceneFrameSlot *slot = &ring->slots[l2_slot_index(frame_id)];
    while (atomic_load_explicit(&slot->state, memory_order_acquire) != L2_SLOT_FREE) {
        if (atomic_load_explicit(&ring->closed, memory_order_acquire) != 0u) {
            return L2_RING_EINVAL;
        }
        atomic_fetch_add_explicit(&ring->backpressure_slot_stalls, 1u, memory_order_relaxed);
        l2_cpu_relax();
    }
    /* Anchor next_retire_frame to the first frame_id on a freshly initialized ring. */
    if (atomic_load_explicit(&ring->total_published, memory_order_relaxed) == 0u &&
        atomic_load_explicit(&ring->total_retired, memory_order_relaxed) == 0u) {
        int any_active = 0;
        for (uint32_t i = 0u; i < L2_SCENE_RING_FRAME_SLOTS; ++i) {
            if (atomic_load_explicit(&ring->slots[i].state, memory_order_acquire) != L2_SLOT_FREE) {
                any_active = 1;
                break;
            }
        }
        if (!any_active) {
            atomic_store_explicit(&ring->next_retire_frame, frame_id, memory_order_release);
        }
    }
    slot->frame_id = frame_id;
    atomic_store_explicit(&slot->slices_published, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->slices_consumed, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->flip_requested, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->flip_committed, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->queries_pending, 0u, memory_order_relaxed);
    atomic_store_explicit(&slot->state, L2_SLOT_WRITING, memory_order_release);
    return L2_RING_OK;
}

static int l2_try_publish_internal(L2SceneRing *ring, const L2SceneSlice *slice) {
    L2SceneFrameSlot *slot = l2_find_slot(ring, slice->frame_id);
    if (!slot) {
        return L2_RING_EINVAL;
    }
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_relaxed);
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_acquire);
    if ((tail - head) >= (uint64_t)L2_SCENE_RING_SLICE_CAP) {
        return L2_RING_FULL;
    }
    uint32_t idx = (uint32_t)(tail & (uint64_t)(L2_SCENE_RING_SLICE_CAP - 1u));
    L2SceneSlice dst = *slice;
    dst.slot_idx = l2_slot_index(slice->frame_id);
    ring->slices[idx] = dst;

    atomic_fetch_add_explicit(&slot->slices_published, 1u, memory_order_release);
    atomic_fetch_add_explicit(&ring->total_published, 1u, memory_order_relaxed);
    atomic_store_explicit(&ring->tail, tail + 1u, memory_order_release);
    return L2_RING_OK;
}

int l2_scene_ring_try_publish_slice(L2SceneRing *ring, const L2SceneSlice *slice) {
    if (!ring || !slice) {
        return L2_RING_EINVAL;
    }
    return l2_try_publish_internal(ring, slice);
}

int l2_scene_ring_publish_slice(L2SceneRing *ring, const L2SceneSlice *slice) {
    if (!ring || !slice) {
        return L2_RING_EINVAL;
    }
    for (;;) {
        int rc = l2_try_publish_internal(ring, slice);
        if (rc != L2_RING_FULL) {
            return rc;
        }
        if (atomic_load_explicit(&ring->closed, memory_order_acquire) != 0u) {
            return L2_RING_EINVAL;
        }
        atomic_fetch_add_explicit(&ring->backpressure_slice_stalls, 1u, memory_order_relaxed);
        l2_cpu_relax();
    }
}

int l2_scene_ring_add_queries(L2SceneRing *ring, uint64_t frame_id, uint32_t count) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    L2SceneFrameSlot *slot = l2_find_slot(ring, frame_id);
    if (!slot) {
        return L2_RING_EINVAL;
    }
    if (count > 0u) {
        atomic_fetch_add_explicit(&slot->queries_pending, count, memory_order_release);
    }
    return L2_RING_OK;
}

int l2_scene_ring_resolve_queries(L2SceneRing *ring, uint64_t frame_id, uint32_t count) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    L2SceneFrameSlot *slot = l2_find_slot(ring, frame_id);
    if (!slot) {
        return L2_RING_EINVAL;
    }
    uint32_t cur = atomic_load_explicit(&slot->queries_pending, memory_order_acquire);
    while (count > 0u && cur > 0u) {
        uint32_t dec = (cur < count) ? cur : count;
        if (atomic_compare_exchange_weak_explicit(
                &slot->queries_pending, &cur, cur - dec,
                memory_order_release, memory_order_acquire)) {
            count -= dec;
        }
    }
    return L2_RING_OK;
}

uint32_t l2_scene_ring_queries_pending(const L2SceneRing *ring, uint64_t frame_id) {
    if (!ring) {
        return 0u;
    }
    const L2SceneFrameSlot *slot = l2_find_slot_const(ring, frame_id);
    if (!slot) {
        return 0u;
    }
    return atomic_load_explicit(&slot->queries_pending, memory_order_acquire);
}

int l2_scene_ring_publish_flip(L2SceneRing *ring, uint64_t frame_id, uint64_t submit_tsc) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    L2SceneFrameSlot *slot = l2_find_slot(ring, frame_id);
    if (!slot) {
        return L2_RING_EINVAL;
    }
    L2SceneSlice flip_slice;
    flip_slice.frame_id = frame_id;
    flip_slice.slice_idx = atomic_load_explicit(&slot->slices_published, memory_order_relaxed);
    flip_slice.kind = L2_SLICE_FLIP;
    flip_slice.flags = L2_SLICE_FLAG_END_OF_PASS;
    flip_slice.slot_idx = l2_slot_index(frame_id);
    flip_slice.dcb_offset = 0u;
    flip_slice.dcb_bytes = 0u;
    flip_slice.submit_tsc = submit_tsc;

    int rc = l2_scene_ring_publish_slice(ring, &flip_slice);
    if (rc != L2_RING_OK) {
        return rc;
    }
    atomic_store_explicit(&slot->flip_requested, 1u, memory_order_release);
    atomic_store_explicit(&slot->state, L2_SLOT_READY, memory_order_release);
    return L2_RING_OK;
}

static int l2_try_consume_internal(L2SceneRing *ring, L2SceneSlice *out_slice) {
    uint64_t head = atomic_load_explicit(&ring->head, memory_order_relaxed);
    uint64_t tail = atomic_load_explicit(&ring->tail, memory_order_acquire);
    if (head >= tail) {
        return L2_RING_EMPTY;
    }
    uint32_t idx = (uint32_t)(head & (uint64_t)(L2_SCENE_RING_SLICE_CAP - 1u));
    L2SceneSlice src = ring->slices[idx];
    *out_slice = src;

    L2SceneFrameSlot *slot = &ring->slots[src.slot_idx];
    uint32_t expected = L2_SLOT_WRITING;
    (void)atomic_compare_exchange_strong_explicit(
        &slot->state, &expected, L2_SLOT_IN_USE,
        memory_order_acq_rel, memory_order_relaxed);

    atomic_fetch_add_explicit(&slot->slices_consumed, 1u, memory_order_release);
    atomic_fetch_add_explicit(&ring->total_consumed, 1u, memory_order_relaxed);
    atomic_store_explicit(&ring->head, head + 1u, memory_order_release);
    return L2_RING_OK;
}

int l2_scene_ring_try_consume_slice(L2SceneRing *ring, L2SceneSlice *out_slice) {
    if (!ring || !out_slice) {
        return L2_RING_EINVAL;
    }
    return l2_try_consume_internal(ring, out_slice);
}

int l2_scene_ring_consume_slice(L2SceneRing *ring, L2SceneSlice *out_slice) {
    if (!ring || !out_slice) {
        return L2_RING_EINVAL;
    }
    for (;;) {
        int rc = l2_try_consume_internal(ring, out_slice);
        if (rc != L2_RING_EMPTY) {
            return rc;
        }
        if (atomic_load_explicit(&ring->closed, memory_order_acquire) != 0u) {
            return L2_RING_EMPTY;
        }
        l2_cpu_relax();
    }
}

int l2_scene_ring_wait_queries_barrier(L2SceneRing *ring, uint64_t frame_id) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    L2SceneFrameSlot *slot = l2_find_slot(ring, frame_id);
    if (!slot) {
        return L2_RING_EINVAL;
    }
    while (atomic_load_explicit(&slot->queries_pending, memory_order_acquire) != 0u) {
        if (atomic_load_explicit(&ring->closed, memory_order_acquire) != 0u) {
            return L2_RING_EINVAL;
        }
        atomic_fetch_add_explicit(&ring->query_barrier_stalls, 1u, memory_order_relaxed);
        l2_cpu_relax();
    }
    return L2_RING_OK;
}

int l2_scene_ring_retire_frame(L2SceneRing *ring, uint64_t frame_id) {
    if (!ring) {
        return L2_RING_EINVAL;
    }
    L2SceneFrameSlot *slot = l2_find_slot(ring, frame_id);
    if (!slot) {
        return L2_RING_EINVAL;
    }

    /* Strict in-order flip/retire barrier across frames. */
    for (;;) {
        uint64_t next_fid = atomic_load_explicit(&ring->next_retire_frame, memory_order_acquire);
        if (next_fid == frame_id) {
            break;
        }
        if (next_fid > frame_id ||
            atomic_load_explicit(&ring->closed, memory_order_acquire) != 0u) {
            return L2_RING_EINVAL;
        }
        l2_cpu_relax();
    }

    /* Wait until flip was requested and all published slices were consumed. */
    while (atomic_load_explicit(&slot->flip_requested, memory_order_acquire) == 0u ||
           atomic_load_explicit(&slot->slices_consumed, memory_order_acquire) <
               atomic_load_explicit(&slot->slices_published, memory_order_acquire)) {
        if (atomic_load_explicit(&ring->closed, memory_order_acquire) != 0u) {
            return L2_RING_EINVAL;
        }
        l2_cpu_relax();
    }

    /* Explicit occlusion-query barrier before committing real flip. */
    int qrc = l2_scene_ring_wait_queries_barrier(ring, frame_id);
    if (qrc != L2_RING_OK) {
        return qrc;
    }

    atomic_store_explicit(&slot->flip_committed, 1u, memory_order_release);
    atomic_fetch_add_explicit(&ring->total_retired, 1u, memory_order_relaxed);
    atomic_store_explicit(&ring->next_retire_frame, frame_id + 1u, memory_order_release);
    atomic_store_explicit(&slot->state, L2_SLOT_FREE, memory_order_release);
    return L2_RING_OK;
}

#else /* ME1_L2_EARLY_CONSUME == 0 */

int l2_scene_ring_init(L2SceneRing *ring) { (void)ring; return L2_RING_DISABLED; }
void l2_scene_ring_close(L2SceneRing *ring) { (void)ring; }
int l2_scene_ring_begin_frame(L2SceneRing *ring, uint64_t frame_id) {
    (void)ring; (void)frame_id; return L2_RING_DISABLED;
}
int l2_scene_ring_publish_slice(L2SceneRing *ring, const L2SceneSlice *slice) {
    (void)ring; (void)slice; return L2_RING_DISABLED;
}
int l2_scene_ring_try_publish_slice(L2SceneRing *ring, const L2SceneSlice *slice) {
    (void)ring; (void)slice; return L2_RING_DISABLED;
}
int l2_scene_ring_add_queries(L2SceneRing *ring, uint64_t frame_id, uint32_t count) {
    (void)ring; (void)frame_id; (void)count; return L2_RING_DISABLED;
}
int l2_scene_ring_resolve_queries(L2SceneRing *ring, uint64_t frame_id, uint32_t count) {
    (void)ring; (void)frame_id; (void)count; return L2_RING_DISABLED;
}
uint32_t l2_scene_ring_queries_pending(const L2SceneRing *ring, uint64_t frame_id) {
    (void)ring; (void)frame_id; return 0u;
}
int l2_scene_ring_publish_flip(L2SceneRing *ring, uint64_t frame_id, uint64_t submit_tsc) {
    (void)ring; (void)frame_id; (void)submit_tsc; return L2_RING_DISABLED;
}
int l2_scene_ring_consume_slice(L2SceneRing *ring, L2SceneSlice *out_slice) {
    (void)ring; (void)out_slice; return L2_RING_DISABLED;
}
int l2_scene_ring_try_consume_slice(L2SceneRing *ring, L2SceneSlice *out_slice) {
    (void)ring; (void)out_slice; return L2_RING_DISABLED;
}
int l2_scene_ring_wait_queries_barrier(L2SceneRing *ring, uint64_t frame_id) {
    (void)ring; (void)frame_id; return L2_RING_DISABLED;
}
int l2_scene_ring_retire_frame(L2SceneRing *ring, uint64_t frame_id) {
    (void)ring; (void)frame_id; return L2_RING_DISABLED;
}

#endif /* ME1_L2_EARLY_CONSUME */
