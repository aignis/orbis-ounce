/*
 * L1 UE3 scene caller trace (ME1_UE3_SCENE_CALLER_TRACE, T5017).
 * Compiled with -mgeneral-regs-only, zero memcpy/memset, zero cntvct_el0,
 * zero guest/Vulkan memory mutation.
 * Records guest call stacks above _fn_0x1636500 (OrbisRHI DrawIndexedPrimitive)
 * classified by live OrbisRHI render-target state, and emits top-12 per
 * 200,000-call window via lift_session_log_line (weak).
 */
#include <stdint.h>
#include <stdio.h>

extern void __attribute__((weak)) lift_session_log_line(const char *line);

/* Verified from dispatch_gen_patched.c (_fn_0x... max=0x2789c70). */
#define UE3_CT_TEXT_MIN      0x10000ULL
#define UE3_CT_TEXT_MAX      0x2790000ULL

/* OrbisRHI live render-target state offsets in ctx = *(tls_ptr - 8). */
#define UE3_CT_CTX_DEPTH_OFF 0x200a0ULL
#define UE3_CT_CTX_COLOR_OFF 0x200d8ULL

#define UE3_CT_DEPTH         5u
#define UE3_CT_SCAN_QWORDS   48u
#define UE3_CT_MAX_RBP_DIFF  0x100000ULL
#define UE3_CT_SLOTS         128u
#define UE3_CT_MASK          (UE3_CT_SLOTS - 1u)
#define UE3_CT_TOP_K         12u
#define UE3_CT_WIN_CALLS     200000ULL

struct ue3_ct_entry {
    uint64_t ret[UE3_CT_DEPTH];
    uint32_t rt_kind; /* 0=color+depth, 1=depth_only, 2=color_only, 3=other */
    uint32_t used;
    uint64_t count;
};

struct ue3_ct_snapshot {
    uint32_t win_id;
    uint32_t top_n;
    uint64_t calls;
    uint64_t rbp_cnt;
    uint64_t scan_cnt;
    uint64_t ovf_cnt;
    uint64_t rt_cnt[4];
    struct ue3_ct_entry top[UE3_CT_TOP_K];
};

static struct ue3_ct_entry g_table[UE3_CT_SLOTS];
static struct ue3_ct_snapshot g_snap;

static volatile uint32_t g_lock = 0u;
static volatile uint32_t g_flushing = 0u;
static uint32_t g_win_id = 0u;
static uint64_t g_win_calls = 0ULL;
static uint64_t g_win_rbp = 0ULL;
static uint64_t g_win_scan = 0ULL;
static uint64_t g_win_ovf = 0ULL;
static volatile uint64_t g_win_rt[4];

static inline int is_guest_ptr(uint64_t p)
{
    return p > 0x10000ULL && p < 0x10000000000ULL;
}

static inline int is_guest_ptr8(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 7ULL) == 0ULL);
}

static inline int is_guest_text(uint64_t p)
{
    return p >= UE3_CT_TEXT_MIN && p < UE3_CT_TEXT_MAX;
}

static inline uint32_t classify_rt(uint64_t membase, uint64_t tls_off)
{
    if (membase == 0ULL || !is_guest_ptr8(tls_off)) {
        return 3u;
    }
    uint64_t tls_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + tls_off);
    if (!is_guest_ptr8(tls_ptr) || tls_ptr < 8ULL) {
        return 3u;
    }
    uint64_t ctx = *(const volatile uint64_t *)(uintptr_t)(membase + (tls_ptr - 8ULL));
    if (!is_guest_ptr(ctx)) {
        return 3u;
    }
    uint64_t color_rt0 = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_CT_CTX_COLOR_OFF);
    uint64_t depth_rt  = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_CT_CTX_DEPTH_OFF);
    if (color_rt0 != 0ULL && depth_rt != 0ULL) {
        return 0u; /* color+depth */
    }
    if (color_rt0 == 0ULL && depth_rt != 0ULL) {
        return 1u; /* depth_only */
    }
    if (color_rt0 != 0ULL && depth_rt == 0ULL) {
        return 2u; /* color_only */
    }
    return 3u; /* other */
}

