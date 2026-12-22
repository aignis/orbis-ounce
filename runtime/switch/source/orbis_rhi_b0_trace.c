#include <stdint.h>
#include <stdio.h>

/* OrbisRHI B0 trace (OFF by default, pure GPR hooks for .S trampolines).
 * Hook functions called from orbis_rhi_b0_trace.S MUST make zero external calls
 * and compile with -mgeneral-regs-only so Thor SIMD/FP registers are untouched.
 */

#define ORBIS_RHI_GFX_CTX_OFF 0x2776db0ull
#define ORBIS_RHI_CTX_ADD     0x180ull
#define ORBIS_RHI_VB0_OFF     0x208a0ull
#define ORBIS_RHI_SLOTS_PROBE 8u

__attribute__((weak)) extern void lift_session_log_line(const char *line);

struct b0_sample {
    uint64_t idx_ptr;
    uint64_t dcb;
    uint64_t cmd_before;
    uint64_t cmd_after;
    uint64_t vb0_ptr;
    uint32_t prim_type;
    uint32_t num_prims;
    uint32_t start_idx;
    uint32_t idx_cnt;
    uint32_t idx_fmt;
    uint32_t vb0_size;
    uint32_t vb0_stride;
    uint8_t match_kind; /* 0=miss, 1=24e, 2=24o, 3=40e, 4=40o */
    uint8_t match_slot;
    uint8_t valid;
};

/* Active End(0x1636500) state */
static uint32_t g_in_end;
static uint32_t g_end_prim_type;
static uint32_t g_end_start_idx;
static uint32_t g_end_num_prims;
static uint32_t g_end_draws;
static uint32_t g_end_idx_cnt;
static uint64_t g_end_idx_ptr;
static uint64_t g_end_dcb_before;
static uint64_t g_end_begin_before;
static uint64_t g_end_cmd_before;
static uint64_t g_end_draw_dcb;
static uint64_t g_last_dcb;

/* Per-window (300 frames) and total counters */
static uint64_t g_flip_seq;
static uint64_t g_frame_qres;

static uint64_t g_w_end, g_w_d0, g_w_d1, g_w_dgt1;
static uint64_t g_w_gnm, g_w_gnm_in;
static uint64_t g_w_dcb_chg, g_w_rollover;
static uint64_t g_w_m24e, g_w_m24o, g_w_m40e, g_w_m40o, g_w_mmiss;
static uint64_t g_w_vb0_ok, g_w_qres;
static uint64_t g_w_pt_cnt[8], g_w_pt_ok[8], g_w_pt_other;

static uint64_t g_t_end, g_t_d0, g_t_d1, g_t_dgt1;
static uint64_t g_t_gnm, g_t_gnm_in;
static uint64_t g_t_dcb_chg, g_t_rollover;
static uint64_t g_t_m24e, g_t_m24o, g_t_m40e, g_t_m40o, g_t_mmiss;
static uint64_t g_t_vb0_ok, g_t_qres;

static struct b0_sample g_w_samples[3];
static uint32_t g_w_sample_cnt;
static struct b0_sample g_last_samples[3];
static uint32_t g_last_sample_cnt;
static uint32_t g_closed;

static inline int is_guest_ptr(uint64_t p)
{
    return p > 0x10000ull;
}

static inline uint32_t expected_idx_cnt(uint32_t pt, uint32_t np)
{
    switch (pt) {
    case 0u: return np * 3u;
    case 1u: return np + 2u;
    case 2u: return np * 2u;
    case 3u: return np * 4u;
    case 4u: return np;
    default: return 0u;
    }
}

