/*
 * L2 intra-frame pass timing tracker (T4946 / T4949) and
 * L2 early-consume slice bridge validator (T4986 / T4987).
 * Compiled with -mgeneral-regs-only: hook entrypoints make ZERO external calls.
 */
#include <stdint.h>
#include <stdio.h>
#if !defined(__aarch64__)
#include <time.h>
#endif

#ifndef ME1_L2_PASS_TIMING
#define ME1_L2_PASS_TIMING 0
#endif
#ifndef ME1_L2_EARLY_CONSUME
#define ME1_L2_EARLY_CONSUME 0
#endif
#ifndef ME1_L2_EARLY_CONSUME_ACTIVE
#define ME1_L2_EARLY_CONSUME_ACTIVE 0
#endif

#if ME1_L2_EARLY_CONSUME
#include "l2_scene_ring.h"
#endif

extern void __attribute__((weak)) lift_session_log_line(const char *line);

enum {
    L2_SLOT_COUNT = 64,
    L2_PT_EMIT_INTERVAL = 300
};

enum {
    L2_PT_SLOT_FREE = 0,
    L2_PT_SLOT_INIT = 1,
    L2_PT_SLOT_READY = 2,
    L2_PT_SLOT_CONSUMING = 3
};

#if ME1_L2_PASS_TIMING
enum {
    L2_MAX_SETRT_TIMESTAMPS = 512,
    L2_HIST_BINS = 8,
    L2_FIRST_EMIT_SUBMIT = 60,
    L2_EMIT_INTERVAL = 300
};
#endif

typedef struct L2DcbSlot {
    uint32_t state;
    uint32_t pad0;
    uint64_t dcb_base;
    uint64_t t_last;
#if ME1_L2_PASS_TIMING
    uint32_t n_ab30;
    uint32_t n_b260;
    uint32_t n_6500;
    uint32_t n_setrt_stored;
    uint64_t t_first;
    uint64_t t_last_end;
    uint64_t setrt_times[L2_MAX_SETRT_TIMESTAMPS];
#endif
#if ME1_L2_EARLY_CONSUME
    uint64_t ec_frame_id;
    uint32_t ec_prev_dw;
    uint32_t ec_slice_idx;
    uint32_t ec_early_slices;
    uint32_t ec_drops;
    uint8_t ec_bad;
    uint8_t ec_pad[3];
    L2SceneRing ec_ring;
#endif
} L2DcbSlot;

static L2DcbSlot g_slots[L2_SLOT_COUNT];
static volatile int g_stats_lock = 0;

static inline uint64_t read_cntpct(void) {
#if defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static inline uint64_t read_cntfrq(void) {
#if defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v ? v : 19200000ULL;
#else
    return 1000000000ULL;
#endif
}

static inline void l2_ec_cpu_yield(void) {
#if defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("pause" ::: "memory");
#else
    atomic_signal_fence(memory_order_seq_cst);
#endif
}

static inline int is_guest_ptr(uint64_t p) {
    return p > 0x10000ULL && p < 0x10000000000ULL;
}

static uint64_t read_current_dcb_info(uintptr_t membase, uint64_t tls_off, uint64_t *out_cmd) {
    if (!membase || !is_guest_ptr(tls_off)) return 0;
    uint64_t tls_ptr = *(const volatile uint64_t *)(membase + tls_off);
    if (!is_guest_ptr(tls_ptr) || tls_ptr < 8ULL) return 0;
    uint64_t ctx = *(const volatile uint64_t *)(membase + (uintptr_t)(tls_ptr - 8ULL));
    if (!is_guest_ptr(ctx)) return 0;
    uint64_t dcb = *(const volatile uint64_t *)(membase + (uintptr_t)(ctx + 0x209e8ULL));
    if (!is_guest_ptr(dcb)) return 0;
    uint64_t dcb_base = *(const volatile uint64_t *)(membase + (uintptr_t)dcb);
    if (!is_guest_ptr(dcb_base)) return 0;
    if (out_cmd) {
        *out_cmd = *(const volatile uint64_t *)(membase + (uintptr_t)(dcb + 0x10ULL));
    }
    return dcb_base;
}

static inline uint32_t hash_dcb(uint64_t base) {
    uint64_t x = base * 0x9e3779b97f4a7c15ULL;
    return (uint32_t)((x ^ (x >> 32)) & (L2_SLOT_COUNT - 1));
}

static void lock_stats(void) {
    while (__atomic_exchange_n(&g_stats_lock, 1, __ATOMIC_ACQUIRE) != 0) {
    }
}

static void unlock_stats(void) {
    __atomic_store_n(&g_stats_lock, 0, __ATOMIC_RELEASE);
}

static inline uint64_t ticks_to_us(uint64_t ticks, uint64_t freq) {
    return (ticks * 1000000ULL) / freq;
}

#if ME1_L2_PASS_TIMING
typedef struct L2UsDist {
    uint64_t count;
    uint64_t sum_us;
    uint64_t min_us;
    uint64_t max_us;
    uint64_t bins[L2_HIST_BINS]; /* <100, <500, <1k, <3k, <8k, <16k, <32k, >=32k */
} L2UsDist;

typedef struct L2CountDist {
    uint64_t count;
    uint64_t sum;
    uint32_t min_val;
    uint32_t max_val;
} L2CountDist;

typedef struct L2WindowStats {
    uint64_t submits_total;
    uint64_t submits_matched;
    uint64_t submits_no_match;
    uint64_t hook_ab30_calls;
    uint64_t hook_b260_calls;
    uint64_t hook_6500_calls;
    uint64_t hook_no_dcb;
    uint64_t hook_table_evict;
    L2UsDist dt_first_close;
    L2UsDist dt_mid_close;
    L2UsDist dt_last_end;
    L2CountDist setrt_cnt;
    L2CountDist ab30_cnt;
    L2CountDist b260_cnt;
    L2CountDist end6500_cnt;
} L2WindowStats;

static int g_close_emitted = 0;
static uint64_t g_win_id = 0;

static volatile uint64_t g_hook_ab30_calls = 0;
static volatile uint64_t g_hook_b260_calls = 0;
static volatile uint64_t g_hook_6500_calls = 0;
static volatile uint64_t g_hook_no_dcb = 0;
static volatile uint64_t g_hook_table_evict = 0;

static uint64_t g_prev_hook_ab30 = 0;
static uint64_t g_prev_hook_b260 = 0;
static uint64_t g_prev_hook_6500 = 0;
static uint64_t g_prev_hook_no_dcb = 0;
static uint64_t g_prev_hook_evict = 0;

static L2WindowStats g_win;
static L2WindowStats g_tot;
#endif

#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
typedef struct L2EcWindowStats {
    uint64_t subs;
    uint64_t slices;
    uint64_t ok_subs;
    uint64_t bad_subs;
    uint64_t early_dw;
    uint64_t total_dw;
    uint64_t first_lead_sum_us;
    uint64_t first_lead_cnt;
    uint64_t mid_lead_sum_us;
    uint64_t mid_lead_cnt;
    uint64_t drops;
} L2EcWindowStats;

static uint64_t g_ec_seq = 0;
static volatile uint64_t g_ec_hook_drops = 0;
static uint64_t g_ec_prev_drops = 0;
static uint64_t g_ec_total_subs = 0;
static int g_ec_close_emitted = 0;
static L2EcWindowStats g_ec_win;

static void ec_reset_window(L2EcWindowStats *w) {
    volatile uint8_t *p = (volatile uint8_t *)w;
    for (unsigned long i = 0; i < sizeof(*w); ++i) {
        p[i] = 0;
    }
}

static void ec_emit_window(const L2EcWindowStats *w) {
    if (!lift_session_log_line) return;
    char buf[512];
    uint64_t pct_early = w->total_dw ? ((w->early_dw * 100ULL) / w->total_dw) : 0ULL;
    uint64_t first_lead_us = w->first_lead_cnt ? (w->first_lead_sum_us / w->first_lead_cnt) : 0ULL;
    uint64_t mid_lead_us = w->mid_lead_cnt ? (w->mid_lead_sum_us / w->mid_lead_cnt) : 0ULL;
    int n = snprintf(buf, sizeof(buf),
        "[L2_EARLY_CONSUME] subs=%llu slices=%llu ok_subs=%llu bad_subs=%llu "
        "pct_early=%llu first_lead_us=%llu mid_lead_us=%llu drops=%llu",
        (unsigned long long)w->subs,
        (unsigned long long)w->slices,
        (unsigned long long)w->ok_subs,
        (unsigned long long)w->bad_subs,
        (unsigned long long)pct_early,
        (unsigned long long)first_lead_us,
        (unsigned long long)mid_lead_us,
        (unsigned long long)w->drops);
    if (n > 0 && n < (int)sizeof(buf)) lift_session_log_line(buf);
}
#endif