static inline uint32_t hash_key(const uint64_t ret[UE3_CT_DEPTH], uint32_t rt_kind)
{
    uint64_t h = 0x9e3779b97f4a7c15ULL ^ (uint64_t)rt_kind;
    for (uint32_t i = 0u; i < UE3_CT_DEPTH; ++i) {
        h ^= ret[i] + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return (uint32_t)(h & UE3_CT_MASK);
}

static void capture_callers(uint64_t membase, uint64_t guest_rsp,
                            uint64_t guest_rbp, uint64_t out_ret[UE3_CT_DEPTH],
                            uint32_t *out_used_scan)
{
    for (uint32_t i = 0u; i < UE3_CT_DEPTH; ++i) {
        ((volatile uint64_t *)out_ret)[i] = 0ULL;
    }
    *out_used_scan = 0u;

    if (membase == 0ULL || !is_guest_ptr8(guest_rsp)) {
        return;
    }

    uint64_t ret0 = *(const volatile uint64_t *)(uintptr_t)(membase + guest_rsp);
    out_ret[0] = ret0;

    uint32_t text_cnt = is_guest_text(ret0) ? 1u : 0u;
    uint32_t n = 1u;
    uint64_t cur_rbp = guest_rbp;

    for (uint32_t depth = 1u; depth < UE3_CT_DEPTH; ++depth) {
        if (!is_guest_ptr8(cur_rbp)) {
            break;
        }
        uint64_t next_rbp = *(const volatile uint64_t *)(uintptr_t)(membase + cur_rbp);
        uint64_t ra = *(const volatile uint64_t *)(uintptr_t)(membase + cur_rbp + 8ULL);
        if (is_guest_text(ra)) {
            out_ret[n++] = ra;
            ++text_cnt;
        } else {
            break;
        }
        if (!(next_rbp > cur_rbp &&
              (next_rbp - cur_rbp) < UE3_CT_MAX_RBP_DIFF &&
              is_guest_ptr8(next_rbp))) {
            break;
        }
        cur_rbp = next_rbp;
    }

    if (text_cnt < 2u) {
        *out_used_scan = 1u;
        uint32_t sn = 0u;
        if (is_guest_text(ret0)) {
            out_ret[sn++] = ret0;
        }
        for (uint32_t k = 1u; k <= UE3_CT_SCAN_QWORDS && sn < UE3_CT_DEPTH; ++k) {
            uint64_t addr = guest_rsp + (uint64_t)k * 8ULL;
            if (!is_guest_ptr8(addr)) {
                break;
            }
            uint64_t w = *(const volatile uint64_t *)(uintptr_t)(membase + addr);
            if (is_guest_text(w)) {
                out_ret[sn++] = w;
            }
        }
        while (sn < UE3_CT_DEPTH) {
            out_ret[sn++] = 0ULL;
        }
    }
}

/* Pure-GPR fast path called from ue3_scene_caller_trace.S (0 external calls).
 * Returns 1 when a window snapshot is ready to flush, 0 otherwise. */
int ue3_caller_trace_on_6500(uint64_t membase, uint64_t tls_off,
                             uint64_t guest_rsp, uint64_t guest_rbp)
{
    if (__atomic_exchange_n(&g_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
        return 0;
    }

    uint64_t ret[UE3_CT_DEPTH];
    uint32_t used_scan = 0u;
    capture_callers(membase, guest_rsp, guest_rbp, ret, &used_scan);
    uint32_t rt_kind = classify_rt(membase, tls_off);

    ++g_win_calls;
    if (used_scan != 0u) {
        ++g_win_scan;
    } else {
        ++g_win_rbp;
    }
    ++g_win_rt[rt_kind & 3u];

    uint32_t slot = hash_key(ret, rt_kind);
    uint32_t inserted = 0u;
    for (uint32_t probe = 0u; probe < UE3_CT_SLOTS; ++probe) {
        uint32_t idx = (slot + probe) & UE3_CT_MASK;
        struct ue3_ct_entry *e = &g_table[idx];
        if (e->used == 0u) {
            e->ret[0] = ret[0];
            e->ret[1] = ret[1];
            e->ret[2] = ret[2];
            e->ret[3] = ret[3];
            e->ret[4] = ret[4];
            e->rt_kind = rt_kind;
            e->used = 1u;
            e->count = 1ULL;
            inserted = 1u;
            break;
        }
        if (e->rt_kind == rt_kind &&
            e->ret[0] == ret[0] &&
            e->ret[1] == ret[1] &&
            e->ret[2] == ret[2] &&
            e->ret[3] == ret[3] &&
            e->ret[4] == ret[4]) {
            ++e->count;
            inserted = 1u;
            break;
        }
    }
    if (inserted == 0u) {
        ++g_win_ovf;
    }

    int need_flush = 0;
    if (g_win_calls >= UE3_CT_WIN_CALLS &&
        __atomic_exchange_n(&g_flushing, 1u, __ATOMIC_ACQUIRE) == 0u) {
        ++g_win_id;
        g_snap.win_id = g_win_id;
        g_snap.calls = g_win_calls;
        g_snap.rbp_cnt = g_win_rbp;
        g_snap.scan_cnt = g_win_scan;
        g_snap.ovf_cnt = g_win_ovf;
        g_snap.rt_cnt[0] = g_win_rt[0];
        g_snap.rt_cnt[1] = g_win_rt[1];
        g_snap.rt_cnt[2] = g_win_rt[2];
        g_snap.rt_cnt[3] = g_win_rt[3];

        uint32_t top_n = 0u;
        uint64_t picked_lo = 0ULL;
        uint64_t picked_hi = 0ULL;
        for (uint32_t k = 0u; k < UE3_CT_TOP_K; ++k) {
            uint64_t best_cnt = 0ULL;
            uint32_t best_idx = UE3_CT_SLOTS;
            for (uint32_t i = 0u; i < UE3_CT_SLOTS; ++i) {
                uint64_t bit = 1ULL << (i & 63u);
                uint64_t mask = (i < 64u) ? picked_lo : picked_hi;
                if (g_table[i].used != 0u && (mask & bit) == 0ULL && g_table[i].count > best_cnt) {
                    best_cnt = g_table[i].count;
                    best_idx = i;
                }
            }
            if (best_idx >= UE3_CT_SLOTS) {
                break;
            }
            if (best_idx < 64u) {
                picked_lo |= (1ULL << best_idx);
            } else {
                picked_hi |= (1ULL << (best_idx - 64u));
            }
            struct ue3_ct_entry *dst = &g_snap.top[top_n];
            const struct ue3_ct_entry *src = &g_table[best_idx];
            dst->ret[0] = src->ret[0];
            dst->ret[1] = src->ret[1];
            dst->ret[2] = src->ret[2];
            dst->ret[3] = src->ret[3];
            dst->ret[4] = src->ret[4];
            dst->rt_kind = src->rt_kind;
            dst->used = 1u;
            dst->count = src->count;
            ++top_n;
        }
        g_snap.top_n = top_n;

        /* Reset window table and counters (scalar loops, zero memset). */
        for (uint32_t i = 0u; i < UE3_CT_SLOTS; ++i) {
            ((volatile uint32_t *)&g_table[i].used)[0] = 0u;
            ((volatile uint64_t *)&g_table[i].count)[0] = 0ULL;
        }
        g_win_calls = 0ULL;
        g_win_rbp = 0ULL;
        g_win_scan = 0ULL;
        g_win_ovf = 0ULL;
        g_win_rt[0] = 0ULL;
        g_win_rt[1] = 0ULL;
        g_win_rt[2] = 0ULL;
        g_win_rt[3] = 0ULL;

        need_flush = 1;
    }

    __atomic_store_n(&g_lock, 0u, __ATOMIC_RELEASE);
    return need_flush;
}

/* Slow path called from ue3_scene_caller_trace.S with all NEON/FP regs saved. */
void ue3_caller_trace_flush_window(void)
{
    if (lift_session_log_line) {
        char line[512];
        const char *mode = "rbp";
        if (g_snap.scan_cnt > 0ULL && g_snap.rbp_cnt > 0ULL) {
            mode = "mix";
        } else if (g_snap.scan_cnt > 0ULL) {
            mode = "scan";
        }

        (void)snprintf(
            line, sizeof(line),
            "[UE3_CALLERS] win=%u calls=%llu mode=%s rbp=%llu scan=%llu ovf=%llu rt=%llu/%llu/%llu/%llu top=%u",
            (unsigned)g_snap.win_id,
            (unsigned long long)g_snap.calls,
            mode,
            (unsigned long long)g_snap.rbp_cnt,
            (unsigned long long)g_snap.scan_cnt,
            (unsigned long long)g_snap.ovf_cnt,
            (unsigned long long)g_snap.rt_cnt[0],
            (unsigned long long)g_snap.rt_cnt[1],
            (unsigned long long)g_snap.rt_cnt[2],
            (unsigned long long)g_snap.rt_cnt[3],
            (unsigned)g_snap.top_n);
        lift_session_log_line(line);

        for (uint32_t i = 0u; i < g_snap.top_n; i += 2u) {
            const struct ue3_ct_entry *a = &g_snap.top[i];
            if (i + 1u < g_snap.top_n) {
                const struct ue3_ct_entry *b = &g_snap.top[i + 1u];
                (void)snprintf(
                    line, sizeof(line),
                    "[UE3_CALLERS] win=%u #%u n=%llu rt=%u s=%llx,%llx,%llx,%llx,%llx | #%u n=%llu rt=%u s=%llx,%llx,%llx,%llx,%llx",
                    (unsigned)g_snap.win_id,
                    (unsigned)(i + 1u),
                    (unsigned long long)a->count,
                    (unsigned)a->rt_kind,
                    (unsigned long long)a->ret[0],
                    (unsigned long long)a->ret[1],
                    (unsigned long long)a->ret[2],
                    (unsigned long long)a->ret[3],
                    (unsigned long long)a->ret[4],
                    (unsigned)(i + 2u),
                    (unsigned long long)b->count,
                    (unsigned)b->rt_kind,
                    (unsigned long long)b->ret[0],
                    (unsigned long long)b->ret[1],
                    (unsigned long long)b->ret[2],
                    (unsigned long long)b->ret[3],
                    (unsigned long long)b->ret[4]);
            } else {
                (void)snprintf(
                    line, sizeof(line),
                    "[UE3_CALLERS] win=%u #%u n=%llu rt=%u s=%llx,%llx,%llx,%llx,%llx",
                    (unsigned)g_snap.win_id,
                    (unsigned)(i + 1u),
                    (unsigned long long)a->count,
                    (unsigned)a->rt_kind,
                    (unsigned long long)a->ret[0],
                    (unsigned long long)a->ret[1],
                    (unsigned long long)a->ret[2],
                    (unsigned long long)a->ret[3],
                    (unsigned long long)a->ret[4]);
            }
            lift_session_log_line(line);
        }
    }
    __atomic_store_n(&g_flushing, 0u, __ATOMIC_RELEASE);
}