void orbis_rhi_b0_on_end_enter(uint64_t membase, uint64_t rhi_this,
                               uint32_t prim_type, uint32_t min_vtx,
                               uint32_t num_vtx, uint32_t start_idx,
                               uint32_t num_prims)
{
    (void)rhi_this;
    (void)min_vtx;
    (void)num_vtx;
    g_end_prim_type = prim_type;
    g_end_start_idx = start_idx;
    g_end_num_prims = num_prims;
    g_end_draws = 0u;
    g_end_idx_cnt = 0u;
    g_end_idx_ptr = 0ull;
    g_end_draw_dcb = 0ull;

    uint64_t dcb = __atomic_load_n(&g_last_dcb, __ATOMIC_RELAXED);
    g_end_dcb_before = dcb;
    g_end_begin_before = 0ull;
    g_end_cmd_before = 0ull;
    if (membase != 0 && is_guest_ptr(dcb)) {
        g_end_begin_before = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ull);
        g_end_cmd_before = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x08ull);
    }
    __atomic_store_n(&g_in_end, 1u, __ATOMIC_RELEASE);
}

void orbis_rhi_b0_on_gnm_draw_idx(uint64_t membase, uint64_t dcb,
                                  uint32_t idx_cnt, uint64_t idx_ptr,
                                  uint32_t flags)
{
    (void)membase;
    (void)flags;
    if (dcb != 0) {
        __atomic_store_n(&g_last_dcb, dcb, __ATOMIC_RELAXED);
    }
    __atomic_fetch_add(&g_w_gnm, 1ull, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_t_gnm, 1ull, __ATOMIC_RELAXED);

    if (__atomic_load_n(&g_in_end, __ATOMIC_ACQUIRE) != 0u) {
        __atomic_fetch_add(&g_w_gnm_in, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_gnm_in, 1ull, __ATOMIC_RELAXED);
        if (g_end_draws == 0u) {
            g_end_draw_dcb = dcb;
            g_end_idx_cnt = idx_cnt;
            g_end_idx_ptr = idx_ptr;
        }
        g_end_draws++;
    }
}

