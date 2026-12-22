#include <stdint.h>
#include <stdio.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <time.h>
#endif

/* OrbisRHI B1 shadow validation (OFF by default, plan Astra #978).
 * Hook functions called from orbis_rhi_b1_shadow.S MUST make zero external calls
 * and compile with -mgeneral-regs-only so Thor SIMD/FP registers are untouched.
 */

#define ORBIS_RHI_GFX_CTX_OFF 0x2776db0ull
#define ORBIS_RHI_CTX_ADD     0x180ull
#define ORBIS_RHI_VB0_OFF     0x208a0ull

#define B1_MAX_SLOTS 32u
#define B1_MAX_DRAWS 2048u
#define B1_QHIST_BINS 8u
#define B1_SLOTS_PROBE 8u
#define B1_LOG_PERIOD 300ull
#define B1_NUM_PROFILES 4u

#ifndef ME1_ORBIS_B1_PROFILE
#define ME1_ORBIS_B1_PROFILE 2u
#endif

__attribute__((weak)) extern int lift_session_append_profile(const char *data, unsigned long size, int final);

enum b1_phase {
    B1_FREE = 0u,
    B1_WRITING = 1u,
    B1_READY = 2u,
    B1_READING = 3u,
    B1_RETIRED = 4u
};

struct b1_draw_rec {
    uint64_t dcb_guest_base;
    uint64_t ib_addr;
    uint64_t vb0_addr;
    uint32_t packet_dw;
    uint32_t index_count;
    uint32_t index_width;
    uint32_t start_idx;
    uint32_t prim_type;
    uint32_t vb0_size;
    uint32_t vb0_stride;
    uint32_t min_vtx;
    uint32_t num_vtx;
    uint32_t pad;
};

struct b1_slot {
    uint32_t phase;
    uint32_t count;
    uint32_t cursor;
    uint32_t last_packet_dw;
    uint8_t invalid;
    uint8_t seen;
    uint8_t pad[6];
    uint64_t dcb_guest_base;
    uint64_t ticket;
    uint64_t fence;
    struct b1_draw_rec records[B1_MAX_DRAWS];
};

static struct b1_slot g_slots[B1_MAX_SLOTS];
static uint64_t g_completed_gpu_tick;

/* Producer (guest thread) state */
static int32_t g_write_slot = -1;
static uint32_t g_alloc_cursor;
static uint32_t g_in_end;
static uint32_t g_end_prim_type;
static uint32_t g_end_min_vtx;
static uint32_t g_end_num_vtx;
static uint32_t g_end_start_idx;
static uint32_t g_end_draws;
static uint32_t g_end_idx_cnt;
static uint64_t g_end_idx_ptr;
static uint64_t g_end_dcb_base;
static uint32_t g_end_packet_dw;
static uint64_t g_end_enter_ticks;

/* Consumer (CP thread) state */
static int32_t g_cp_slot = -1;
static uint32_t g_cp_has_pm4;
static uint32_t g_cp_pm4_dw;
static uint32_t g_cp_ib_nesting;
static uint32_t g_cp_pred_active;
static uint32_t g_cp_query_state;
static uint32_t g_cp_last_dw;
static uint32_t g_cp_cand_run;
static uint32_t g_cp_prof_run[B1_NUM_PROFILES];
static uint64_t g_cp_vb_min_addr;
static uint64_t g_cp_vb_max_end;
static uint32_t g_cp_dbcc_active;
static uint32_t g_cp_has_extra;
static uint32_t g_cp_last_matched;
static uint8_t g_cp_seen;
static uint8_t g_cp_invalid;

/* Telemetry counters */
static uint64_t g_stat_prod_draws;
static uint64_t g_stat_prod_d0;
static uint64_t g_stat_prod_dgt1;
static uint64_t g_stat_slot_alloc_fail;
static uint64_t g_stat_slot_full;
static uint64_t g_stat_prod_order;
static uint64_t g_stat_submits_pub;
static uint64_t g_stat_submits_noslot;

static uint64_t g_stat_cp_begins;
static uint64_t g_stat_cp_begins_match;
static uint64_t g_stat_cp_begins_miss;
static uint64_t g_stat_cp_ends;
static uint64_t g_stat_cp_draws;
static uint64_t g_stat_candidates;

static uint64_t g_stat_rej_unmatched;
static uint64_t g_stat_rej_order;
static uint64_t g_stat_rej_ib_nesting;
static uint64_t g_stat_rej_pred_active;
static uint64_t g_stat_rej_query_state;
static uint64_t g_stat_rej_prim_type;
static uint64_t g_stat_rej_num_instances;
static uint64_t g_stat_rej_prim_restart;
static uint64_t g_stat_rej_vb_count;
static uint64_t g_stat_rej_vtx_offset;
static uint64_t g_stat_rej_inst_offset;
static uint64_t g_stat_rej_aliasing;
static uint64_t g_stat_rej_mismatch_ib;
static uint64_t g_stat_rej_mismatch_icnt;
static uint64_t g_stat_rej_mismatch_iw;
static uint64_t g_stat_rej_mismatch_vb;
static uint64_t g_stat_rej_mismatch_stride;
static uint64_t g_stat_rej_min_vtx;
static uint64_t g_stat_rej_dbcc;
static uint64_t g_stat_rej_query_only_active;
static uint64_t g_stat_rej_query_only_unknown;

