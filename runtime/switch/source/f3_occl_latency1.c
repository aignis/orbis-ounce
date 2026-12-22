// SPDX-License-Identifier: GPL-3.0-or-later
// F3 1-frame occlusion query latency table for _fn_0x1637540 / _fn_0x12281a0.
// Runs exclusively on the render thread (t21) while g_f3_occl_latency1_active != 0.

#include <stdint.h>

extern volatile uint32_t g_f3_flip_gen;
extern void f3_occl_real_release_query(uint64_t membase, uint64_t guest_rsp,
                                       uint64_t query_val, uint64_t pool_rdi);

#define F3_OCCL_TABLE_CAP 4096u
#define F3_OCCL_TABLE_MASK (F3_OCCL_TABLE_CAP - 1u)
#define F3_OCCL_TOMBSTONE 1ull

typedef struct {
    uint64_t hist;
    uint64_t prev_query;
    uint64_t pool_rdi;
    uint32_t last_gen;
    uint8_t retained;
} F3OcclEntry;

typedef struct {
    uint32_t calls;
    uint32_t ready_hit;
    uint32_t ready_zero;
    uint32_t not_ready;
    uint32_t forced;
    uint32_t retained_wrap;
    uint32_t retained_inline;
    uint32_t swept;
    uint32_t in_flight;
    uint32_t max_in_flight;
    uint32_t exit_flag;
    uint32_t exit_bwait0;
    uint32_t exit_ready_fast;
    uint32_t exit_caller;
    uint32_t exit_hist;
    uint32_t cur_cached;
    uint32_t cur_bit63;
    uint32_t delegate_real;
    uint32_t fn1231250_total;
    uint32_t fn1231250_ret_1237d2d;
    uint32_t fn1231250_ret_1494da4;
    uint32_t enter_total;
    uint32_t enter_ret_e7aa72;
    uint32_t fn13f580_ret_1495167;
    uint32_t ret_occl;
    uint32_t real_ret0;
    uint32_t real_ret1_px0;
    uint32_t real_ret1_px_pos;
    uint32_t neg_wrap;
    uint32_t pos_small;
    uint32_t enter_1468400;
} F3OcclLatency1Stats;

F3OcclLatency1Stats g_f3_occl_stats;

static F3OcclEntry g_occl_table[F3_OCCL_TABLE_CAP];
static uint32_t g_last_swept_gen = 0;

static inline void stat_inc(uint32_t *counter) {
    uint32_t v = __atomic_load_n(counter, __ATOMIC_RELAXED);
    __atomic_store_n(counter, v + 1u, __ATOMIC_RELAXED);
}

static inline void inc_in_flight(void) {
    uint32_t v = __atomic_load_n(&g_f3_occl_stats.in_flight, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&g_f3_occl_stats.in_flight, v, __ATOMIC_RELAXED);
    uint32_t mx = __atomic_load_n(&g_f3_occl_stats.max_in_flight, __ATOMIC_RELAXED);
    if (v > mx) {
        __atomic_store_n(&g_f3_occl_stats.max_in_flight, v, __ATOMIC_RELAXED);
    }
}

static inline void dec_in_flight(void) {
    uint32_t v = __atomic_load_n(&g_f3_occl_stats.in_flight, __ATOMIC_RELAXED);
    if (v > 0u) {
        __atomic_store_n(&g_f3_occl_stats.in_flight, v - 1u, __ATOMIC_RELAXED);
    }
}

static inline void latch_entry_query(F3OcclEntry *e, uint64_t q_cur, uint32_t cur_gen) {
    e->prev_query = q_cur;
    e->pool_rdi = 0;
    e->last_gen = cur_gen;
    e->retained = 0;
}

static inline uint32_t hash_hist(uint64_t hist) {
    uint64_t h = hist * 0x9e3779b97f4a7c15ull;
    return (uint32_t)(h >> 52) & F3_OCCL_TABLE_MASK;
}

static F3OcclEntry *find_entry(uint64_t hist) {
    uint32_t idx = hash_hist(hist);
    for (uint32_t i = 0; i < F3_OCCL_TABLE_CAP; ++i) {
        F3OcclEntry *e = &g_occl_table[(idx + i) & F3_OCCL_TABLE_MASK];
        if (e->hist == hist) {
            return e;
        }
        if (e->hist == 0) {
            return 0;
        }
    }
    return 0;
}