static void init_slot_fields(L2DcbSlot *s, uint64_t dcb_base, uint64_t now) {
    s->dcb_base = dcb_base;
    s->t_last = now;
#if ME1_L2_PASS_TIMING
    s->n_ab30 = 0;
    s->n_b260 = 0;
    s->n_6500 = 0;
    s->n_setrt_stored = 0;
    s->t_first = now;
    s->t_last_end = 0;
#endif
#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
    uint64_t fid = __atomic_add_fetch(&g_ec_seq, 1ULL, __ATOMIC_RELAXED);
    s->ec_frame_id = fid;
    s->ec_prev_dw = 0;
    s->ec_slice_idx = 0;
    s->ec_early_slices = 0;
    s->ec_drops = 0;
    s->ec_bad = 0;
    l2_scene_ring_init(&s->ec_ring);
    if (l2_scene_ring_begin_frame(&s->ec_ring, fid) != L2_RING_OK) {
        s->ec_bad = 1;
    }
#endif
}

static L2DcbSlot *acquire_slot_for_hook(uint64_t dcb_base, uint64_t now) {
    uint32_t start = hash_dcb(dcb_base);

    /* Fast path: find an existing READY slot for this DCB base. */
    for (uint32_t i = 0; i < L2_SLOT_COUNT; ++i) {
        L2DcbSlot *s = &g_slots[(start + i) & (L2_SLOT_COUNT - 1)];
        uint32_t st = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
        if (st == L2_PT_SLOT_READY && s->dcb_base == dcb_base) {
            return s;
        }
    }

    /* Claim a FREE slot. */
    for (uint32_t i = 0; i < L2_SLOT_COUNT; ++i) {
        L2DcbSlot *s = &g_slots[(start + i) & (L2_SLOT_COUNT - 1)];
        uint32_t expected = L2_PT_SLOT_FREE;
        if (__atomic_compare_exchange_n(&s->state, &expected, L2_PT_SLOT_INIT,
                                        0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            init_slot_fields(s, dcb_base, now);
            __atomic_store_n(&s->state, L2_PT_SLOT_READY, __ATOMIC_RELEASE);
            return s;
        }
    }

    /* Table full: evict the stalest READY slot. */
    uint32_t victim_idx = 0;
    uint64_t oldest_t = UINT64_MAX;
    for (uint32_t i = 0; i < L2_SLOT_COUNT; ++i) {
        L2DcbSlot *s = &g_slots[i];
        uint32_t st = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
        if (st == L2_PT_SLOT_READY && s->t_last < oldest_t) {
            oldest_t = s->t_last;
            victim_idx = i;
        }
    }
    L2DcbSlot *v = &g_slots[victim_idx];
    uint32_t expected = L2_PT_SLOT_READY;
    if (__atomic_compare_exchange_n(&v->state, &expected, L2_PT_SLOT_INIT,
                                    0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
#if ME1_L2_PASS_TIMING
        __atomic_fetch_add(&g_hook_table_evict, 1ULL, __ATOMIC_RELAXED);
#endif
#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
        uint64_t lost = v->ec_early_slices ? (uint64_t)v->ec_early_slices : 1ULL;
        __atomic_fetch_add(&g_ec_hook_drops, lost, __ATOMIC_RELAXED);
#endif
        init_slot_fields(v, dcb_base, now);
        __atomic_store_n(&v->state, L2_PT_SLOT_READY, __ATOMIC_RELEASE);
        return v;
    }
    return 0;
}

static void record_setrt_event(uintptr_t membase, uint64_t tls_off, int is_b260) {
    uint64_t now = read_cntpct();
#if ME1_L2_PASS_TIMING
    if (is_b260) {
        __atomic_fetch_add(&g_hook_b260_calls, 1ULL, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&g_hook_ab30_calls, 1ULL, __ATOMIC_RELAXED);
    }
#else
    (void)is_b260;
#endif
    uint64_t dcb_cmd = 0;
    uint64_t dcb_base = read_current_dcb_info(membase, tls_off, &dcb_cmd);
    if (!dcb_base) {
#if ME1_L2_PASS_TIMING
        __atomic_fetch_add(&g_hook_no_dcb, 1ULL, __ATOMIC_RELAXED);
#endif
        return;
    }
    L2DcbSlot *s = acquire_slot_for_hook(dcb_base, now);
    if (!s) return;

#if ME1_L2_PASS_TIMING
    if (is_b260) {
        __atomic_fetch_add(&s->n_b260, 1U, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&s->n_ab30, 1U, __ATOMIC_RELAXED);
    }
    uint32_t idx = __atomic_fetch_add(&s->n_setrt_stored, 1U, __ATOMIC_RELAXED);
    if (idx < L2_MAX_SETRT_TIMESTAMPS) {
        s->setrt_times[idx] = now;
    }
#endif

#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
    if (dcb_cmd < dcb_base) {
        s->ec_bad = 1;
        s->ec_drops++;
        __atomic_fetch_add(&g_ec_hook_drops, 1ULL, __ATOMIC_RELAXED);
    } else {
        uint64_t delta = dcb_cmd - dcb_base;
        if ((delta & 3ULL) != 0 || delta > 0x10000000ULL) {
            s->ec_bad = 1;
            s->ec_drops++;
            __atomic_fetch_add(&g_ec_hook_drops, 1ULL, __ATOMIC_RELAXED);
        } else {
            uint32_t cur_dw = (uint32_t)(delta >> 2);
            if (cur_dw < s->ec_prev_dw) {
                s->ec_bad = 1;
                s->ec_drops++;
                __atomic_fetch_add(&g_ec_hook_drops, 1ULL, __ATOMIC_RELAXED);
            } else if (cur_dw > s->ec_prev_dw) {
                L2SceneSlice sl;
                sl.frame_id = s->ec_frame_id;
                sl.slice_idx = s->ec_slice_idx;
                sl.kind = L2_SLICE_PASS_DRAW;
                sl.flags = L2_SLICE_FLAG_END_OF_PASS;
                sl.slot_idx = 0;
                sl.dcb_offset = (uint64_t)s->ec_prev_dw * 4ULL;
                sl.dcb_bytes = (uint64_t)(cur_dw - s->ec_prev_dw) * 4ULL;
                sl.submit_tsc = now;
                if (l2_scene_ring_try_publish_slice(&s->ec_ring, &sl) == L2_RING_OK) {
                    s->ec_prev_dw = cur_dw;
                    s->ec_slice_idx++;
                    s->ec_early_slices++;
                } else {
                    s->ec_drops++;
                    __atomic_fetch_add(&g_ec_hook_drops, 1ULL, __ATOMIC_RELAXED);
                }
            }
        }
    }
#elif ME1_L2_EARLY_CONSUME_ACTIVE
    {
        extern void me1_l2_ec_act_on_setrt(uintptr_t membase, uint64_t dcb_base, uint64_t dcb_cmd, uint64_t now);
        me1_l2_ec_act_on_setrt(membase, dcb_base, dcb_cmd, now);
    }
#endif

    __atomic_store_n(&s->t_last, now, __ATOMIC_RELAXED);
}

void l2_pass_timing_on_ab30(uintptr_t membase, uint64_t tls_off) {
    record_setrt_event(membase, tls_off, 0);
}

void l2_pass_timing_on_b260(uintptr_t membase, uint64_t tls_off) {
    record_setrt_event(membase, tls_off, 1);
}

void l2_pass_timing_on_6500(uintptr_t membase, uint64_t tls_off) {
#if ME1_L2_PASS_TIMING
    uint64_t now = read_cntpct();
    __atomic_fetch_add(&g_hook_6500_calls, 1ULL, __ATOMIC_RELAXED);
    uint64_t dcb_base = read_current_dcb_info(membase, tls_off, 0);
    if (!dcb_base) {
        __atomic_fetch_add(&g_hook_no_dcb, 1ULL, __ATOMIC_RELAXED);
        return;
    }
    L2DcbSlot *s = acquire_slot_for_hook(dcb_base, now);
    if (!s) return;

    __atomic_fetch_add(&s->n_6500, 1U, __ATOMIC_RELAXED);
    __atomic_store_n(&s->t_last_end, now, __ATOMIC_RELAXED);
    __atomic_store_n(&s->t_last, now, __ATOMIC_RELAXED);
#else
    (void)membase;
    (void)tls_off;
#endif
}

#if ME1_L2_PASS_TIMING
static void dist_add(L2UsDist *d, uint64_t us) {
    if (d->count == 0) {
        d->min_us = us;
        d->max_us = us;
    } else {
        if (us < d->min_us) d->min_us = us;
        if (us > d->max_us) d->max_us = us;
    }
    d->count++;
    d->sum_us += us;

    uint32_t bin = 7;
    if (us < 100ULL) bin = 0;
    else if (us < 500ULL) bin = 1;
    else if (us < 1000ULL) bin = 2;
    else if (us < 3000ULL) bin = 3;
    else if (us < 8000ULL) bin = 4;
    else if (us < 16000ULL) bin = 5;
    else if (us < 32000ULL) bin = 6;
    d->bins[bin]++;
}

static void count_add(L2CountDist *c, uint32_t val) {
    if (c->count == 0) {
        c->min_val = val;
        c->max_val = val;
    } else {
        if (val < c->min_val) c->min_val = val;
        if (val > c->max_val) c->max_val = val;
    }
    c->count++;
    c->sum += val;
}

static void reset_window(L2WindowStats *w) {
    uint8_t *p = (uint8_t *)w;
    for (unsigned long i = 0; i < sizeof(*w); ++i) {
        p[i] = 0;
    }
}

static void emit_stats_line(const char *tag, uint64_t id, const L2WindowStats *w, int final_flag) {
    (void)final_flag;
    if (!lift_session_log_line) return;

    char buf[1024];
    uint64_t fc_avg = w->dt_first_close.count ? (w->dt_first_close.sum_us / w->dt_first_close.count) : 0;
    uint64_t mc_avg = w->dt_mid_close.count ? (w->dt_mid_close.sum_us / w->dt_mid_close.count) : 0;
    uint64_t le_avg = w->dt_last_end.count ? (w->dt_last_end.sum_us / w->dt_last_end.count) : 0;

    uint64_t sr_avg_x10 = w->setrt_cnt.count ? ((w->setrt_cnt.sum * 10ULL) / w->setrt_cnt.count) : 0;
    uint64_t ab_avg_x10 = w->ab30_cnt.count ? ((w->ab30_cnt.sum * 10ULL) / w->ab30_cnt.count) : 0;
    uint64_t b2_avg_x10 = w->b260_cnt.count ? ((w->b260_cnt.sum * 10ULL) / w->b260_cnt.count) : 0;
    uint64_t e6_avg_x10 = w->end6500_cnt.count ? ((w->end6500_cnt.sum * 10ULL) / w->end6500_cnt.count) : 0;

    int n = snprintf(buf, sizeof(buf),
        "[L2_PASS_TIMING] %s=%llu sub=%llu match=%llu nomatch=%llu "
        "hooks=(ab30:%llu,b260:%llu,e6500:%llu,nodcb:%llu,evict:%llu) "
        "per_sub=(setrt:%llu.%llu[%u..%u],n_ab30:%llu.%llu[%u..%u],n_b260:%llu.%llu[%u..%u],n_6500:%llu.%llu[%u..%u]) "
        "dt_first_close_us=(n:%llu,avg:%llu,min:%llu,max:%llu,h:%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu) "
        "dt_mid_close_us=(n:%llu,avg:%llu,min:%llu,max:%llu,h:%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu) "
        "dt_last_end_us=(n:%llu,avg:%llu,min:%llu,max:%llu,h:%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu)",
        tag, (unsigned long long)id,
        (unsigned long long)w->submits_total,
        (unsigned long long)w->submits_matched,
        (unsigned long long)w->submits_no_match,
        (unsigned long long)w->hook_ab30_calls,
        (unsigned long long)w->hook_b260_calls,
        (unsigned long long)w->hook_6500_calls,
        (unsigned long long)w->hook_no_dcb,
        (unsigned long long)w->hook_table_evict,
        (unsigned long long)(sr_avg_x10 / 10ULL), (unsigned long long)(sr_avg_x10 % 10ULL),
        w->setrt_cnt.min_val, w->setrt_cnt.max_val,
        (unsigned long long)(ab_avg_x10 / 10ULL), (unsigned long long)(ab_avg_x10 % 10ULL),
        w->ab30_cnt.min_val, w->ab30_cnt.max_val,
        (unsigned long long)(b2_avg_x10 / 10ULL), (unsigned long long)(b2_avg_x10 % 10ULL),
        w->b260_cnt.min_val, w->b260_cnt.max_val,
        (unsigned long long)(e6_avg_x10 / 10ULL), (unsigned long long)(e6_avg_x10 % 10ULL),
        w->end6500_cnt.min_val, w->end6500_cnt.max_val,
        (unsigned long long)w->dt_first_close.count,
        (unsigned long long)fc_avg,
        (unsigned long long)w->dt_first_close.min_us,
        (unsigned long long)w->dt_first_close.max_us,
        (unsigned long long)w->dt_first_close.bins[0],
        (unsigned long long)w->dt_first_close.bins[1],
        (unsigned long long)w->dt_first_close.bins[2],
        (unsigned long long)w->dt_first_close.bins[3],
        (unsigned long long)w->dt_first_close.bins[4],
        (unsigned long long)w->dt_first_close.bins[5],
        (unsigned long long)w->dt_first_close.bins[6],
        (unsigned long long)w->dt_first_close.bins[7],
        (unsigned long long)w->dt_mid_close.count,
        (unsigned long long)mc_avg,
        (unsigned long long)w->dt_mid_close.min_us,
        (unsigned long long)w->dt_mid_close.max_us,
        (unsigned long long)w->dt_mid_close.bins[0],
        (unsigned long long)w->dt_mid_close.bins[1],
        (unsigned long long)w->dt_mid_close.bins[2],
        (unsigned long long)w->dt_mid_close.bins[3],
        (unsigned long long)w->dt_mid_close.bins[4],
        (unsigned long long)w->dt_mid_close.bins[5],
        (unsigned long long)w->dt_mid_close.bins[6],
        (unsigned long long)w->dt_mid_close.bins[7],
        (unsigned long long)w->dt_last_end.count,
        (unsigned long long)le_avg,
        (unsigned long long)w->dt_last_end.min_us,
        (unsigned long long)w->dt_last_end.max_us,
        (unsigned long long)w->dt_last_end.bins[0],
        (unsigned long long)w->dt_last_end.bins[1],
        (unsigned long long)w->dt_last_end.bins[2],
        (unsigned long long)w->dt_last_end.bins[3],
        (unsigned long long)w->dt_last_end.bins[4],
        (unsigned long long)w->dt_last_end.bins[5],
        (unsigned long long)w->dt_last_end.bins[6],
        (unsigned long long)w->dt_last_end.bins[7]);
    if (n > 0 && n < (int)sizeof(buf)) lift_session_log_line(buf);
}

static void sync_hook_deltas_locked(void) {
    uint64_t ab30 = __atomic_load_n(&g_hook_ab30_calls, __ATOMIC_RELAXED);
    uint64_t b260 = __atomic_load_n(&g_hook_b260_calls, __ATOMIC_RELAXED);
    uint64_t e6500 = __atomic_load_n(&g_hook_6500_calls, __ATOMIC_RELAXED);
    uint64_t nodcb = __atomic_load_n(&g_hook_no_dcb, __ATOMIC_RELAXED);
    uint64_t evict = __atomic_load_n(&g_hook_table_evict, __ATOMIC_RELAXED);

    uint64_t d_ab30 = ab30 - g_prev_hook_ab30;
    uint64_t d_b260 = b260 - g_prev_hook_b260;
    uint64_t d_6500 = e6500 - g_prev_hook_6500;
    uint64_t d_nodcb = nodcb - g_prev_hook_no_dcb;
    uint64_t d_evict = evict - g_prev_hook_evict;

    g_prev_hook_ab30 = ab30;
    g_prev_hook_b260 = b260;
    g_prev_hook_6500 = e6500;
    g_prev_hook_no_dcb = nodcb;
    g_prev_hook_evict = evict;

    g_win.hook_ab30_calls += d_ab30;
    g_win.hook_b260_calls += d_b260;
    g_win.hook_6500_calls += d_6500;
    g_win.hook_no_dcb += d_nodcb;
    g_win.hook_table_evict += d_evict;

    g_tot.hook_ab30_calls = ab30;
    g_tot.hook_b260_calls = b260;
    g_tot.hook_6500_calls = e6500;
    g_tot.hook_no_dcb = nodcb;
    g_tot.hook_table_evict = evict;
}

void me1_l2_pass_timing_on_submit(const uint64_t *dcb_addrs, uint32_t nd, uint64_t t_submit) {
    uint64_t freq = read_cntfrq();
    uint32_t sub_ab30 = 0;
    uint32_t sub_b260 = 0;
    uint32_t sub_6500 = 0;
    uint32_t matched = 0;
    int has_first_close = 0;
    int has_mid_close = 0;
    int has_last_end = 0;
    uint64_t t_first_close = UINT64_MAX;
    uint64_t t_mid_close = 0;
    uint64_t t_last_end = 0;

    for (uint32_t i = 0; i < nd; ++i) {
        uint64_t base = dcb_addrs[i];
        if (!base) continue;
        uint32_t start = hash_dcb(base);
        for (uint32_t j = 0; j < L2_SLOT_COUNT; ++j) {
            L2DcbSlot *s = &g_slots[(start + j) & (L2_SLOT_COUNT - 1)];
            uint32_t expected = L2_PT_SLOT_READY;
            if (s->dcb_base == base &&
                __atomic_compare_exchange_n(&s->state, &expected, L2_PT_SLOT_CONSUMING,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                matched++;
                uint32_t ab30 = s->n_ab30;
                uint32_t b260 = s->n_b260;
                uint32_t e6500 = s->n_6500;
                uint32_t stored = s->n_setrt_stored;
                if (stored > L2_MAX_SETRT_TIMESTAMPS) stored = L2_MAX_SETRT_TIMESTAMPS;

                sub_ab30 += ab30;
                sub_b260 += b260;
                sub_6500 += e6500;

                if (s->t_last_end > 0 && s->t_last_end <= t_submit) {
                    if (!has_last_end || s->t_last_end > t_last_end) {
                        t_last_end = s->t_last_end;
                        has_last_end = 1;
                    }
                }

                if (stored >= 2) {
                    /* First pass closes when the 2nd SetRT/M fires; mid pass at stored/2. */
                    uint64_t fc = s->setrt_times[1];
                    uint64_t mc = s->setrt_times[stored >> 1];
                    if (fc <= t_submit && (!has_first_close || fc < t_first_close)) {
                        t_first_close = fc;
                        has_first_close = 1;
                    }
                    if (mc <= t_submit && (!has_mid_close || mc > t_mid_close)) {
                        t_mid_close = mc;
                        has_mid_close = 1;
                    }
                } else if (stored == 1) {
                    uint64_t fc = (s->t_last_end >= s->setrt_times[0] && s->t_last_end <= t_submit)
                                      ? s->t_last_end
                                      : s->setrt_times[0];
                    if (fc <= t_submit && (!has_first_close || fc < t_first_close)) {
                        t_first_close = fc;
                        has_first_close = 1;
                    }
                    if (fc <= t_submit && (!has_mid_close || fc > t_mid_close)) {
                        t_mid_close = fc;
                        has_mid_close = 1;
                    }
                }

                s->dcb_base = 0;
                __atomic_store_n(&s->state, L2_PT_SLOT_FREE, __ATOMIC_RELEASE);
                break;
            }
        }
    }

    lock_stats();
    sync_hook_deltas_locked();
    g_win.submits_total++;
    g_tot.submits_total++;

    if (matched > 0) {
        uint32_t sub_setrt = sub_ab30 + sub_b260;
        g_win.submits_matched++;
        g_tot.submits_matched++;
        count_add(&g_win.setrt_cnt, sub_setrt);
        count_add(&g_tot.setrt_cnt, sub_setrt);
        count_add(&g_win.ab30_cnt, sub_ab30);
        count_add(&g_tot.ab30_cnt, sub_ab30);
        count_add(&g_win.b260_cnt, sub_b260);
        count_add(&g_tot.b260_cnt, sub_b260);
        count_add(&g_win.end6500_cnt, sub_6500);
        count_add(&g_tot.end6500_cnt, sub_6500);

        if (has_first_close && t_submit >= t_first_close) {
            uint64_t us = ticks_to_us(t_submit - t_first_close, freq);
            dist_add(&g_win.dt_first_close, us);
            dist_add(&g_tot.dt_first_close, us);
        }
        if (has_mid_close && t_submit >= t_mid_close) {
            uint64_t us = ticks_to_us(t_submit - t_mid_close, freq);
            dist_add(&g_win.dt_mid_close, us);
            dist_add(&g_tot.dt_mid_close, us);
        }
        if (has_last_end && t_submit >= t_last_end) {
            uint64_t us = ticks_to_us(t_submit - t_last_end, freq);
            dist_add(&g_win.dt_last_end, us);
            dist_add(&g_tot.dt_last_end, us);
        }
    } else {
        g_win.submits_no_match++;
        g_tot.submits_no_match++;
    }

    if (g_tot.submits_total == L2_FIRST_EMIT_SUBMIT ||
        (g_tot.submits_total > L2_FIRST_EMIT_SUBMIT &&
         ((g_tot.submits_total - L2_FIRST_EMIT_SUBMIT) % L2_EMIT_INTERVAL) == 0)) {
        g_win_id++;
        emit_stats_line("win", g_win_id, &g_win, 0);
        reset_window(&g_win);
    }
    unlock_stats();
}

void me1_l2_pass_timing_on_close(void) {
    lock_stats();
    if (!g_close_emitted) {
        g_close_emitted = 1;
        sync_hook_deltas_locked();
        emit_stats_line("close", g_tot.submits_total, &g_tot, 1);
    }
    unlock_stats();
}
#endif /* ME1_L2_PASS_TIMING */

#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
static int ec_validate_and_drain_slot(L2DcbSlot *s, uint32_t total_dw, uint64_t t_submit,
                                      uint64_t *out_slices, uint64_t *out_early_dw,
                                      uint64_t *out_first_tsc, uint64_t *out_mid_tsc) {
    uint64_t total_bytes = (uint64_t)total_dw * 4ULL;
    uint32_t early_slices = s->ec_early_slices;
    uint32_t early_dw = s->ec_prev_dw;
    int valid = (!s->ec_bad && s->ec_drops == 0 && early_dw <= total_dw);

    if (valid && total_dw > early_dw) {
        L2SceneSlice tail_sl;
        tail_sl.frame_id = s->ec_frame_id;
        tail_sl.slice_idx = s->ec_slice_idx;
        tail_sl.kind = L2_SLICE_PASS_DRAW;
        tail_sl.flags = L2_SLICE_FLAG_END_OF_PASS;
        tail_sl.slot_idx = 0;
        tail_sl.dcb_offset = (uint64_t)early_dw * 4ULL;
        tail_sl.dcb_bytes = (uint64_t)(total_dw - early_dw) * 4ULL;
        tail_sl.submit_tsc = t_submit;
        if (l2_scene_ring_try_publish_slice(&s->ec_ring, &tail_sl) == L2_RING_OK) {
            s->ec_slice_idx++;
        } else {
            valid = 0;
            __atomic_fetch_add(&g_ec_hook_drops, 1ULL, __ATOMIC_RELAXED);
        }
    }

    int flip_pushed = 0;
    if (valid) {
        uint64_t r_tail = __atomic_load_n(&s->ec_ring.tail, __ATOMIC_RELAXED);
        uint64_t r_head = __atomic_load_n(&s->ec_ring.head, __ATOMIC_RELAXED);
        if ((r_tail - r_head) < L2_SCENE_RING_SLICE_CAP) {
            if (l2_scene_ring_publish_flip(&s->ec_ring, s->ec_frame_id, t_submit) == L2_RING_OK) {
                flip_pushed = 1;
            } else {
                valid = 0;
            }
        } else {
            valid = 0;
            __atomic_fetch_add(&g_ec_hook_drops, 1ULL, __ATOMIC_RELAXED);
        }
    }

    uint64_t cursor_bytes = 0;
    uint32_t consumed_draw = 0;
    int saw_flip = 0;
    L2SceneSlice out;
    while (l2_scene_ring_try_consume_slice(&s->ec_ring, &out) == L2_RING_OK) {
        if (out.kind == L2_SLICE_FLIP) {
            if (saw_flip || out.frame_id != s->ec_frame_id) {
                valid = 0;
            }
            saw_flip = 1;
        } else {
            if (saw_flip || out.frame_id != s->ec_frame_id) {
                valid = 0;
            }
            if (out.dcb_bytes == 0 || ((out.dcb_offset | out.dcb_bytes) & 3ULL) != 0) {
                valid = 0;
            }
            if (out.dcb_offset != cursor_bytes) {
                valid = 0;
            }
            if (out.dcb_bytes > total_bytes - cursor_bytes) {
                valid = 0;
            } else {
                cursor_bytes += out.dcb_bytes;
            }
            if (consumed_draw < early_slices) {
                if (consumed_draw == 0) {
                    *out_first_tsc = out.submit_tsc;
                }
                if (consumed_draw == (early_slices >> 1)) {
                    *out_mid_tsc = out.submit_tsc;
                }
            }
            consumed_draw++;
        }
    }

    if (cursor_bytes != total_bytes) {
        valid = 0;
    }
    if (!flip_pushed || !saw_flip) {
        valid = 0;
        l2_scene_ring_close(&s->ec_ring);
    } else {
        /* Guarantee bounded, spin-free retirement on the submit thread. */
        uint32_t rslot_idx = (uint32_t)(s->ec_frame_id % (uint64_t)L2_SCENE_RING_FRAME_SLOTS);
        L2SceneFrameSlot *rslot = &s->ec_ring.slots[rslot_idx];
        int ready_to_retire =
            (atomic_load_explicit(&s->ec_ring.next_retire_frame, memory_order_acquire) == s->ec_frame_id) &&
            (atomic_load_explicit(&rslot->state, memory_order_acquire) != L2_SLOT_FREE) &&
            (rslot->frame_id == s->ec_frame_id) &&
            (atomic_load_explicit(&rslot->flip_requested, memory_order_acquire) != 0u) &&
            (atomic_load_explicit(&rslot->slices_consumed, memory_order_acquire) >=
             atomic_load_explicit(&rslot->slices_published, memory_order_acquire)) &&
            (atomic_load_explicit(&rslot->queries_pending, memory_order_acquire) == 0u);
        if (!ready_to_retire ||
            l2_scene_ring_retire_frame(&s->ec_ring, s->ec_frame_id) != L2_RING_OK) {
            valid = 0;
            l2_scene_ring_close(&s->ec_ring);
        }
    }

    *out_slices += consumed_draw;
    *out_early_dw += (early_dw <= total_dw) ? (uint64_t)early_dw : (uint64_t)total_dw;
    return valid;
}

void me1_l2_early_consume_on_submit(const uint64_t *dcb_addrs, const uint32_t *dcb_dwords,
                                    uint32_t nd, uint64_t t_submit) {
    uint64_t freq = read_cntfrq();
    uint64_t sub_slices = 0;
    uint64_t sub_early_dw = 0;
    uint64_t sub_total_dw = 0;
    int sub_ok = (nd > 0) ? 1 : 0;
    int has_first = 0;
    int has_mid = 0;
    uint64_t t_first = UINT64_MAX;
    uint64_t t_mid = 0;

    for (uint32_t i = 0; i < nd; ++i) {
        uint64_t base = dcb_addrs[i];
        uint32_t total_dw = dcb_dwords[i];
        if (!base || total_dw == 0) {
            sub_ok = 0;
            continue;
        }
        sub_total_dw += (uint64_t)total_dw;

        L2DcbSlot *matched_slot = 0;
        uint32_t start = hash_dcb(base);
        for (uint32_t j = 0; j < L2_SLOT_COUNT; ++j) {
            L2DcbSlot *s = &g_slots[(start + j) & (L2_SLOT_COUNT - 1)];
            uint32_t expected = L2_PT_SLOT_READY;
            if (s->dcb_base == base &&
                __atomic_compare_exchange_n(&s->state, &expected, L2_PT_SLOT_CONSUMING,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                matched_slot = s;
                break;
            }
        }

        if (matched_slot) {
            uint64_t first_tsc = 0;
            uint64_t mid_tsc = 0;
            if (!ec_validate_and_drain_slot(matched_slot, total_dw, t_submit,
                                            &sub_slices, &sub_early_dw,
                                            &first_tsc, &mid_tsc)) {
                sub_ok = 0;
            }
            if (first_tsc > 0 && first_tsc <= t_submit && (!has_first || first_tsc < t_first)) {
                t_first = first_tsc;
                has_first = 1;
            }
            if (mid_tsc > 0 && mid_tsc <= t_submit && (!has_mid || mid_tsc > t_mid)) {
                t_mid = mid_tsc;
                has_mid = 1;
            }
            matched_slot->dcb_base = 0;
            __atomic_store_n(&matched_slot->state, L2_PT_SLOT_FREE, __ATOMIC_RELEASE);
        } else {
            /* No SetRT hooks observed for this DCB: single whole-DCB slice at submit. */
            sub_slices += 1ULL;
        }
    }

    lock_stats();
    uint64_t drops_now = __atomic_load_n(&g_ec_hook_drops, __ATOMIC_RELAXED);
    uint64_t d_drops = drops_now - g_ec_prev_drops;
    g_ec_prev_drops = drops_now;

    g_ec_total_subs++;
    g_ec_win.subs++;
    g_ec_win.slices += sub_slices;
    if (sub_ok) {
        g_ec_win.ok_subs++;
    } else {
        g_ec_win.bad_subs++;
    }
    g_ec_win.early_dw += sub_early_dw;
    g_ec_win.total_dw += sub_total_dw;
    g_ec_win.drops += d_drops;

    if (has_first && t_submit >= t_first) {
        g_ec_win.first_lead_sum_us += ticks_to_us(t_submit - t_first, freq);
        g_ec_win.first_lead_cnt++;
    }
    if (has_mid && t_submit >= t_mid) {
        g_ec_win.mid_lead_sum_us += ticks_to_us(t_submit - t_mid, freq);
        g_ec_win.mid_lead_cnt++;
    }

    if ((g_ec_total_subs % (uint64_t)L2_PT_EMIT_INTERVAL) == 0ULL) {
        ec_emit_window(&g_ec_win);
        ec_reset_window(&g_ec_win);
    }
    unlock_stats();
}

void me1_l2_early_consume_on_close(void) {
    lock_stats();
    if (!g_ec_close_emitted) {
        g_ec_close_emitted = 1;
        uint64_t drops_now = __atomic_load_n(&g_ec_hook_drops, __ATOMIC_RELAXED);
        g_ec_win.drops += (drops_now - g_ec_prev_drops);
        g_ec_prev_drops = drops_now;
        if (g_ec_win.subs > 0ULL) {
            ec_emit_window(&g_ec_win);
            ec_reset_window(&g_ec_win);
        }
    }
    unlock_stats();
}
#endif /* ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE */

#if ME1_L2_EARLY_CONSUME_ACTIVE
extern void __attribute__((weak)) me1_l2_ec_act_wake_cp(void);

/* cp_busy states. CLAIMING lasts a few instructions; once the CP is RUNNING a slice, popped_dw
 * already counts it and the CP does not touch the ring until cp_done. */
#define L2_CP_IDLE 0u
#define L2_CP_CLAIMING 1u
#define L2_CP_RUNNING 2u
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
extern int lift_c2_early_flip_active(void) __attribute__((weak));
extern void lift_c2_set_t21_wait(uint32_t) __attribute__((weak));
#endif

typedef struct L2EcActWindow {
    uint64_t subs;
    uint64_t act_subs;
    uint64_t emitted;
    uint64_t consumed;
    uint64_t tail_subs;
    uint64_t fb;
    uint64_t fb_timeout;
    uint64_t reexec_slices;
    uint64_t slow_slice;
    uint64_t slow_wait_us;
    uint64_t drops;
    uint64_t early_dw;
    uint64_t pending_dw;
    uint64_t unpub_dw;
    uint64_t other_dcb_dw;
    uint64_t tail_dw;
    uint64_t cp_tail_us_sum;
    uint64_t cp_tail_cnt;
} L2EcActWindow;

typedef struct L2EcActStats {
    uint64_t active_dcb;
    uint64_t subs;
    uint64_t act_subs;
    uint64_t emitted;
    uint64_t consumed;
    uint64_t fb;
    uint64_t fb_timeout;
    uint64_t reexec_slices;
    uint64_t slow_slice;
    uint64_t slow_wait_us;
    uint64_t drops;
    uint64_t early_dw;
    uint64_t pending_dw;
    uint64_t unpub_dw;
    uint64_t other_dcb_dw;
    uint64_t tail_dw;
    uint64_t cp_tail_us_avg;
} L2EcActStats;

typedef struct L2EcActState {
    _Atomic uint32_t cp_ready;
    _Atomic uint32_t cp_busy;
    _Atomic uint32_t closed;
    _Atomic uint32_t timeout_logged;
    uint32_t fallback;
    uint32_t prev_dw;
    uint32_t slice_idx;
    uint32_t wait_timeout_ms;
    uintptr_t membase;
    _Atomic uint64_t dcb_base;
    _Atomic uint64_t active_frame_id;
    uint64_t frame_id;
    uint64_t seq;
    _Atomic uint64_t emitted_slices;
    _Atomic uint64_t consumed_slices;
    _Atomic uint64_t emitted_dw;
    _Atomic uint64_t consumed_dw;
    _Atomic uint64_t popped_slices;
    _Atomic uint64_t popped_dw;
    uint64_t handoffs;
    _Atomic uint64_t fb_count;
    _Atomic uint64_t fb_timeout_count;
    _Atomic uint64_t drop_count;
    uint64_t prev_fb;
    uint64_t prev_fb_timeout;
    uint64_t prev_drops;
    uint64_t total_subs;
    int close_emitted;
    L2EcActWindow win;
    L2EcActWindow tot;
    L2SceneRing ring;
} L2EcActState;

static L2EcActState g_act;

static void ec_act_reset_window(L2EcActWindow *w) {
    volatile uint8_t *p = (volatile uint8_t *)w;
    for (unsigned long i = 0; i < sizeof(*w); ++i) {
        p[i] = 0;
    }
}

static void ec_act_emit_window(const L2EcActWindow *w) {
    if (!lift_session_log_line) return;
    char buf[512];
    uint64_t cp_tail_us_avg = w->cp_tail_cnt ? (w->cp_tail_us_sum / w->cp_tail_cnt) : 0ULL;
    int n = snprintf(buf, sizeof(buf),
        "[L2_EARLY_ACT] subs=%llu act_subs=%llu emitted=%llu consumed=%llu "
        "tail_subs=%llu fb=%llu fb_timeout=%llu reexec_slices=%llu "
        "slow_slice=%llu slow_wait_us=%llu drops=%llu early_dw=%llu "
        "pending_dw=%llu unpub_dw=%llu other_dcb_dw=%llu tail_dw=%llu cp_tail_us_avg=%llu",
        (unsigned long long)w->subs,
        (unsigned long long)w->act_subs,
        (unsigned long long)w->emitted,
        (unsigned long long)w->consumed,
        (unsigned long long)w->tail_subs,
        (unsigned long long)w->fb,
        (unsigned long long)w->fb_timeout,
        (unsigned long long)w->reexec_slices,
        (unsigned long long)w->slow_slice,
        (unsigned long long)w->slow_wait_us,
        (unsigned long long)w->drops,
        (unsigned long long)w->early_dw,
        (unsigned long long)w->pending_dw,
        (unsigned long long)w->unpub_dw,
        (unsigned long long)w->other_dcb_dw,
        (unsigned long long)w->tail_dw,
        (unsigned long long)cp_tail_us_avg);
    if (n > 0 && n < (int)sizeof(buf)) lift_session_log_line(buf);
}

void me1_l2_ec_act_get_stats(L2EcActStats *out) {
    if (!out) return;
    lock_stats();
    out->active_dcb = atomic_load_explicit(&g_act.dcb_base, memory_order_acquire);
    out->subs = g_act.tot.subs;
    out->act_subs = g_act.tot.act_subs;
    out->emitted = g_act.tot.emitted;
    out->consumed = g_act.tot.consumed;
    out->fb = g_act.tot.fb + (atomic_load_explicit(&g_act.fb_count, memory_order_relaxed) - g_act.prev_fb);
    out->fb_timeout = g_act.tot.fb_timeout +
                      (atomic_load_explicit(&g_act.fb_timeout_count, memory_order_relaxed) - g_act.prev_fb_timeout);
    out->reexec_slices = g_act.tot.reexec_slices;
    out->slow_slice = g_act.tot.slow_slice;
    out->slow_wait_us = g_act.tot.slow_wait_us;
    out->drops = g_act.tot.drops + (atomic_load_explicit(&g_act.drop_count, memory_order_relaxed) - g_act.prev_drops);
    out->early_dw = g_act.tot.early_dw;
    out->pending_dw = g_act.tot.pending_dw;
    out->unpub_dw = g_act.tot.unpub_dw;
    out->other_dcb_dw = g_act.tot.other_dcb_dw;
    out->tail_dw = g_act.tot.tail_dw;
    out->cp_tail_us_avg = g_act.tot.cp_tail_cnt ? (g_act.tot.cp_tail_us_sum / g_act.tot.cp_tail_cnt) : 0ULL;
    unlock_stats();
}

void me1_l2_ec_act_reset_state(void) {
    lock_stats();
    volatile uint8_t *p = (volatile uint8_t *)&g_act;
    for (unsigned long i = 0; i < sizeof(g_act); ++i) {
        p[i] = 0;
    }
    unlock_stats();
}

void me1_l2_ec_act_set_wait_timeout_ms(uint32_t timeout_ms) {
    g_act.wait_timeout_ms = timeout_ms;
}

void me1_l2_ec_act_set_cp_ready(uint32_t ready) {
    atomic_store_explicit(&g_act.cp_ready, ready ? 1u : 0u, memory_order_release);
}

static inline uint64_t ec_act_ring_pending(void) {
    uint64_t t = atomic_load_explicit(&g_act.ring.tail, memory_order_acquire);
    uint64_t h = atomic_load_explicit(&g_act.ring.head, memory_order_acquire);
    return (t > h) ? (t - h) : 0ULL;
}

int me1_l2_ec_act_cp_has_slice(void) {
    if (atomic_load_explicit(&g_act.closed, memory_order_acquire) != 0u) {
        return 0;
    }
    if (atomic_load_explicit(&g_act.dcb_base, memory_order_acquire) == 0ULL) {
        return 0;
    }
    return ec_act_ring_pending() > 0ULL ? 1 : 0;
}

int me1_l2_ec_act_cp_pop(uint64_t *out_frame_id, const uint32_t **out_words, uint32_t *out_dwords) {
    if (atomic_load_explicit(&g_act.closed, memory_order_acquire) != 0u) {
        return 0;
    }
    uint64_t dcb_base = atomic_load_explicit(&g_act.dcb_base, memory_order_acquire);
    if (dcb_base == 0ULL) {
        return 0;
    }
    atomic_store_explicit(&g_act.cp_busy, L2_CP_CLAIMING, memory_order_seq_cst);
    if (atomic_load_explicit(&g_act.closed, memory_order_seq_cst) != 0u ||
        atomic_load_explicit(&g_act.dcb_base, memory_order_seq_cst) != dcb_base) {
        atomic_store_explicit(&g_act.cp_busy, 0u, memory_order_release);
        return 0;
    }
    L2SceneSlice sl;
    if (l2_scene_ring_try_consume_slice(&g_act.ring, &sl) != L2_RING_OK) {
        atomic_store_explicit(&g_act.cp_busy, 0u, memory_order_release);
        return 0;
    }
    if (sl.kind != L2_SLICE_PASS_DRAW || sl.dcb_bytes == 0ULL || ((sl.dcb_offset | sl.dcb_bytes) & 3ULL) != 0ULL) {
        atomic_fetch_add_explicit(&g_act.drop_count, 1ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.cp_busy, 0u, memory_order_release);
        return 0;
    }
    *out_frame_id = sl.frame_id;
    *out_words = (const uint32_t *)(g_act.membase + (uintptr_t)(dcb_base + sl.dcb_offset));
    *out_dwords = (uint32_t)(sl.dcb_bytes >> 2);
    atomic_fetch_add_explicit(&g_act.popped_slices, 1ULL, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_act.popped_dw, sl.dcb_bytes >> 2, memory_order_relaxed);
    atomic_store_explicit(&g_act.cp_busy, L2_CP_RUNNING, memory_order_release);
    return 1;
}

void me1_l2_ec_act_cp_done(uint64_t frame_id, uint32_t dwords) {
    uint64_t cur_fid = atomic_load_explicit(&g_act.active_frame_id, memory_order_acquire);
    if (frame_id == cur_fid && cur_fid != 0ULL) {
        atomic_fetch_add_explicit(&g_act.consumed_slices, 1ULL, memory_order_relaxed);
        atomic_fetch_add_explicit(&g_act.consumed_dw, (uint64_t)dwords, memory_order_relaxed);
    }
    atomic_store_explicit(&g_act.cp_busy, 0u, memory_order_release);
}

void me1_l2_ec_act_on_setrt(uintptr_t membase, uint64_t dcb_base, uint64_t dcb_cmd, uint64_t now) {
    if (atomic_load_explicit(&g_act.cp_ready, memory_order_acquire) == 0u) {
        return;
    }
    if (!membase || !is_guest_ptr(dcb_base) || dcb_cmd < dcb_base) {
        return;
    }
    uint64_t delta = dcb_cmd - dcb_base;
    if ((delta & 3ULL) != 0ULL || delta > 0x10000000ULL) {
        return;
    }
    uint32_t cur_dw = (uint32_t)(delta >> 2);
    if (!is_guest_ptr(dcb_base + delta)) {
        return;
    }

    uint64_t cur_dcb = atomic_load_explicit(&g_act.dcb_base, memory_order_acquire);
    if (cur_dcb == 0ULL) {
        if (atomic_load_explicit(&g_act.cp_busy, memory_order_acquire) != 0u) {
            atomic_fetch_add_explicit(&g_act.fb_count, 1ULL, memory_order_relaxed);
            return;
        }
        g_act.membase = membase;
        g_act.prev_dw = 0u;
        g_act.slice_idx = 0u;
        g_act.fallback = 0u;
        g_act.frame_id = ++g_act.seq;
        atomic_store_explicit(&g_act.active_frame_id, g_act.frame_id, memory_order_release);
        atomic_store_explicit(&g_act.closed, 0u, memory_order_relaxed);
        atomic_store_explicit(&g_act.emitted_slices, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.consumed_slices, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.emitted_dw, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.consumed_dw, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.popped_slices, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.popped_dw, 0ULL, memory_order_relaxed);
        l2_scene_ring_init(&g_act.ring);
        if (l2_scene_ring_begin_frame(&g_act.ring, g_act.frame_id) != L2_RING_OK) {
            g_act.fallback = 1u;
            atomic_store_explicit(&g_act.active_frame_id, 0ULL, memory_order_release);
            atomic_fetch_add_explicit(&g_act.fb_count, 1ULL, memory_order_relaxed);
            return;
        }
        atomic_store_explicit(&g_act.dcb_base, dcb_base, memory_order_release);
    } else if (cur_dcb != dcb_base) {
        atomic_fetch_add_explicit(&g_act.fb_count, 1ULL, memory_order_relaxed);
        return;
    }

    if (g_act.fallback || atomic_load_explicit(&g_act.closed, memory_order_relaxed) != 0u) {
        return;
    }
    if (cur_dw < g_act.prev_dw) {
        g_act.fallback = 1u;
        atomic_fetch_add_explicit(&g_act.fb_count, 1ULL, memory_order_relaxed);
        return;
    }
    if (cur_dw > g_act.prev_dw) {
        L2SceneSlice sl;
        sl.frame_id = g_act.frame_id;
        sl.slice_idx = g_act.slice_idx;
        sl.kind = L2_SLICE_PASS_DRAW;
        sl.flags = L2_SLICE_FLAG_END_OF_PASS;
        sl.slot_idx = 0u;
        sl.dcb_offset = (uint64_t)g_act.prev_dw * 4ULL;
        sl.dcb_bytes = (uint64_t)(cur_dw - g_act.prev_dw) * 4ULL;
        sl.submit_tsc = now;
        if (l2_scene_ring_try_publish_slice(&g_act.ring, &sl) == L2_RING_OK) {
            g_act.prev_dw = cur_dw;
            g_act.slice_idx++;
            atomic_fetch_add_explicit(&g_act.emitted_slices, 1ULL, memory_order_relaxed);
            atomic_fetch_add_explicit(&g_act.emitted_dw, (uint64_t)(cur_dw - (uint32_t)(sl.dcb_offset >> 2)), memory_order_relaxed);
        } else {
            g_act.fallback = 1u;
            atomic_fetch_add_explicit(&g_act.fb_count, 1ULL, memory_order_relaxed);
        }
    }
}

void me1_l2_ec_act_on_submit_begin(uint64_t *dcb_addrs, const uint32_t **dcb_words,
                                   uint32_t *dcb_dwords, uint32_t nd, uint64_t *total_bytes_io) {
    static const uint32_t k_pm4_type2_nop = 0x80000000u;
    uint64_t act_dcb = atomic_load_explicit(&g_act.dcb_base, memory_order_acquire);

    uint64_t sub_emitted = 0ULL;
    uint64_t sub_consumed = 0ULL;
    uint64_t sub_early_dw = 0ULL;
    uint64_t sub_pending_dw = 0ULL;
    uint64_t sub_unpub_dw = 0ULL;
    uint64_t sub_other_dcb_dw = 0ULL;
    uint64_t sub_tail_dw = 0ULL;
    uint64_t sub_act = 0ULL;
    uint64_t sub_tail = 0ULL;
    uint64_t sub_drops = 0ULL;
    uint64_t sub_extra_fb = 0ULL;
    uint64_t sub_reexec_slices = 0ULL;
    uint64_t sub_slow_slice = 0ULL;
    uint64_t sub_slow_wait_us = 0ULL;

    int match_idx = -1;
    if (act_dcb != 0ULL && dcb_addrs != NULL) {
        for (uint32_t i = 0u; i < nd; ++i) {
            if (dcb_addrs[i] == act_dcb) {
                match_idx = (int)i;
                break;
            }
        }
    }

    if (act_dcb != 0ULL && match_idx >= 0) {
        atomic_store_explicit(&g_act.closed, 1u, memory_order_seq_cst);
        if (me1_l2_ec_act_wake_cp) {
            me1_l2_ec_act_wake_cp();
        }

        uint64_t freq = read_cntfrq();
        uint64_t timeout_ms = g_act.wait_timeout_ms ? (uint64_t)g_act.wait_timeout_ms : 2000ULL;
        uint64_t timeout_ticks = (freq * timeout_ms) / 1000ULL;
        if (timeout_ticks == 0ULL) timeout_ticks = 1ULL;
        uint64_t slow_ticks = (freq * 5ULL) / 1000ULL;
        if (slow_ticks == 0ULL) slow_ticks = 1ULL;
        int waited = 0;
        uint64_t t_start = 0ULL;
        int timed_out = 0;
        int handoff = 0;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
        /* With overlapping frames a slice can sit on the flip label of the previous frame. Leave it
         * running: the tail starts after the claimed words and the CP runs it after the slice. */
        handoff = lift_c2_early_flip_active && lift_c2_early_flip_active();
        if (handoff && lift_c2_set_t21_wait) lift_c2_set_t21_wait(4u);
#endif
        /* Wait ONLY for an in-flight CP slice (cp_busy == 0), never for ring_pending == 0. */
        uint32_t busy;
        while (atomic_load_explicit(&g_act.cp_ready, memory_order_acquire) != 0u &&
               (busy = atomic_load_explicit(&g_act.cp_busy, memory_order_seq_cst)) != L2_CP_IDLE &&
               !(handoff && busy == L2_CP_RUNNING)) {
            if (!waited) {
                t_start = read_cntpct();
                waited = 1;
            }
            if ((read_cntpct() - t_start) >= timeout_ticks) {
                timed_out = 1;
                break;
            }
            l2_ec_cpu_yield();
        }
        if (waited) {
            uint64_t elapsed = read_cntpct() - t_start;
            if (elapsed >= slow_ticks) {
                sub_slow_slice = 1ULL;
                sub_slow_wait_us = ticks_to_us(elapsed, freq);
            }
        }
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
        if (handoff && lift_c2_set_t21_wait) lift_c2_set_t21_wait(0u);
#endif
        int still_busy = (atomic_load_explicit(&g_act.cp_busy, memory_order_acquire) != 0u);
        if (timed_out) {
            atomic_fetch_add_explicit(&g_act.fb_timeout_count, 1ULL, memory_order_relaxed);
            if (still_busy) {
                sub_reexec_slices = 1ULL;
            }
            if (lift_session_log_line &&
                atomic_exchange_explicit(&g_act.timeout_logged, 1u, memory_order_acq_rel) == 0u) {
                char msg[160];
                int n = snprintf(msg, sizeof(msg),
                    "[L2_EARLY_ACT_TIMEOUT] wait_ms=%llu dcb=0x%llx busy=%d",
                    (unsigned long long)timeout_ms, (unsigned long long)act_dcb, still_busy);
                if (n > 0 && n < (int)sizeof(msg)) lift_session_log_line(msg);
            }
        }

        /* Clear dcb_base/active_frame_id ONLY after cp_busy == 0 (or timeout) so cp_done
         * credits 100% of executed dwords into consumed_dw before snapshot. */
        atomic_store_explicit(&g_act.dcb_base, 0ULL, memory_order_seq_cst);
        atomic_store_explicit(&g_act.active_frame_id, 0ULL, memory_order_seq_cst);

        sub_emitted = atomic_load_explicit(&g_act.emitted_slices, memory_order_acquire);
        sub_consumed = atomic_load_explicit(&g_act.consumed_slices, memory_order_acquire);
        uint64_t em_dw = atomic_load_explicit(&g_act.emitted_dw, memory_order_acquire);
        uint64_t co_dw = atomic_load_explicit(&g_act.consumed_dw, memory_order_acquire);
        if (handoff && !timed_out) {
            /* Claimed words, not finished ones: the slice still running is already the CP's. */
            sub_consumed = atomic_load_explicit(&g_act.popped_slices, memory_order_acquire);
            co_dw = atomic_load_explicit(&g_act.popped_dw, memory_order_acquire);
            if (still_busy) g_act.handoffs++;
        }

        if (timed_out || atomic_load_explicit(&g_act.cp_busy, memory_order_acquire) != 0u) {
            l2_scene_ring_close(&g_act.ring);
        } else {
            /* Discard unpopped slices safely (CP is idle & closed); they run in tail_dw. */
            L2SceneSlice rem_sl;
            while (l2_scene_ring_try_consume_slice(&g_act.ring, &rem_sl) == L2_RING_OK) {
            }
            if (l2_scene_ring_publish_flip(&g_act.ring, g_act.frame_id, 0ULL) == L2_RING_OK) {
                L2SceneSlice flip_out;
                if (l2_scene_ring_try_consume_slice(&g_act.ring, &flip_out) == L2_RING_OK) {
                    (void)l2_scene_ring_retire_frame(&g_act.ring, g_act.frame_id);
                }
            }
            l2_scene_ring_close(&g_act.ring);
        }

        for (uint32_t i = 0u; i < nd; ++i) {
            if ((int)i == match_idx) {
                uint32_t orig_dw = dcb_dwords[i];
                sub_pending_dw = (em_dw > co_dw) ? (em_dw - co_dw) : 0ULL;
                sub_unpub_dw = ((uint64_t)orig_dw > em_dw) ? ((uint64_t)orig_dw - em_dw) : 0ULL;
                uint32_t adv_dw = 0u;
                if (co_dw > (uint64_t)orig_dw) {
                    adv_dw = orig_dw;
                    sub_drops += 1ULL;
                } else {
                    adv_dw = (uint32_t)co_dw;
                }

                if (adv_dw > 0u) {
                    sub_early_dw = (uint64_t)adv_dw;
                    uint32_t rem_dw = orig_dw - adv_dw;
                    sub_tail_dw += (uint64_t)rem_dw;
                    if (rem_dw > 0u) {
                        dcb_addrs[i] += (uint64_t)adv_dw * 4ULL;
                        if (dcb_words) dcb_words[i] += adv_dw;
                        dcb_dwords[i] = rem_dw;
                        if (total_bytes_io) {
                            uint64_t sub_bytes = (uint64_t)adv_dw * 4ULL;
                            *total_bytes_io = (*total_bytes_io >= sub_bytes) ? (*total_bytes_io - sub_bytes) : 0ULL;
                        }
                        sub_tail = 1ULL;
                    } else {
                        if (dcb_words) dcb_words[i] = &k_pm4_type2_nop;
                        dcb_dwords[i] = 1u;
                        if (total_bytes_io) {
                            uint64_t sub_bytes = (uint64_t)adv_dw * 4ULL;
                            *total_bytes_io = (*total_bytes_io >= sub_bytes) ? ((*total_bytes_io - sub_bytes) + 4ULL) : 4ULL;
                        }
                    }
                    if (match_idx == 0 && !timed_out && sub_drops == 0ULL &&
                        sub_early_dw + (uint64_t)rem_dw == (uint64_t)orig_dw) {
                        sub_act = 1ULL;
                    }
                } else {
                    sub_tail_dw += (uint64_t)orig_dw;
                    if (orig_dw > 0u) sub_tail = 1ULL;
                }
                if (match_idx != 0) {
                    sub_extra_fb += 1ULL;
                }
            } else {
                sub_tail_dw += (uint64_t)dcb_dwords[i];
                sub_other_dcb_dw += (uint64_t)dcb_dwords[i];
                if (dcb_dwords[i] > 0u) sub_tail = 1ULL;
            }
        }

        g_act.prev_dw = 0u;
        g_act.slice_idx = 0u;
        g_act.fallback = 0u;
        atomic_store_explicit(&g_act.emitted_slices, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.consumed_slices, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.emitted_dw, 0ULL, memory_order_relaxed);
        atomic_store_explicit(&g_act.consumed_dw, 0ULL, memory_order_relaxed);
    } else {
        for (uint32_t i = 0u; i < nd; ++i) {
            sub_tail_dw += (uint64_t)dcb_dwords[i];
            sub_other_dcb_dw += (uint64_t)dcb_dwords[i];
            if (dcb_dwords[i] > 0u) sub_tail = 1ULL;
        }
    }

    lock_stats();
    uint64_t fb_now = atomic_load_explicit(&g_act.fb_count, memory_order_relaxed);
    uint64_t d_fb = (fb_now - g_act.prev_fb) + sub_extra_fb;
    g_act.prev_fb = fb_now;

    uint64_t fbt_now = atomic_load_explicit(&g_act.fb_timeout_count, memory_order_relaxed);
    uint64_t d_fbt = fbt_now - g_act.prev_fb_timeout;
    g_act.prev_fb_timeout = fbt_now;

    uint64_t dr_now = atomic_load_explicit(&g_act.drop_count, memory_order_relaxed);
    uint64_t d_dr = (dr_now - g_act.prev_drops) + sub_drops;
    g_act.prev_drops = dr_now;

    g_act.total_subs++;
    g_act.win.subs++;
    g_act.win.act_subs += sub_act;
    g_act.win.emitted += sub_emitted;
    g_act.win.consumed += sub_consumed;
    g_act.win.tail_subs += sub_tail;
    g_act.win.fb += d_fb;
    g_act.win.fb_timeout += d_fbt;
    g_act.win.reexec_slices += sub_reexec_slices;
    g_act.win.slow_slice += sub_slow_slice;
    g_act.win.slow_wait_us += sub_slow_wait_us;
    g_act.win.drops += d_dr;
    g_act.win.early_dw += sub_early_dw;
    g_act.win.pending_dw += sub_pending_dw;
    g_act.win.unpub_dw += sub_unpub_dw;
    g_act.win.other_dcb_dw += sub_other_dcb_dw;
    g_act.win.tail_dw += sub_tail_dw;

    g_act.tot.subs++;
    g_act.tot.act_subs += sub_act;
    g_act.tot.emitted += sub_emitted;
    g_act.tot.consumed += sub_consumed;
    g_act.tot.tail_subs += sub_tail;
    g_act.tot.fb += d_fb;
    g_act.tot.fb_timeout += d_fbt;
    g_act.tot.reexec_slices += sub_reexec_slices;
    g_act.tot.slow_slice += sub_slow_slice;
    g_act.tot.slow_wait_us += sub_slow_wait_us;
    g_act.tot.drops += d_dr;
    g_act.tot.early_dw += sub_early_dw;
    g_act.tot.pending_dw += sub_pending_dw;
    g_act.tot.unpub_dw += sub_unpub_dw;
    g_act.tot.other_dcb_dw += sub_other_dcb_dw;
    g_act.tot.tail_dw += sub_tail_dw;

    if ((g_act.total_subs % (uint64_t)L2_PT_EMIT_INTERVAL) == 0ULL) {
        ec_act_emit_window(&g_act.win);
        ec_act_reset_window(&g_act.win);
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
        if (lift_session_log_line) {
            char line[96];
            snprintf(line, sizeof(line), "C2_HANDOFF subs=%llu handoffs=%llu",
                     (unsigned long long)g_act.total_subs, (unsigned long long)g_act.handoffs);
            lift_session_log_line(line);
        }
#endif
    }
    unlock_stats();
}

void me1_l2_early_consume_on_close(void) {
    lock_stats();
    if (!g_act.close_emitted) {
        g_act.close_emitted = 1;
        uint64_t fb_now = atomic_load_explicit(&g_act.fb_count, memory_order_relaxed);
        uint64_t d_fb = fb_now - g_act.prev_fb;
        g_act.win.fb += d_fb;
        g_act.tot.fb += d_fb;
        g_act.prev_fb = fb_now;

        uint64_t fbt_now = atomic_load_explicit(&g_act.fb_timeout_count, memory_order_relaxed);
        uint64_t d_fbt = fbt_now - g_act.prev_fb_timeout;
        g_act.win.fb_timeout += d_fbt;
        g_act.tot.fb_timeout += d_fbt;
        g_act.prev_fb_timeout = fbt_now;

        uint64_t dr_now = atomic_load_explicit(&g_act.drop_count, memory_order_relaxed);
        uint64_t d_dr = dr_now - g_act.prev_drops;
        g_act.win.drops += d_dr;
        g_act.tot.drops += d_dr;
        g_act.prev_drops = dr_now;

        if (g_act.win.subs > 0ULL) {
            ec_act_emit_window(&g_act.win);
            ec_act_reset_window(&g_act.win);
        }
    }
    unlock_stats();
}
#endif /* ME1_L2_EARLY_CONSUME_ACTIVE */