void orbis_rhi_b0_on_end_exit(uint64_t membase, uint64_t rhi_this)
{
    __atomic_store_n(&g_in_end, 0u, __ATOMIC_RELEASE);

    uint32_t draws = g_end_draws;
    __atomic_fetch_add(&g_w_end, 1ull, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_t_end, 1ull, __ATOMIC_RELAXED);
    if (draws == 0u) {
        __atomic_fetch_add(&g_w_d0, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_d0, 1ull, __ATOMIC_RELAXED);
    } else if (draws == 1u) {
        __atomic_fetch_add(&g_w_d1, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_d1, 1ull, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&g_w_dgt1, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_dgt1, 1ull, __ATOMIC_RELAXED);
    }

    uint64_t dcb_after = (draws > 0u && g_end_draw_dcb != 0ull)
                             ? g_end_draw_dcb
                             : __atomic_load_n(&g_last_dcb, __ATOMIC_RELAXED);
    uint64_t begin_after = 0ull;
    uint64_t cmd_after = 0ull;
    if (membase != 0 && is_guest_ptr(dcb_after)) {
        begin_after = *(const volatile uint64_t *)(uintptr_t)(membase + dcb_after + 0x00ull);
        cmd_after = *(const volatile uint64_t *)(uintptr_t)(membase + dcb_after + 0x08ull);
    }

    if (g_end_dcb_before != 0ull && dcb_after != 0ull) {
        if (dcb_after != g_end_dcb_before) {
            __atomic_fetch_add(&g_w_dcb_chg, 1ull, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_t_dcb_chg, 1ull, __ATOMIC_RELAXED);
        } else if (begin_after != g_end_begin_before || cmd_after < g_end_cmd_before) {
            __atomic_fetch_add(&g_w_rollover, 1ull, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_t_rollover, 1ull, __ATOMIC_RELAXED);
        }
    }

    if (draws != 1u || membase == 0) {
        return;
    }

    uint32_t pt = g_end_prim_type;
    uint32_t np = g_end_num_prims;
    uint32_t idx_cnt = g_end_idx_cnt;
    uint64_t idx_ptr = g_end_idx_ptr;
    uint32_t start_idx = g_end_start_idx;

    if (pt < 8u) {
        __atomic_fetch_add(&g_w_pt_cnt[pt], 1ull, __ATOMIC_RELAXED);
        uint32_t exp = expected_idx_cnt(pt, np);
        if (exp != 0u && idx_cnt == exp) {
            __atomic_fetch_add(&g_w_pt_ok[pt], 1ull, __ATOMIC_RELAXED);
        }
    } else {
        __atomic_fetch_add(&g_w_pt_other, 1ull, __ATOMIC_RELAXED);
    }

    uint32_t idx_fmt = 0u;
    uint8_t match_kind = 0u;
    uint8_t match_slot = 0u;
    if (is_guest_ptr(rhi_this)) {
        idx_fmt = *(const volatile uint32_t *)(uintptr_t)(membase + rhi_this + 0x7cull);
        for (uint32_t s = 0u; s < ORBIS_RHI_SLOTS_PROBE; s++) {
            uint64_t p24 = *(const volatile uint64_t *)(uintptr_t)(
                membase + rhi_this + 0x8ull + (uint64_t)s * 24ull);
            if (p24 != 0ull) {
                if (idx_ptr == p24) {
                    match_kind = 1u;
                    match_slot = (uint8_t)s;
                    break;
                }
                if (idx_ptr == p24 + (uint64_t)start_idx * 2ull ||
                    idx_ptr == p24 + (uint64_t)start_idx * 4ull) {
                    match_kind = 2u;
                    match_slot = (uint8_t)s;
                    break;
                }
            }
            uint64_t p40 = *(const volatile uint64_t *)(uintptr_t)(
                membase + rhi_this + 0x8ull + (uint64_t)s * 40ull);
            if (p40 != 0ull) {
                if (idx_ptr == p40) {
                    match_kind = 3u;
                    match_slot = (uint8_t)s;
                    break;
                }
                if (idx_ptr == p40 + (uint64_t)start_idx * 2ull ||
                    idx_ptr == p40 + (uint64_t)start_idx * 4ull) {
                    match_kind = 4u;
                    match_slot = (uint8_t)s;
                    break;
                }
            }
        }
    }

    if (match_kind == 1u) {
        __atomic_fetch_add(&g_w_m24e, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_m24e, 1ull, __ATOMIC_RELAXED);
    } else if (match_kind == 2u) {
        __atomic_fetch_add(&g_w_m24o, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_m24o, 1ull, __ATOMIC_RELAXED);
    } else if (match_kind == 3u) {
        __atomic_fetch_add(&g_w_m40e, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_m40e, 1ull, __ATOMIC_RELAXED);
    } else if (match_kind == 4u) {
        __atomic_fetch_add(&g_w_m40o, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_m40o, 1ull, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&g_w_mmiss, 1ull, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_t_mmiss, 1ull, __ATOMIC_RELAXED);
    }

    uint64_t vb0_ptr = 0ull;
    uint32_t vb0_size = 0u;
    uint32_t vb0_stride = 0u;
    uint64_t gfx = *(const volatile uint64_t *)(uintptr_t)(membase + ORBIS_RHI_GFX_CTX_OFF);
    if (is_guest_ptr(gfx)) {
        uint64_t ctx = gfx + ORBIS_RHI_CTX_ADD;
        vb0_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + ORBIS_RHI_VB0_OFF);
        vb0_size = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + ORBIS_RHI_VB0_OFF + 8ull);
        vb0_stride = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + ORBIS_RHI_VB0_OFF + 12ull);
        if (vb0_ptr != 0ull) {
            __atomic_fetch_add(&g_w_vb0_ok, 1ull, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_t_vb0_ok, 1ull, __ATOMIC_RELAXED);
        }
    }

    uint32_t ws = __atomic_load_n(&g_w_sample_cnt, __ATOMIC_RELAXED);
    if (ws < 3u) {
        struct b0_sample *w = &g_w_samples[ws];
        struct b0_sample *l = &g_last_samples[ws];
        w->idx_ptr = l->idx_ptr = idx_ptr;
        w->dcb = l->dcb = dcb_after;
        w->cmd_before = l->cmd_before = g_end_cmd_before;
        w->cmd_after = l->cmd_after = cmd_after;
        w->vb0_ptr = l->vb0_ptr = vb0_ptr;
        w->prim_type = l->prim_type = pt;
        w->num_prims = l->num_prims = np;
        w->start_idx = l->start_idx = start_idx;
        w->idx_cnt = l->idx_cnt = idx_cnt;
        w->idx_fmt = l->idx_fmt = idx_fmt;
        w->vb0_size = l->vb0_size = vb0_size;
        w->vb0_stride = l->vb0_stride = vb0_stride;
        w->match_kind = l->match_kind = match_kind;
        w->match_slot = l->match_slot = match_slot;
        w->valid = l->valid = 1u;
        __atomic_store_n(&g_w_sample_cnt, ws + 1u, __ATOMIC_RELAXED);
        if (ws + 1u > g_last_sample_cnt) {
            g_last_sample_cnt = ws + 1u;
        }
    }
}