static F3OcclEntry *find_or_insert_entry(uint64_t hist) {
    uint32_t idx = hash_hist(hist);
    F3OcclEntry *first_tomb = 0;
    for (uint32_t i = 0; i < F3_OCCL_TABLE_CAP; ++i) {
        F3OcclEntry *e = &g_occl_table[(idx + i) & F3_OCCL_TABLE_MASK];
        if (e->hist == hist) {
            return e;
        }
        if (e->hist == F3_OCCL_TOMBSTONE) {
            if (!first_tomb) {
                first_tomb = e;
            }
            continue;
        }
        if (e->hist == 0) {
            F3OcclEntry *dst = first_tomb ? first_tomb : e;
            dst->hist = hist;
            dst->prev_query = 0;
            dst->pool_rdi = 0;
            dst->last_gen = 0;
            dst->retained = 0;
            return dst;
        }
    }
    if (first_tomb) {
        first_tomb->hist = hist;
        first_tomb->prev_query = 0;
        first_tomb->pool_rdi = 0;
        first_tomb->last_gen = 0;
        first_tomb->retained = 0;
        return first_tomb;
    }
    return 0;
}

static int query_is_ready_and_sum(uint64_t membase, uint64_t query, uint32_t *out_pixels) {
    if (*(const volatile uint8_t *)(membase + query + 0x140) != 0) {
        return 0;
    }
    const volatile uint64_t *zpass = (const volatile uint64_t *)(membase + query + 0x10);
    uint64_t all_bits = ~0ull;
    uint64_t total = 0;
    for (uint32_t i = 0; i < 8u; ++i) {
        uint64_t begin = zpass[i * 2u];
        uint64_t end = zpass[i * 2u + 1u];
        all_bits &= begin & end;
        total += (end - begin);
    }
    if ((all_bits >> 63) == 0) {
        return 0;
    }
    *out_pixels = (uint32_t)total;
    return 1;
}

static void sweep_stale_entries(uint64_t membase, uint64_t guest_rsp, uint32_t cur_gen) {
    for (uint32_t i = 0; i < F3_OCCL_TABLE_CAP; ++i) {
        F3OcclEntry *e = &g_occl_table[i];
        if (e->hist > F3_OCCL_TOMBSTONE && e->prev_query != 0) {
            if ((int32_t)(cur_gen - e->last_gen) > 2) {
                uint64_t q = e->prev_query;
                uint64_t pool = e->pool_rdi;
                uint8_t retained = e->retained;
                e->prev_query = 0;
                e->pool_rdi = 0;
                e->retained = 0;
                e->hist = F3_OCCL_TOMBSTONE;
                stat_inc(&g_f3_occl_stats.swept);
                if (retained) {
                    dec_in_flight();
                    f3_occl_real_release_query(membase, guest_rsp, q, pool);
                }
            }
        }
    }
}

static int fallback_was_occluded(uint64_t membase, uint64_t hist, uint64_t out_pixels_addr,
                                 uint64_t pool_rdi_caller) {
    if (pool_rdi_caller == 1ull) {
        return 0;
    }
    uint32_t was_occluded = *(const volatile uint32_t *)(membase + hist + 0x1c);
    if (was_occluded != 0) {
        *(volatile uint32_t *)(membase + out_pixels_addr) = 0;
        return 1;
    }
    return 0;
}

#define F3_OCCL_DELEGATE_REAL (-1)

static void release_entry_prev(uint64_t membase, uint64_t guest_rsp,
                               uint64_t old_prev, uint64_t old_pool, uint8_t old_retained) {
    if (old_retained) {
        dec_in_flight();
        f3_occl_real_release_query(membase, guest_rsp, old_prev, old_pool);
    }
}