static uint64_t g_stat_m24;
static uint64_t g_stat_m40;
static uint64_t g_stat_cand_runs;
static uint64_t g_stat_cand_run_max;
static uint64_t g_stat_cand_run_ge4;
static uint64_t g_stat_copy_ticks;

struct b1_profile_stats {
    uint64_t cand;
    uint64_t runs;
    uint64_t run_max;
    uint64_t run_ge4;
};
static struct b1_profile_stats g_prof_stats[B1_NUM_PROFILES];

static uint64_t g_qstate_hist[B1_QHIST_BINS];
static uint32_t g_closed;

#if ME1_ORBIS_RHI_B1_ACTIVE
static uint32_t g_cp_act_run;
static uint64_t g_stat_act_exec;
static uint64_t g_stat_act_runs;
static uint64_t g_stat_act_run_max;
static uint64_t g_stat_act_run_ge4;
static uint64_t g_stat_act_fb_unm;
static uint64_t g_stat_act_fb_ord;
static uint64_t g_stat_act_fb_ib;
static uint64_t g_stat_act_fb_pred;
static uint64_t g_stat_act_fb_q;
static uint64_t g_stat_act_fb_dbcc;
static uint64_t g_stat_act_fb_pt;
static uint64_t g_stat_act_fb_inst;
static uint64_t g_stat_act_fb_rst;
static uint64_t g_stat_act_fb_vbc;
static uint64_t g_stat_act_fb_voff;
static uint64_t g_stat_act_fb_ioff;
static uint64_t g_stat_act_fb_ali;
static uint64_t g_stat_act_fb_mvtx;
static uint64_t g_stat_act_fb_m_vb;
#endif

static inline uint64_t read_ticks(void)
{
#ifdef __SWITCH__
    return armGetSystemTick();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static inline uint64_t ticks_to_ns(uint64_t ticks)
{
#ifdef __SWITCH__
    return armTicksToNs(ticks);
#else
    return ticks;
#endif
}

static inline void finish_run_counter(uint32_t *run_ptr, uint64_t *runs_ptr,
                                      uint64_t *max_ptr, uint64_t *ge4_ptr)
{
    uint32_t run = *run_ptr;
    if (run == 0u) {
        return;
    }
    *run_ptr = 0u;
    __atomic_fetch_add(runs_ptr, 1ull, __ATOMIC_RELAXED);
    if (run >= 4u) {
        __atomic_fetch_add(ge4_ptr, 1ull, __ATOMIC_RELAXED);
    }
    uint64_t cur_max = __atomic_load_n(max_ptr, __ATOMIC_RELAXED);
    while ((uint64_t)run > cur_max) {
        if (__atomic_compare_exchange_n(max_ptr, &cur_max, (uint64_t)run,
                                        1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            break;
        }
    }
}

static inline void finish_cand_run(void)
{
    finish_run_counter(&g_cp_cand_run, &g_stat_cand_runs,
                       &g_stat_cand_run_max, &g_stat_cand_run_ge4);
}

static inline void finish_all_runs(void)
{
    finish_cand_run();
    for (uint32_t i = 0u; i < B1_NUM_PROFILES; i++) {
        finish_run_counter(&g_cp_prof_run[i], &g_prof_stats[i].runs,
                           &g_prof_stats[i].run_max, &g_prof_stats[i].run_ge4);
    }
#if ME1_ORBIS_RHI_B1_ACTIVE
    finish_run_counter(&g_cp_act_run, &g_stat_act_runs,
                       &g_stat_act_run_max, &g_stat_act_run_ge4);
#endif
}

static inline int is_guest_ptr(uint64_t p)
{
    return p > 0x10000ull;
}

static inline uint32_t map_index_width(uint32_t idx_fmt)
{
    if (idx_fmt == 0u || idx_fmt == 2u) {
        return 2u;
    }
    if (idx_fmt == 1u || idx_fmt == 4u) {
        return 4u;
    }
    return 0u;
}

static int32_t get_or_alloc_write_slot(uint64_t dcb_guest_base)
{
    if (dcb_guest_base == 0ull) {
        return -1;
    }
    if (g_write_slot >= 0 && (uint32_t)g_write_slot < B1_MAX_SLOTS) {
        struct b1_slot *s = &g_slots[g_write_slot];
        if (__atomic_load_n(&s->phase, __ATOMIC_RELAXED) == B1_WRITING &&
            s->dcb_guest_base == dcb_guest_base) {
            return g_write_slot;
        }
    }
    for (uint32_t i = 0u; i < B1_MAX_SLOTS; i++) {
        struct b1_slot *s = &g_slots[i];
        if (__atomic_load_n(&s->phase, __ATOMIC_RELAXED) == B1_WRITING &&
            s->dcb_guest_base == dcb_guest_base) {
            g_write_slot = (int32_t)i;
            return (int32_t)i;
        }
    }

    uint64_t completed = __atomic_load_n(&g_completed_gpu_tick, __ATOMIC_ACQUIRE);
    for (uint32_t n = 0u; n < B1_MAX_SLOTS; n++) {
        uint32_t i = (g_alloc_cursor + n) % B1_MAX_SLOTS;
        struct b1_slot *s = &g_slots[i];
        uint32_t p = __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE);
        if (p == B1_FREE || (p == B1_RETIRED && completed >= s->fence)) {
            s->dcb_guest_base = dcb_guest_base;
            s->ticket = 0ull;
            s->count = 0u;
            s->cursor = 0u;
            s->last_packet_dw = 0u;
            s->invalid = 0u;
            s->seen = 0u;
            __atomic_store_n(&s->phase, B1_WRITING, __ATOMIC_RELEASE);
            g_alloc_cursor = (i + 1u) % B1_MAX_SLOTS;
            g_write_slot = (int32_t)i;
            return (int32_t)i;
        }
    }
    __atomic_fetch_add(&g_stat_slot_alloc_fail, 1ull, __ATOMIC_RELAXED);
    return -1;
}

/* Pure GPR hooks called from orbis_rhi_b1_shadow.S (0 external calls). */
void orbis_rhi_b1_on_end_enter(uint64_t membase, uint64_t rhi_this,
                               uint32_t prim_type, uint32_t min_vtx,
                               uint32_t num_vtx, uint32_t start_idx,
                               uint32_t num_prims)
{
    (void)membase;
    (void)rhi_this;
    (void)num_prims;
    g_end_prim_type = prim_type;
    g_end_min_vtx = min_vtx;
    g_end_num_vtx = num_vtx;
    g_end_start_idx = start_idx;
    g_end_draws = 0u;
    g_end_idx_cnt = 0u;
    g_end_idx_ptr = 0ull;
    g_end_dcb_base = 0ull;
    g_end_packet_dw = 0u;
    g_end_enter_ticks = read_ticks();
    __atomic_store_n(&g_in_end, 1u, __ATOMIC_RELEASE);
}

void orbis_rhi_b1_on_gnm_draw_idx(uint64_t membase, uint64_t dcb,
                                  uint32_t idx_cnt, uint64_t idx_ptr,
                                  uint32_t flags)
{
    (void)flags;
    if (__atomic_load_n(&g_in_end, __ATOMIC_ACQUIRE) == 0u) {
        return;
    }
    if (g_end_draws == 0u) {
        g_end_idx_cnt = idx_cnt;
        g_end_idx_ptr = idx_ptr;
        if (membase != 0ull && is_guest_ptr(dcb)) {
            /* Gnmx DCB layout (verified in _fn_0x13c440/_fn_0x13b830):
             * +0x00 = m_beginptr, +0x08 = m_endptr, +0x10 = m_cmdptr. */
            uint64_t begin_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ull);
            uint64_t cmd_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ull);
            if (is_guest_ptr(begin_ptr) && cmd_ptr >= begin_ptr) {
                g_end_dcb_base = begin_ptr;
                g_end_packet_dw = (uint32_t)((cmd_ptr - begin_ptr) >> 2);
            }
        }
    }
    g_end_draws++;
}