void orbis_rhi_b0_on_query_result(void)
{
    __atomic_fetch_add(&g_frame_qres, 1ull, __ATOMIC_RELAXED);
}

static const char *match_tag(uint8_t kind)
{
    switch (kind) {
    case 1u: return "24e";
    case 2u: return "24o";
    case 3u: return "40e";
    case 4u: return "40o";
    default: return "miss";
    }
}

static void emit_b0_line(const char *tag, uint64_t seq, uint64_t frames,
                         uint64_t end_c, uint64_t d0, uint64_t d1, uint64_t dgt1,
                         uint64_t gnm, uint64_t gnm_in, uint64_t dcb_chg, uint64_t roll,
                         uint64_t m24e, uint64_t m24o, uint64_t m40e, uint64_t m40o,
                         uint64_t mmiss, uint64_t vb0_ok, uint64_t qres,
                         const uint64_t pt_cnt[8], const uint64_t pt_ok[8], uint64_t pt_other,
                         const struct b0_sample *samples, uint32_t scnt)
{
    char line[960];
    int pos = snprintf(line, sizeof(line),
        "[ORBIS_B0] %s f=%llu win=%llu end=%llu d0/1/gt=%llu/%llu/%llu "
        "gnm=%llu(in=%llu) dcb_chg=%llu roll=%llu "
        "m24=%llu/%llu m40=%llu/%llu miss=%llu vb0=%llu qres=%llu/f "
        "pt0=%llu/%llu pt1=%llu/%llu pt2=%llu/%llu oth=%llu",
        tag,
        (unsigned long long)seq,
        (unsigned long long)frames,
        (unsigned long long)end_c,
        (unsigned long long)d0,
        (unsigned long long)d1,
        (unsigned long long)dgt1,
        (unsigned long long)gnm,
        (unsigned long long)gnm_in,
        (unsigned long long)dcb_chg,
        (unsigned long long)roll,
        (unsigned long long)m24e,
        (unsigned long long)m24o,
        (unsigned long long)m40e,
        (unsigned long long)m40o,
        (unsigned long long)mmiss,
        (unsigned long long)vb0_ok,
        (unsigned long long)(frames ? (qres / frames) : 0ull),
        (unsigned long long)pt_ok[0], (unsigned long long)pt_cnt[0],
        (unsigned long long)pt_ok[1], (unsigned long long)pt_cnt[1],
        (unsigned long long)pt_ok[2], (unsigned long long)pt_cnt[2],
        (unsigned long long)pt_other);

    for (uint32_t i = 0u; i < scnt && i < 3u && pos > 0 && (size_t)pos < sizeof(line); i++) {
        const struct b0_sample *s = &samples[i];
        if (!s->valid) {
            continue;
        }
        int n = snprintf(line + pos, sizeof(line) - (size_t)pos,
            " | s%u(pt=%u np=%u cnt=%u st=%u fmt=%u ip=0x%llx m=%s#%u "
            "dcb=0x%llx cmd=0x%llx->0x%llx vb=0x%llx/%u/%u)",
            i, s->prim_type, s->num_prims, s->idx_cnt, s->start_idx, s->idx_fmt,
            (unsigned long long)s->idx_ptr, match_tag(s->match_kind), (unsigned)s->match_slot,
            (unsigned long long)s->dcb,
            (unsigned long long)s->cmd_before, (unsigned long long)s->cmd_after,
            (unsigned long long)s->vb0_ptr, s->vb0_size, s->vb0_stride);
        if (n < 0 || (size_t)(pos + n) >= sizeof(line)) {
            break;
        }
        pos += n;
    }

    if (pos > 0 && (size_t)pos < sizeof(line)) {
        if (lift_session_log_line) {
            lift_session_log_line(line);
        }
        fprintf(stderr, "%s\n", line);
    }
}