int f3_occl_latency1_on_query(uint64_t membase, uint64_t guest_rsp, uint64_t hist,
                              uint64_t q_cur, uint64_t out_pixels_addr,
                              uint64_t pool_rdi_caller, uint32_t cur_ready_kind) {
    (void)pool_rdi_caller;
    stat_inc(&g_f3_occl_stats.calls);
    if (cur_ready_kind == 1u) {
        stat_inc(&g_f3_occl_stats.cur_cached);
    } else if (cur_ready_kind == 2u) {
        stat_inc(&g_f3_occl_stats.cur_bit63);
    }
    uint32_t cur_gen = __atomic_load_n(&g_f3_flip_gen, __ATOMIC_ACQUIRE);
    if (cur_gen != g_last_swept_gen) {
        g_last_swept_gen = cur_gen;
        sweep_stale_entries(membase, guest_rsp, cur_gen);
    }

    F3OcclEntry *e = find_or_insert_entry(hist);
    if (!e) {
        if (cur_ready_kind != 0u) {
            stat_inc(&g_f3_occl_stats.delegate_real);
            return F3_OCCL_DELEGATE_REAL;
        }
        return fallback_was_occluded(membase, hist, out_pixels_addr, pool_rdi_caller);
    }

    if (e->retained && e->prev_query != 0 && e->prev_query != q_cur) {
        uint32_t pixels = 0;
        if (query_is_ready_and_sum(membase, e->prev_query, &pixels)) {
            uint64_t old_prev = e->prev_query;
            uint64_t old_pool = e->pool_rdi;
            uint8_t old_retained = e->retained;
            stat_inc(&g_f3_occl_stats.ready_hit);
            if (pixels == 0u) {
                stat_inc(&g_f3_occl_stats.ready_zero);
            }
            *(volatile uint32_t *)(membase + out_pixels_addr) = pixels;
            if (cur_ready_kind != 0u) {
                latch_entry_query(e, 0, cur_gen);
            } else {
                latch_entry_query(e, q_cur, cur_gen);
            }
            release_entry_prev(membase, guest_rsp, old_prev, old_pool, old_retained);
            return 1;
        }
    }

    if (cur_ready_kind != 0u) {
        if (e->prev_query != 0 && e->prev_query != q_cur) {
            uint64_t old_prev = e->prev_query;
            uint64_t old_pool = e->pool_rdi;
            uint8_t old_retained = e->retained;
            latch_entry_query(e, 0, cur_gen);
            release_entry_prev(membase, guest_rsp, old_prev, old_pool, old_retained);
        } else if (!e->retained) {
            latch_entry_query(e, 0, cur_gen);
        }
        stat_inc(&g_f3_occl_stats.delegate_real);
        return F3_OCCL_DELEGATE_REAL;
    }

    if (e->prev_query != 0 && e->prev_query != q_cur) {
        if ((int32_t)(cur_gen - e->last_gen) >= 2) {
            uint64_t old_prev = e->prev_query;
            uint64_t old_pool = e->pool_rdi;
            uint8_t old_retained = e->retained;
            stat_inc(&g_f3_occl_stats.forced);
            latch_entry_query(e, q_cur, cur_gen);
            release_entry_prev(membase, guest_rsp, old_prev, old_pool, old_retained);
            return fallback_was_occluded(membase, hist, out_pixels_addr, pool_rdi_caller);
        }
        stat_inc(&g_f3_occl_stats.not_ready);
        return fallback_was_occluded(membase, hist, out_pixels_addr, pool_rdi_caller);
    }

    if (e->prev_query != q_cur) {
        latch_entry_query(e, q_cur, cur_gen);
    } else {
        e->last_gen = cur_gen;
    }
    return fallback_was_occluded(membase, hist, out_pixels_addr, pool_rdi_caller);
}

int f3_occl_latency1_should_retain(uint64_t membase, uint64_t q_ptr_addr, uint64_t q,
                                   uint64_t pool_rdi) {
    if (q_ptr_addr < 0x08u || q == 0) {
        return 0;
    }
    uint64_t hist = q_ptr_addr - 0x08u;
    F3OcclEntry *e = find_entry(hist);
    if (e && e->prev_query == q) {
        if (!e->retained) {
            inc_in_flight();
        }
        e->pool_rdi = pool_rdi;
        e->retained = 1;
        *(volatile uint64_t *)(membase + q_ptr_addr) = 0;
        stat_inc(&g_f3_occl_stats.retained_wrap);
        return 1;
    }
    return 0;
}

typedef struct {
    uint32_t calls;
    uint32_t chg;
    uint32_t same;
    uint32_t rcx_ok;
    float s0_min;
    float s0_max;
    float s0_first;
    float s0_last;
    float rcx898;
} F3OcclV2fTimeDiag;

static volatile int g_v2f_diag_lock = 0;
static F3OcclV2fTimeDiag g_v2f_diag = {0};
static int g_v2f_has_prev = 0;
static float g_v2f_prev_s0 = 0.0f;

static inline void v2f_diag_lock(void) {
    while (__atomic_test_and_set(&g_v2f_diag_lock, __ATOMIC_ACQUIRE)) {
    }
}

static inline void v2f_diag_unlock(void) {
    __atomic_clear(&g_v2f_diag_lock, __ATOMIC_RELEASE);
}