void orbis_rhi_b1_on_end_exit(uint64_t membase, uint64_t rhi_this)
{
    __atomic_store_n(&g_in_end, 0u, __ATOMIC_RELEASE);

    uint64_t end_ticks = read_ticks();
    uint64_t enter_ticks = g_end_enter_ticks;
    if (end_ticks > enter_ticks) {
        __atomic_fetch_add(&g_stat_copy_ticks, end_ticks - enter_ticks, __ATOMIC_RELAXED);
    }

    uint32_t draws = g_end_draws;
    if (draws == 0u) {
        __atomic_fetch_add(&g_stat_prod_d0, 1ull, __ATOMIC_RELAXED);
        return;
    }
    if (draws > 1u) {
        __atomic_fetch_add(&g_stat_prod_dgt1, 1ull, __ATOMIC_RELAXED);
        return;
    }
    if (membase == 0ull || g_end_dcb_base == 0ull) {
        return;
    }

    uint32_t idx_fmt = 0u;
    if (is_guest_ptr(rhi_this)) {
        idx_fmt = *(const volatile uint32_t *)(uintptr_t)(membase + rhi_this + 0x7cull);
        uint32_t m24 = 0u;
        uint32_t m40 = 0u;
        for (uint32_t s = 0u; s < B1_SLOTS_PROBE; s++) {
            uint64_t p24 = *(const volatile uint64_t *)(uintptr_t)(
                membase + rhi_this + 0x8ull + (uint64_t)s * 24ull);
            if (p24 != 0ull &&
                (g_end_idx_ptr == p24 ||
                 g_end_idx_ptr == p24 + (uint64_t)g_end_start_idx * 2ull ||
                 g_end_idx_ptr == p24 + (uint64_t)g_end_start_idx * 4ull)) {
                m24 = 1u;
                break;
            }
            uint64_t p40 = *(const volatile uint64_t *)(uintptr_t)(
                membase + rhi_this + 0x8ull + (uint64_t)s * 40ull);
            if (p40 != 0ull &&
                (g_end_idx_ptr == p40 ||
                 g_end_idx_ptr == p40 + (uint64_t)g_end_start_idx * 2ull ||
                 g_end_idx_ptr == p40 + (uint64_t)g_end_start_idx * 4ull)) {
                m40 = 1u;
                break;
            }
        }
        if (m24) {
            __atomic_fetch_add(&g_stat_m24, 1ull, __ATOMIC_RELAXED);
        } else if (m40) {
            __atomic_fetch_add(&g_stat_m40, 1ull, __ATOMIC_RELAXED);
        }
    }

    int32_t sidx = get_or_alloc_write_slot(g_end_dcb_base);
    if (sidx < 0) {
        return;
    }
    struct b1_slot *slot = &g_slots[sidx];
    if (slot->invalid) {
        return;
    }
    if (slot->seen && g_end_packet_dw <= slot->last_packet_dw) {
        slot->invalid = 1u;
        __atomic_fetch_add(&g_stat_prod_order, 1ull, __ATOMIC_RELAXED);
        return;
    }
    slot->seen = 1u;
    slot->last_packet_dw = g_end_packet_dw;

    if (slot->count >= B1_MAX_DRAWS) {
        __atomic_fetch_add(&g_stat_slot_full, 1ull, __ATOMIC_RELAXED);
        return;
    }

    uint32_t index_width = map_index_width(idx_fmt);

    uint64_t vb0_addr = 0ull;
    uint32_t vb0_size = 0u;
    uint32_t vb0_stride = 0u;
    uint64_t gfx = *(const volatile uint64_t *)(uintptr_t)(membase + ORBIS_RHI_GFX_CTX_OFF);
    if (is_guest_ptr(gfx)) {
        uint64_t ctx = gfx + ORBIS_RHI_CTX_ADD;
        vb0_addr = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + ORBIS_RHI_VB0_OFF);
        vb0_size = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + ORBIS_RHI_VB0_OFF + 8ull);
        vb0_stride = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + ORBIS_RHI_VB0_OFF + 12ull);
    }

    struct b1_draw_rec *rec = &slot->records[slot->count++];
    rec->dcb_guest_base = g_end_dcb_base;
    rec->packet_dw = g_end_packet_dw;
    rec->ib_addr = g_end_idx_ptr;
    rec->index_count = g_end_idx_cnt;
    rec->index_width = index_width;
    rec->start_idx = g_end_start_idx;
    rec->prim_type = g_end_prim_type;
    rec->vb0_addr = vb0_addr;
    rec->vb0_size = vb0_size;
    rec->vb0_stride = vb0_stride;
    rec->min_vtx = g_end_min_vtx;
    rec->num_vtx = g_end_num_vtx;
    rec->pad = 0u;

    __atomic_fetch_add(&g_stat_prod_draws, 1ull, __ATOMIC_RELAXED);
}

