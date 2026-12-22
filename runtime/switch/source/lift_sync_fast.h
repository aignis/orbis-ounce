/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef LIFT_SYNC_FAST_H
#define LIFT_SYNC_FAST_H

#include <stdint.h>

#define SYNC_MAX 8192
#define SYNC_TAG 0x5359000000000000ull     /* "SY" in the top bytes: never a guest pointer */
#define SYNC_FREE (-100)

#define SYNC_ST_ACTIVE      (1ull << 63)
#define SYNC_ST_WAITERS     (1ull << 62)
#define SYNC_ST_COUNT_SHIFT 32
#define SYNC_ST_COUNT_MASK  0x3fffffffull

static inline uint64_t lift_sync_pack(int active, int waiters, uint32_t count, int32_t owner) {
    return (active ? SYNC_ST_ACTIVE : 0ull)
         | (waiters ? SYNC_ST_WAITERS : 0ull)
         | (((uint64_t)count & SYNC_ST_COUNT_MASK) << SYNC_ST_COUNT_SHIFT)
         | (uint64_t)(uint32_t)owner;
}

static inline int32_t lift_sync_unpack_owner(uint64_t st) {
    return (int32_t)(uint32_t)st;
}

static inline uint32_t lift_sync_unpack_count(uint64_t st) {
    return (uint32_t)((st >> SYNC_ST_COUNT_SHIFT) & SYNC_ST_COUNT_MASK);
}

static inline uint64_t lift_fast_towctrans_eval(uint64_t rdi, uint64_t rsi) {
    uint32_t c = (uint32_t)rdi & 0xffffu;
    if (__builtin_expect(c < 0x80u, 1)) {
        if (rsi == 2u) return (uint32_t)(c - 'a') <= ('z' - 'a') ? c - 32u : c;
        return (uint32_t)(c - 'A') <= ('Z' - 'A') ? c + 32u : c;
    }
    if (rsi == 2u) return (c >= 0xe0u && c <= 0xfeu && c != 0xf7u) ? c - 32u : c;
    return (c >= 0xc0u && c <= 0xdeu && c != 0xd7u) ? c + 32u : c;
}

/* Uncontended / recursive fast paths; return UINT64_MAX to fall back to sync_lock. */
static inline uint64_t lift_fast_mutex_lock_state(uint64_t *sync_states, int32_t me,
                                                  const uint8_t *guest, uint64_t guest_size, uint64_t rdi) {
    if (!guest || !sync_states || !rdi || (rdi & 7u) || rdi > guest_size - 8u) return UINT64_MAX;
    uint64_t v = __atomic_load_n((const uint64_t *)(const void *)(guest + rdi), __ATOMIC_ACQUIRE);
    if ((v & 0xffff000000000000ull) != SYNC_TAG) return UINT64_MAX;
    int h = (int)(v & 0xffffu);
    if (h <= 0 || h >= SYNC_MAX) return UINT64_MAX;
    uint64_t *stp = &sync_states[h];
    uint64_t st = __atomic_load_n(stp, __ATOMIC_RELAXED);
    for (;;) {
        if (!(st & SYNC_ST_ACTIVE)) return UINT64_MAX;
        int32_t owner = lift_sync_unpack_owner(st);
        if (owner == SYNC_FREE) {
            if (st & SYNC_ST_WAITERS) return UINT64_MAX;
            uint64_t next = lift_sync_pack(1, 0, 1u, me);
            if (__atomic_compare_exchange_n(stp, &st, next, 1, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return 0;
            continue;
        }
        if (owner == me) {
            uint32_t cnt = lift_sync_unpack_count(st);
            if (cnt >= SYNC_ST_COUNT_MASK) return UINT64_MAX;
            uint64_t next = st + (1ull << SYNC_ST_COUNT_SHIFT);
            if (__atomic_compare_exchange_n(stp, &st, next, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                return 0;
            continue;
        }
        return UINT64_MAX;
    }
}

static inline uint64_t lift_fast_mutex_unlock_state(uint64_t *sync_states, int32_t me,
                                                    const uint8_t *guest, uint64_t guest_size, uint64_t rdi) {
    if (!guest || !sync_states || !rdi || (rdi & 7u) || rdi > guest_size - 8u) return UINT64_MAX;
    uint64_t v = __atomic_load_n((const uint64_t *)(const void *)(guest + rdi), __ATOMIC_ACQUIRE);
    if ((v & 0xffff000000000000ull) != SYNC_TAG) return UINT64_MAX;
    int h = (int)(v & 0xffffu);
    if (h <= 0 || h >= SYNC_MAX) return UINT64_MAX;
    uint64_t *stp = &sync_states[h];
    uint64_t st = __atomic_load_n(stp, __ATOMIC_RELAXED);
    for (;;) {
        if (!(st & SYNC_ST_ACTIVE)) return UINT64_MAX;
        if (lift_sync_unpack_owner(st) != me) return UINT64_MAX;
        uint32_t cnt = lift_sync_unpack_count(st);
        if (cnt > 1u) {
            uint64_t next = st - (1ull << SYNC_ST_COUNT_SHIFT);
            if (__atomic_compare_exchange_n(stp, &st, next, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                return 0;
            continue;
        }
        if (st & SYNC_ST_WAITERS) return UINT64_MAX;
        uint64_t next = lift_sync_pack(1, 0, 0u, SYNC_FREE);
        if (__atomic_compare_exchange_n(stp, &st, next, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            return 0;
        if (st & SYNC_ST_WAITERS) return UINT64_MAX;
    }
}

static inline uint64_t lift_fast_mutex_trylock_state(uint64_t *sync_states, int32_t me,
                                                     const uint8_t *guest, uint64_t guest_size,
                                                     uint64_t rdi, uint64_t ebusy) {
    if (!guest || !sync_states || !rdi || (rdi & 7u) || rdi > guest_size - 8u) return UINT64_MAX;
    uint64_t v = __atomic_load_n((const uint64_t *)(const void *)(guest + rdi), __ATOMIC_ACQUIRE);
    if ((v & 0xffff000000000000ull) != SYNC_TAG) return UINT64_MAX;
    int h = (int)(v & 0xffffu);
    if (h <= 0 || h >= SYNC_MAX) return UINT64_MAX;
    uint64_t *stp = &sync_states[h];
    uint64_t st = __atomic_load_n(stp, __ATOMIC_RELAXED);
    for (;;) {
        if (!(st & SYNC_ST_ACTIVE)) return UINT64_MAX;
        int32_t owner = lift_sync_unpack_owner(st);
        if (owner == SYNC_FREE) {
            if (st & SYNC_ST_WAITERS) return UINT64_MAX;
            uint64_t next = lift_sync_pack(1, 0, 1u, me);
            if (__atomic_compare_exchange_n(stp, &st, next, 1, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return 0;
            continue;
        }
        if (owner == me) {
            uint32_t cnt = lift_sync_unpack_count(st);
            if (cnt >= SYNC_ST_COUNT_MASK) return UINT64_MAX;
            uint64_t next = st + (1ull << SYNC_ST_COUNT_SHIFT);
            if (__atomic_compare_exchange_n(stp, &st, next, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                return 0;
            continue;
        }
        return ebusy;
    }
}

#endif
