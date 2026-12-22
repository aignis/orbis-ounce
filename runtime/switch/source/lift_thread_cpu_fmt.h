/* SPDX-License-Identifier: MIT */
#ifndef LIFT_THREAD_CPU_FMT_H
#define LIFT_THREAD_CPU_FMT_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint32_t prev_handle;
    uint64_t prev_ticks;
} LiftThreadTickPrev;

typedef struct {
    int slot;
    uint64_t delta_ms;
    uint64_t delta_ticks;
} LiftThreadCpuDelta;

static inline uint64_t lift_thread_tick_delta(LiftThreadTickPrev *state, uint32_t handle, uint64_t ticks) {
    if (!state || !handle) {
        if (state) { state->prev_handle = 0; state->prev_ticks = 0; }
        return 0;
    }
    uint64_t delta = (state->prev_handle == handle && ticks >= state->prev_ticks)
                     ? (ticks - state->prev_ticks) : 0;
    state->prev_handle = handle;
    state->prev_ticks = ticks;
    return delta;
}

/* A failed read (for example after thread exit) retains the last valid delta.
 * A newly registered handle starts a fresh baseline, never inherits old data. */
static inline uint64_t lift_thread_sample_retained(LiftThreadTickPrev *state, uint64_t *last,
                                                   uint32_t handle, uint64_t ticks, int valid, int final) {
    if (!valid || !handle) return *last;
    if (state->prev_handle != handle || ticks < state->prev_ticks) {
        *last = 0;
        (void)lift_thread_tick_delta(state, handle, ticks);
        return 0;
    }
    uint64_t delta = lift_thread_tick_delta(state, handle, ticks);
    if (!final || delta) *last = delta;
    return *last;
}

static inline uint64_t lift_thread_ticks_to_ms(uint64_t ticks, uint64_t freq_hz) {
    if (!freq_hz) freq_hz = UINT64_C(19200000);
    return (ticks * UINT64_C(1000)) / freq_hz;
}

/* Format per-thread CPU deltas for the SAMPLER line (top-4 guest slots by delta_ticks). */
static inline int lift_thread_cpu_format(char *buf, size_t cap,
                                         uint64_t main_ms, uint64_t cp_ms, uint64_t pend_ms,
                                         const LiftThreadCpuDelta *guests, size_t guest_count) {
    if (!buf || cap == 0) return 0;
    LiftThreadCpuDelta top[4];
    size_t top_n = 0;
    for (size_t i = 0; i < guest_count; i++) {
        if (guests[i].delta_ticks == 0) continue;
        size_t pos = top_n;
        while (pos > 0 && guests[i].delta_ticks > top[pos - 1].delta_ticks) {
            if (pos < 4) top[pos] = top[pos - 1];
            pos--;
        }
        if (pos < 4) {
            top[pos] = guests[i];
            if (top_n < 4) top_n++;
        }
    }
    int n = snprintf(buf, cap, "cpu_main_ms=%llu cpu_cp_ms=%llu cpu_pend_ms=%llu",
                     (unsigned long long)main_ms,
                     (unsigned long long)cp_ms,
                     (unsigned long long)pend_ms);
    if (n < 0 || (size_t)n >= cap) return 0;
    size_t used = (size_t)n;
    if (top_n == 0) {
        int r = snprintf(buf + used, cap - used, " cpu_top=none");
        if (r > 0 && used + (size_t)r < cap) used += (size_t)r;
    } else {
        for (size_t i = 0; i < top_n; i++) {
            int r = snprintf(buf + used, cap - used, "%s%d:%llums",
                             i == 0 ? " cpu_top=t" : ",t",
                             top[i].slot, (unsigned long long)top[i].delta_ms);
            if (r < 0 || used + (size_t)r >= cap) break;
            used += (size_t)r;
        }
    }
    return (int)used;
}
#endif