void f3_occl_lat1_on_fn1231250(uint64_t membase, float s0_val) {
    v2f_diag_lock();
    if (g_v2f_diag.calls == 0u) {
        g_v2f_diag.s0_first = s0_val;
        g_v2f_diag.s0_min = s0_val;
        g_v2f_diag.s0_max = s0_val;
        uint64_t rcx = *(const volatile uint64_t *)(membase + 0x27569a0ull);
        if (rcx != 0) {
            g_v2f_diag.rcx898 = *(const volatile float *)(membase + rcx + 0x898ull);
            g_v2f_diag.rcx_ok = 1u;
        } else {
            g_v2f_diag.rcx898 = 0.0f;
            g_v2f_diag.rcx_ok = 0u;
        }
    } else {
        if (s0_val < g_v2f_diag.s0_min) {
            g_v2f_diag.s0_min = s0_val;
        }
        if (s0_val > g_v2f_diag.s0_max) {
            g_v2f_diag.s0_max = s0_val;
        }
    }
    if (g_v2f_has_prev) {
        if (s0_val != g_v2f_prev_s0) {
            g_v2f_diag.chg++;
        } else {
            g_v2f_diag.same++;
        }
    } else {
        g_v2f_has_prev = 1;
    }
    g_v2f_prev_s0 = s0_val;
    g_v2f_diag.s0_last = s0_val;
    g_v2f_diag.calls++;
    v2f_diag_unlock();
}

void f3_occl_lat1_take_v2f_diag(uint32_t *out_calls, float *out_min, float *out_max,
                                float *out_first, float *out_last, uint32_t *out_chg,
                                uint32_t *out_same, float *out_rcx898, uint32_t *out_rcx_ok) {
    v2f_diag_lock();
    *out_calls = g_v2f_diag.calls;
    *out_min = g_v2f_diag.s0_min;
    *out_max = g_v2f_diag.s0_max;
    *out_first = g_v2f_diag.s0_first;
    *out_last = g_v2f_diag.s0_last;
    *out_chg = g_v2f_diag.chg;
    *out_same = g_v2f_diag.same;
    *out_rcx898 = g_v2f_diag.rcx898;
    *out_rcx_ok = g_v2f_diag.rcx_ok;
    g_v2f_diag = (F3OcclV2fTimeDiag){0};
    v2f_diag_unlock();
}

#ifdef ME1_F3_OCCL_LATENCY1
extern void lift_session_log_line(const char *line);
extern int snprintf(char *str, unsigned long size, const char *format, ...);

typedef struct {
    uint64_t q;
    uint32_t n_pairs;
    uint32_t out_px;
    uint64_t b[16];
    uint64_t e[16];
} F3OcclQueryProbeEntry;

static volatile int g_q_probe_lock = 0;
static int g_q_probe_done = 0;
static uint32_t g_q_probe_pos_cnt = 0;
static uint32_t g_q_probe_zero_cnt = 0;
static uint32_t g_q_probe_seen = 0;
static F3OcclQueryProbeEntry g_q_probe_buf[8];