void orbis_rhi_b0_on_flip(void)
{
    uint64_t fq = __atomic_exchange_n(&g_frame_qres, 0ull, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_w_qres, fq, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_t_qres, fq, __ATOMIC_RELAXED);

    uint64_t seq = __atomic_add_fetch(&g_flip_seq, 1ull, __ATOMIC_RELAXED);
    if ((seq % 300ull) != 0ull) {
        return;
    }

    uint64_t pt_cnt[8], pt_ok[8];
    for (int i = 0; i < 8; i++) {
        pt_cnt[i] = __atomic_exchange_n(&g_w_pt_cnt[i], 0ull, __ATOMIC_RELAXED);
        pt_ok[i] = __atomic_exchange_n(&g_w_pt_ok[i], 0ull, __ATOMIC_RELAXED);
    }
    uint64_t pt_other = __atomic_exchange_n(&g_w_pt_other, 0ull, __ATOMIC_RELAXED);

    struct b0_sample samples[3];
    uint32_t scnt = __atomic_load_n(&g_w_sample_cnt, __ATOMIC_RELAXED);
    for (uint32_t i = 0u; i < 3u; i++) {
        samples[i] = g_w_samples[i];
        g_w_samples[i].valid = 0u;
    }
    __atomic_store_n(&g_w_sample_cnt, 0u, __ATOMIC_RELAXED);

    emit_b0_line("win", seq, 300ull,
        __atomic_exchange_n(&g_w_end, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_d0, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_d1, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_dgt1, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_gnm, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_gnm_in, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_dcb_chg, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_rollover, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_m24e, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_m24o, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_m40e, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_m40o, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_mmiss, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_vb0_ok, 0ull, __ATOMIC_RELAXED),
        __atomic_exchange_n(&g_w_qres, 0ull, __ATOMIC_RELAXED),
        pt_cnt, pt_ok, pt_other, samples, scnt);
}

void orbis_rhi_b0_on_close(void)
{
    if (__atomic_exchange_n(&g_closed, 1u, __ATOMIC_ACQ_REL) != 0u) {
        return;
    }
    uint64_t seq = __atomic_load_n(&g_flip_seq, __ATOMIC_RELAXED);
    uint64_t pt_cnt[8] = {0}, pt_ok[8] = {0};
    emit_b0_line("close", seq, seq ? seq : 1ull,
        __atomic_load_n(&g_t_end, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_d0, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_d1, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_dgt1, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_gnm, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_gnm_in, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_dcb_chg, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_rollover, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_m24e, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_m24o, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_m40e, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_m40o, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_mmiss, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_vb0_ok, __ATOMIC_RELAXED),
        __atomic_load_n(&g_t_qres, __ATOMIC_RELAXED),
        pt_cnt, pt_ok, 0ull, g_last_samples, g_last_sample_cnt);
}