/* C ABI exposed to bridge and CP (E1) */
void me1_orbis_b1_update_gpu_tick(uint64_t completed_gpu_tick)
{
    uint64_t cur = __atomic_load_n(&g_completed_gpu_tick, __ATOMIC_RELAXED);
    while (completed_gpu_tick > cur) {
        if (__atomic_compare_exchange_n(&g_completed_gpu_tick, &cur, completed_gpu_tick,
                                        1, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
            break;
        }
    }
}

void me1_orbis_b1_on_submit_ticket(uint64_t dcb_guest_base, uint64_t ticket)
{
    if (dcb_guest_base == 0ull || ticket == 0ull) {
        return;
    }
    for (uint32_t i = 0u; i < B1_MAX_SLOTS; i++) {
        struct b1_slot *s = &g_slots[i];
        uint32_t p = __atomic_load_n(&s->phase, __ATOMIC_RELAXED);
        if ((p == B1_READY || p == B1_READING || p == B1_RETIRED) &&
            s->dcb_guest_base == dcb_guest_base && s->ticket == ticket) {
            return;
        }
    }
    for (uint32_t i = 0u; i < B1_MAX_SLOTS; i++) {
        struct b1_slot *s = &g_slots[i];
        if (__atomic_load_n(&s->phase, __ATOMIC_RELAXED) == B1_WRITING &&
            s->dcb_guest_base == dcb_guest_base) {
            s->ticket = ticket;
            s->cursor = 0u;
            s->seen = 0u;
            s->last_packet_dw = 0u;
            if (g_write_slot == (int32_t)i) {
                g_write_slot = -1;
            }
            __atomic_store_n(&s->phase, B1_READY, __ATOMIC_RELEASE);
            __atomic_fetch_add(&g_stat_submits_pub, 1ull, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_stat_submits_noslot, 1ull, __ATOMIC_RELAXED);
}

void me1_orbis_b1_cp_begin(uint64_t dcb_guest_base, uint64_t ticket, uint64_t completed_gpu_tick)
{
    me1_orbis_b1_update_gpu_tick(completed_gpu_tick);
    __atomic_fetch_add(&g_stat_cp_begins, 1ull, __ATOMIC_RELAXED);

    finish_all_runs();
    g_cp_slot = -1;
    g_cp_has_pm4 = 0u;
    g_cp_has_extra = 0u;
    g_cp_invalid = 0u;
    g_cp_seen = 0u;
    g_cp_last_dw = 0u;

    if (dcb_guest_base == 0ull || ticket == 0ull) {
        __atomic_fetch_add(&g_stat_cp_begins_miss, 1ull, __ATOMIC_RELAXED);
        return;
    }

    for (uint32_t i = 0u; i < B1_MAX_SLOTS; i++) {
        struct b1_slot *s = &g_slots[i];
        if (__atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) == B1_READY &&
            s->dcb_guest_base == dcb_guest_base && s->ticket == ticket) {
            s->cursor = 0u;
            __atomic_store_n(&s->phase, B1_READING, __ATOMIC_RELAXED);
            g_cp_slot = (int32_t)i;
            __atomic_fetch_add(&g_stat_cp_begins_match, 1ull, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_stat_cp_begins_miss, 1ull, __ATOMIC_RELAXED);
}

void me1_orbis_b1_cp_pm4_draw(uint32_t packet_dw, uint32_t ib_nesting,
                              uint32_t pred_active, uint32_t query_state)
{
    g_cp_pm4_dw = packet_dw;
    g_cp_ib_nesting = ib_nesting;
    g_cp_pred_active = pred_active;
    g_cp_query_state = query_state;
    g_cp_has_pm4 = 1u;

    uint32_t bin = (query_state < B1_QHIST_BINS - 1u) ? query_state : (B1_QHIST_BINS - 1u);
    __atomic_fetch_add(&g_qstate_hist[bin], 1ull, __ATOMIC_RELAXED);
}

void me1_orbis_b1_cp_set_extra(uint64_t vb_min_addr, uint64_t vb_max_end, uint32_t dbcc_active)
{
    g_cp_vb_min_addr = vb_min_addr;
    g_cp_vb_max_end = vb_max_end;
    g_cp_dbcc_active = dbcc_active;
    g_cp_has_extra = 1u;
}

void me1_orbis_b1_cp_validate_draw(uint64_t ib_addr, uint32_t index_count,
                                   uint32_t index_width, uint32_t prim_type,
                                   uint32_t num_instances, uint32_t prim_restart,
                                   uint32_t vb_count, uint64_t vb0_addr,
                                   uint32_t vb0_stride, int32_t vtx_offset,
                                   uint32_t inst_offset, uint32_t aliasing_or_gpu_mod,
                                   uint64_t current_gpu_tick)
{
    (void)current_gpu_tick;
    __atomic_fetch_add(&g_stat_cp_draws, 1ull, __ATOMIC_RELAXED);

    uint64_t vb_min_addr = g_cp_has_extra ? g_cp_vb_min_addr : 0ull;
    uint64_t vb_max_end = g_cp_has_extra ? g_cp_vb_max_end : 0ull;
    uint32_t dbcc_active = g_cp_has_extra ? g_cp_dbcc_active : 0u;
    g_cp_has_extra = 0u;

    if (g_cp_has_pm4 == 0u || g_cp_slot < 0) {
        g_cp_has_pm4 = 0u;
        finish_all_runs();
        __atomic_fetch_add(&g_stat_rej_unmatched, 1ull, __ATOMIC_RELAXED);
        return;
    }
    g_cp_has_pm4 = 0u;

    struct b1_slot *slot = &g_slots[g_cp_slot];
    if (slot->invalid || g_cp_invalid || (g_cp_seen && g_cp_pm4_dw <= g_cp_last_dw)) {
        g_cp_invalid = 1u;
        finish_all_runs();
        __atomic_fetch_add(&g_stat_rej_order, 1ull, __ATOMIC_RELAXED);
        return;
    }
    g_cp_seen = 1u;
    g_cp_last_dw = g_cp_pm4_dw;

    while (slot->cursor < slot->count && slot->records[slot->cursor].packet_dw < g_cp_pm4_dw) {
        slot->cursor++;
    }
    if (slot->cursor >= slot->count || slot->records[slot->cursor].packet_dw != g_cp_pm4_dw) {
        finish_all_runs();
        __atomic_fetch_add(&g_stat_rej_unmatched, 1ull, __ATOMIC_RELAXED);
        return;
    }
    const struct b1_draw_rec *rec = &slot->records[slot->cursor++];
    g_cp_last_matched = 1u;

    uint32_t ok = 1u;
    uint32_t ok_no_query = 1u;
    if (g_cp_ib_nesting != 0u) {
        __atomic_fetch_add(&g_stat_rej_ib_nesting, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (g_cp_pred_active != 0u) {
        __atomic_fetch_add(&g_stat_rej_pred_active, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (g_cp_query_state != 0u) {
        __atomic_fetch_add(&g_stat_rej_query_state, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    /* Normalized OrbisRHI prim_type == 0 is TriangleList. */
    if (prim_type != 0u || rec->prim_type != 0u) {
        __atomic_fetch_add(&g_stat_rej_prim_type, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (num_instances != 1u) {
        __atomic_fetch_add(&g_stat_rej_num_instances, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (prim_restart != 0u) {
        __atomic_fetch_add(&g_stat_rej_prim_restart, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (vb_count != 1u) {
        __atomic_fetch_add(&g_stat_rej_vb_count, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (vtx_offset != 0) {
        __atomic_fetch_add(&g_stat_rej_vtx_offset, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (inst_offset != 0u) {
        __atomic_fetch_add(&g_stat_rej_inst_offset, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (aliasing_or_gpu_mod != 0u) {
        __atomic_fetch_add(&g_stat_rej_aliasing, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (rec->min_vtx != 0u || rec->num_vtx == 0u) {
        __atomic_fetch_add(&g_stat_rej_min_vtx, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (ib_addr != rec->ib_addr) {
        __atomic_fetch_add(&g_stat_rej_mismatch_ib, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (index_count != rec->index_count) {
        __atomic_fetch_add(&g_stat_rej_mismatch_icnt, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (index_width != rec->index_width || (index_width != 2u && index_width != 4u)) {
        __atomic_fetch_add(&g_stat_rej_mismatch_iw, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (vb0_addr != rec->vb0_addr) {
        __atomic_fetch_add(&g_stat_rej_mismatch_vb, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (vb0_stride != rec->vb0_stride || vb0_stride == 0u) {
        __atomic_fetch_add(&g_stat_rej_mismatch_stride, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
        ok_no_query = 0u;
    }
    if (dbcc_active != 0u) {
        __atomic_fetch_add(&g_stat_rej_dbcc, 1ull, __ATOMIC_RELAXED);
    }

    uint32_t base_ok = (g_cp_ib_nesting == 0u && g_cp_pred_active == 0u &&
                        g_cp_query_state == 0u &&
                        prim_type == 0u && rec->prim_type == 0u &&
                        num_instances == 1u && prim_restart == 0u &&
                        vtx_offset == 0 && inst_offset == 0u &&
                        aliasing_or_gpu_mod == 0u && rec->num_vtx != 0u &&
                        ib_addr == rec->ib_addr && index_count == rec->index_count &&
                        index_width == rec->index_width &&
                        (index_width == 2u || index_width == 4u));
    uint32_t stride_ok = (vb0_stride == rec->vb0_stride && vb0_stride != 0u);
    uint32_t vb0_ok = (vb0_addr == rec->vb0_addr) && stride_ok;
    uint32_t single_stream_range = (vb_min_addr != 0ull && vb_max_end > vb_min_addr &&
                                    rec->vb0_size > 0u && vb_min_addr >= rec->vb0_addr &&
                                    vb_max_end <= rec->vb0_addr + (uint64_t)rec->vb0_size);

    uint32_t p_ok[B1_NUM_PROFILES];
    p_ok[0] = base_ok && (rec->min_vtx == 0u) && (vb_count == 1u) && vb0_ok;
    p_ok[1] = base_ok && (vb_count == 1u) && vb0_ok;
    p_ok[2] = base_ok && (vb_count >= 1u) && vb0_ok && single_stream_range;
    p_ok[3] = base_ok && (vb_count >= 1u) && stride_ok;

    for (uint32_t i = 0u; i < B1_NUM_PROFILES; i++) {
        if (p_ok[i]) {
            __atomic_fetch_add(&g_prof_stats[i].cand, 1ull, __ATOMIC_RELAXED);
            g_cp_prof_run[i]++;
        } else {
            finish_run_counter(&g_cp_prof_run[i], &g_prof_stats[i].runs,
                               &g_prof_stats[i].run_max, &g_prof_stats[i].run_ge4);
        }
    }

    if (ok) {
        __atomic_fetch_add(&g_stat_candidates, 1ull, __ATOMIC_RELAXED);
        g_cp_cand_run++;
    } else {
        finish_cand_run();
        if (ok_no_query) {
            if (g_cp_query_state == 1u) {
                __atomic_fetch_add(&g_stat_rej_query_only_active, 1ull, __ATOMIC_RELAXED);
            } else if (g_cp_query_state == 2u) {
                __atomic_fetch_add(&g_stat_rej_query_only_unknown, 1ull, __ATOMIC_RELAXED);
            }
        }
    }
}

#if ME1_ORBIS_RHI_B1_ACTIVE
static inline void finish_active_run(void)
{
    finish_run_counter(&g_cp_act_run, &g_stat_act_runs,
                       &g_stat_act_run_max, &g_stat_act_run_ge4);
}

uint32_t me1_orbis_b1_cp_try_active(uint32_t profile,
                                    uint32_t prim_type,
                                    uint32_t num_instances,
                                    uint32_t prim_restart,
                                    uint32_t vb_count,
                                    uint64_t vb0_addr,
                                    uint32_t vb0_stride,
                                    uint64_t vb_min_addr,
                                    uint64_t vb_max_end,
                                    int32_t vtx_offset,
                                    uint32_t inst_offset,
                                    uint32_t dbcc_active,
                                    uint32_t aliasing_or_gpu_mod,
                                    uint64_t *out_ib_addr,
                                    uint32_t *out_index_count,
                                    uint32_t *out_index_width)
{
    __atomic_fetch_add(&g_stat_cp_draws, 1ull, __ATOMIC_RELAXED);
    g_cp_has_extra = 0u;
    g_cp_last_matched = 0u;

    if (g_cp_has_pm4 == 0u || g_cp_slot < 0) {
        g_cp_has_pm4 = 0u;
        finish_active_run();
        __atomic_fetch_add(&g_stat_act_fb_unm, 1ull, __ATOMIC_RELAXED);
        return 0u;
    }
    g_cp_has_pm4 = 0u;

    struct b1_slot *slot = &g_slots[g_cp_slot];
    if (slot->invalid || g_cp_invalid || (g_cp_seen && g_cp_pm4_dw <= g_cp_last_dw)) {
        g_cp_invalid = 1u;
        finish_active_run();
        __atomic_fetch_add(&g_stat_act_fb_ord, 1ull, __ATOMIC_RELAXED);
        return 0u;
    }
    g_cp_seen = 1u;
    g_cp_last_dw = g_cp_pm4_dw;

    while (slot->cursor < slot->count && slot->records[slot->cursor].packet_dw < g_cp_pm4_dw) {
        slot->cursor++;
    }
    if (slot->cursor >= slot->count || slot->records[slot->cursor].packet_dw != g_cp_pm4_dw) {
        finish_active_run();
        __atomic_fetch_add(&g_stat_act_fb_unm, 1ull, __ATOMIC_RELAXED);
        return 0u;
    }
    const struct b1_draw_rec *rec = &slot->records[slot->cursor++];
    g_cp_last_matched = 1u;

    uint32_t ok = 1u;
    if (g_cp_ib_nesting != 0u || rec->ib_addr == 0ull || rec->index_count == 0u ||
        (rec->index_width != 2u && rec->index_width != 4u)) {
        __atomic_fetch_add(&g_stat_act_fb_ib, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (g_cp_pred_active != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_pred, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (g_cp_query_state != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_q, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (dbcc_active != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_dbcc, 1ull, __ATOMIC_RELAXED);
    }
    if (prim_type != 0u || rec->prim_type != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_pt, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (num_instances != 1u) {
        __atomic_fetch_add(&g_stat_act_fb_inst, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (prim_restart != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_rst, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if ((profile <= 1u && vb_count != 1u) || (profile >= 2u && vb_count == 0u)) {
        __atomic_fetch_add(&g_stat_act_fb_vbc, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (vtx_offset != 0) {
        __atomic_fetch_add(&g_stat_act_fb_voff, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (inst_offset != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_ioff, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if (aliasing_or_gpu_mod != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_ali, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }
    if ((profile == 0u && (rec->min_vtx != 0u || rec->num_vtx == 0u)) ||
        (profile >= 1u && rec->num_vtx == 0u)) {
        __atomic_fetch_add(&g_stat_act_fb_mvtx, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }

    uint32_t stride_ok = (vb0_stride == rec->vb0_stride && vb0_stride != 0u);
    uint32_t vb0_ok = (vb0_addr == rec->vb0_addr) && stride_ok;
    uint32_t single_stream_range = (vb_min_addr != 0ull && vb_max_end > vb_min_addr &&
                                    rec->vb0_size > 0u && vb_min_addr >= rec->vb0_addr &&
                                    vb_max_end <= rec->vb0_addr + (uint64_t)rec->vb0_size);
    uint32_t vb_ok = 0u;
    if (profile <= 1u) {
        vb_ok = vb0_ok;
    } else if (profile == 2u) {
        vb_ok = vb0_ok && single_stream_range;
    } else {
        vb_ok = stride_ok;
    }
    if (!vb_ok) {
        __atomic_fetch_add(&g_stat_act_fb_m_vb, 1ull, __ATOMIC_RELAXED);
        ok = 0u;
    }

    if (!ok) {
        finish_active_run();
        return 0u;
    }

    *out_ib_addr = rec->ib_addr;
    *out_index_count = rec->index_count;
    *out_index_width = rec->index_width;
    return 1u;
}

void me1_orbis_b1_cp_finish_active(uint32_t ib_ali)
{
    if (ib_ali != 0u) {
        __atomic_fetch_add(&g_stat_act_fb_ali, 1ull, __ATOMIC_RELAXED);
        finish_active_run();
        return;
    }
    __atomic_fetch_add(&g_stat_act_exec, 1ull, __ATOMIC_RELAXED);
    g_cp_act_run++;
}

uint32_t me1_orbis_b1_cp_query_state(void)
{
    return g_cp_query_state;
}

uint32_t me1_orbis_b1_cp_last_matched(void)
{
    return g_cp_last_matched;
}

__attribute__((weak)) extern void me1_orbis_b2_quota_on_close(void);
#endif

static void emit_b1_summary(const char *tag)
{
    uint64_t ticks = __atomic_load_n(&g_stat_copy_ticks, __ATOMIC_RELAXED);
    uint64_t copy_ns = ticks_to_ns(ticks);

    char line[2048];
    int n = snprintf(
        line, sizeof(line),
        "[ORBIS_B1_SHADOW] %s ends=%llu prod=%llu(d0=%llu dgt1=%llu ord=%llu full=%llu afail=%llu m24=%llu m40=%llu copy_ns=%llu) "
        "sub(pub=%llu noslot=%llu) cp(beg=%llu match=%llu miss=%llu draws=%llu cand=%llu runs=%llu max=%llu ge4=%llu) "
        "rej(unm=%llu ord=%llu ib=%llu pred=%llu q=%llu qonly_act=%llu qonly_unk=%llu pt=%llu inst=%llu rst=%llu "
        "vbc=%llu voff=%llu ioff=%llu ali=%llu mvtx=%llu dbcc=%llu m_ib=%llu m_cnt=%llu m_iw=%llu m_vb=%llu m_str=%llu) "
        "p0(cand=%llu runs=%llu max=%llu ge4=%llu) p1(cand=%llu runs=%llu max=%llu ge4=%llu) "
        "p2(cand=%llu runs=%llu max=%llu ge4=%llu) p3(cand=%llu runs=%llu max=%llu ge4=%llu) "
        "qhist=[0:%llu,1:%llu,2:%llu,3:%llu,4:%llu,5:%llu,6:%llu,7p:%llu]\n",
        tag,
        (unsigned long long)__atomic_load_n(&g_stat_cp_ends, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_prod_draws, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_prod_d0, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_prod_dgt1, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_prod_order, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_slot_full, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_slot_alloc_fail, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_m24, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_m40, __ATOMIC_RELAXED),
        (unsigned long long)copy_ns,
        (unsigned long long)__atomic_load_n(&g_stat_submits_pub, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_submits_noslot, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cp_begins, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cp_begins_match, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cp_begins_miss, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cp_draws, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_candidates, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cand_runs, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cand_run_max, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_cand_run_ge4, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_unmatched, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_order, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_ib_nesting, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_pred_active, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_query_state, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_query_only_active, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_query_only_unknown, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_prim_type, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_num_instances, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_prim_restart, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_vb_count, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_vtx_offset, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_inst_offset, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_aliasing, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_min_vtx, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_dbcc, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_mismatch_ib, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_mismatch_icnt, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_mismatch_iw, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_mismatch_vb, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_rej_mismatch_stride, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[0].cand, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[0].runs, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[0].run_max, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[0].run_ge4, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[1].cand, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[1].runs, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[1].run_max, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[1].run_ge4, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[2].cand, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[2].runs, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[2].run_max, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[2].run_ge4, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[3].cand, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[3].runs, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[3].run_max, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_prof_stats[3].run_ge4, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[0], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[1], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[2], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[3], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[4], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[5], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[6], __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_qstate_hist[7], __ATOMIC_RELAXED));
    if (n > 0 && (size_t)n < sizeof(line)) {
        if (lift_session_append_profile) {
            (void)lift_session_append_profile(line, (unsigned long)n, 1);
        }
        fprintf(stderr, "%s", line);
    }
#if ME1_ORBIS_RHI_B1_ACTIVE
    n = snprintf(
        line, sizeof(line),
        "[ORBIS_B1_ACTIVE] %s prof=%u exec=%llu runs=%llu max=%llu ge4=%llu m24=%llu m40=%llu "
        "fb(unm=%llu ord=%llu ib=%llu pred=%llu q=%llu dbcc=%llu pt=%llu inst=%llu rst=%llu "
        "vbc=%llu voff=%llu ioff=%llu ali=%llu mvtx=%llu m_vb=%llu)\n",
        tag,
        (unsigned)ME1_ORBIS_B1_PROFILE,
        (unsigned long long)__atomic_load_n(&g_stat_act_exec, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_runs, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_run_max, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_run_ge4, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_m24, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_m40, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_unm, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_ord, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_ib, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_pred, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_q, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_dbcc, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_pt, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_inst, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_rst, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_vbc, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_voff, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_ioff, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_ali, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_mvtx, __ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&g_stat_act_fb_m_vb, __ATOMIC_RELAXED));
    if (n > 0 && (size_t)n < sizeof(line)) {
        if (lift_session_append_profile) {
            (void)lift_session_append_profile(line, (unsigned long)n, 1);
        }
        fprintf(stderr, "%s", line);
    }
#endif
}

void me1_orbis_b1_cp_end(uint64_t dcb_guest_base, uint64_t ticket, uint64_t last_gpu_tick)
{
    finish_all_runs();
    if (g_cp_slot >= 0) {
        struct b1_slot *slot = &g_slots[g_cp_slot];
        if (slot->dcb_guest_base == dcb_guest_base && slot->ticket == ticket) {
            slot->fence = last_gpu_tick;
            __atomic_store_n(&slot->phase, B1_RETIRED, __ATOMIC_RELEASE);
        }
        g_cp_slot = -1;
    }
    uint64_t ends = __atomic_add_fetch(&g_stat_cp_ends, 1ull, __ATOMIC_RELAXED);
    if ((ends % B1_LOG_PERIOD) == 0ull) {
        emit_b1_summary("win");
    }
}

void orbis_rhi_b1_shadow_on_close(void)
{
    if (__atomic_exchange_n(&g_closed, 1u, __ATOMIC_ACQ_REL) != 0u) {
        return;
    }
    emit_b1_summary("close");
#if ME1_ORBIS_RHI_B1_ACTIVE
    if (me1_orbis_b2_quota_on_close) {
        me1_orbis_b2_quota_on_close();
    }
#endif
}