void f3_occl_lat1_on_real_ret1(uint64_t membase, uint64_t q, uint64_t out_px_addr) {
    if (q == 0) {
        return;
    }
    const volatile uint64_t *zpass = (const volatile uint64_t *)(membase + q + 0x10u);
    uint32_t n_pairs = 8u;
    if (((zpass[16] & zpass[17]) >> 63) != 0ull) {
        n_pairs = 16u;
    }
    const uint64_t mask = ~(1ULL << 63);
    uint64_t sum = 0;
    int has_neg_wrap = 0;
    for (uint32_t i = 0; i < n_pairs; ++i) {
        uint64_t b = zpass[i * 2u];
        uint64_t e = zpass[i * 2u + 1u];
        if ((e & mask) < (b & mask)) {
            has_neg_wrap = 1;
        }
        sum += (e - b);
    }
    if (has_neg_wrap) {
        stat_inc(&g_f3_occl_stats.neg_wrap);
    }
    if (sum > 0ull && sum < 0x80000000ULL) {
        stat_inc(&g_f3_occl_stats.pos_small);
    }

    if (__atomic_load_n(&g_f3_occl_stats.enter_total, __ATOMIC_RELAXED) <= 50000u) {
        return;
    }
    if (__atomic_load_n(&g_q_probe_done, __ATOMIC_ACQUIRE) != 0) {
        return;
    }

    while (__atomic_test_and_set(&g_q_probe_lock, __ATOMIC_ACQUIRE)) {
    }
    if (!g_q_probe_done) {
        uint32_t out_px = out_px_addr ? *(const volatile uint32_t *)(membase + out_px_addr) : 0u;
        uint32_t total = g_q_probe_pos_cnt + g_q_probe_zero_cnt;
        int take = 0;
        if (out_px > 0u && g_q_probe_pos_cnt < 4u) {
            g_q_probe_pos_cnt++;
            take = 1;
        } else if (out_px == 0u && g_q_probe_zero_cnt < 4u) {
            g_q_probe_zero_cnt++;
            take = 1;
        } else if (total < 8u && g_q_probe_seen > 64u) {
            if (out_px > 0u) {
                g_q_probe_pos_cnt++;
            } else {
                g_q_probe_zero_cnt++;
            }
            take = 1;
        }
        g_q_probe_seen++;

        if (take && total < 8u) {
            F3OcclQueryProbeEntry *dst = &g_q_probe_buf[total];
            dst->q = q;
            dst->n_pairs = n_pairs;
            dst->out_px = out_px;
            for (uint32_t i = 0; i < 16u; ++i) {
                dst->b[i] = zpass[i * 2u];
                dst->e[i] = zpass[i * 2u + 1u];
            }
            total++;
        }

        if (total == 8u) {
            __atomic_store_n(&g_q_probe_done, 1, __ATOMIC_RELEASE);
            char line[512];
            for (uint32_t i = 0; i < 8u; ++i) {
                const F3OcclQueryProbeEntry *p = &g_q_probe_buf[i];
                int n = snprintf(
                    line, sizeof(line),
                    "F3_Q_PROBE i=%u part=0 q=0x%llx n_pairs=%u out_px=%u "
                    "b0=0x%016llx e0=0x%016llx b1=0x%016llx e1=0x%016llx "
                    "b2=0x%016llx e2=0x%016llx b3=0x%016llx e3=0x%016llx "
                    "b4=0x%016llx e4=0x%016llx b5=0x%016llx e5=0x%016llx "
                    "b6=0x%016llx e6=0x%016llx b7=0x%016llx e7=0x%016llx",
                    i, (unsigned long long)p->q, p->n_pairs, p->out_px,
                    (unsigned long long)p->b[0], (unsigned long long)p->e[0],
                    (unsigned long long)p->b[1], (unsigned long long)p->e[1],
                    (unsigned long long)p->b[2], (unsigned long long)p->e[2],
                    (unsigned long long)p->b[3], (unsigned long long)p->e[3],
                    (unsigned long long)p->b[4], (unsigned long long)p->e[4],
                    (unsigned long long)p->b[5], (unsigned long long)p->e[5],
                    (unsigned long long)p->b[6], (unsigned long long)p->e[6],
                    (unsigned long long)p->b[7], (unsigned long long)p->e[7]);
                if (n > 0 && (unsigned long)n < sizeof(line)) {
                    lift_session_log_line(line);
                }
                n = snprintf(
                    line, sizeof(line),
                    "F3_Q_PROBE i=%u part=1 q=0x%llx "
                    "b8=0x%016llx e8=0x%016llx b9=0x%016llx e9=0x%016llx "
                    "b10=0x%016llx e10=0x%016llx b11=0x%016llx e11=0x%016llx "
                    "b12=0x%016llx e12=0x%016llx b13=0x%016llx e13=0x%016llx "
                    "b14=0x%016llx e14=0x%016llx b15=0x%016llx e15=0x%016llx",
                    i, (unsigned long long)p->q,
                    (unsigned long long)p->b[8], (unsigned long long)p->e[8],
                    (unsigned long long)p->b[9], (unsigned long long)p->e[9],
                    (unsigned long long)p->b[10], (unsigned long long)p->e[10],
                    (unsigned long long)p->b[11], (unsigned long long)p->e[11],
                    (unsigned long long)p->b[12], (unsigned long long)p->e[12],
                    (unsigned long long)p->b[13], (unsigned long long)p->e[13],
                    (unsigned long long)p->b[14], (unsigned long long)p->e[14],
                    (unsigned long long)p->b[15], (unsigned long long)p->e[15]);
                if (n > 0 && (unsigned long)n < sizeof(line)) {
                    lift_session_log_line(line);
                }
            }
        }
    }
    __atomic_clear(&g_q_probe_lock, __ATOMIC_RELEASE);
}
#endif
