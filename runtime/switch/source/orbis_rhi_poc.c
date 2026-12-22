#include <stdint.h>
#include <stdio.h>

/* OrbisRHI PoC P1a (shadow observer, OFF by default, pure GPR hooks).
 * Hook functions called from orbis_rhi_poc.S MUST make zero external calls
 * and keep -mgeneral-regs-only cleanliness so SIMD/FP registers (v0..v31)
 * used by Thor lifted code (e.g., MinZ/MaxZ in RHISetViewport) are untouched. */

#define ORBIS_RHI_POC_GFX_CTX_OFF 0x2776db0ull

__attribute__((weak)) extern void lift_session_log_line(const char *line);

static uint64_t g_frame_rhi_draw_idx;
static uint64_t g_frame_rhi_draw_idx_up;
static uint64_t g_frame_rhi_draw_prim;
static uint64_t g_frame_rhi_set_bss;
static uint64_t g_frame_rhi_set_vp;
static uint64_t g_frame_gnm_draw_idx;
static uint64_t g_frame_gnm_draw_idx_auto;

static uint64_t g_frame_set_rt;
static uint64_t g_frame_set_rtm;
static uint64_t g_frame_set_rhi_d;
static uint64_t g_frame_set_rhi_c;
static uint64_t g_frame_set_shreg;
static uint64_t g_frame_set_tsharp;
static uint64_t g_frame_set_ssharp;
static uint64_t g_frame_set_blend;
static uint64_t g_frame_set_gnm_d;

static uint64_t g_frame_num_prims;
static uint64_t g_frame_prim_hist[8];
static uint64_t g_frame_prim_other;
static uint32_t g_frame_last_prim_type;

static uint64_t g_frame_gfx_ctx_nn;
static uint64_t g_frame_dcb_nn;
static uint64_t g_last_gfx_ctx;
static uint64_t g_last_dcb;
static uint64_t g_flip_seq;

struct setter_cache64_entry {
    uint64_t k0;
    uint64_t k1;
    uint64_t k2;
    uint64_t k3;
    uint64_t valid;
};

struct setter_reuse_state {
    uint64_t last_rdi;
    uint64_t last_k0;
    uint64_t last_k1;
    uint64_t last_k2;
    uint64_t last_k3;
    uint64_t has_last;
    uint64_t frame_same;
    uint64_t frame_hit64;
    struct setter_cache64_entry cache[64];
};

static struct setter_reuse_state g_reuse_bss;
static struct setter_reuse_state g_reuse_blend;
static struct setter_reuse_state g_reuse_gnm_d;
static struct setter_reuse_state g_reuse_tsharp;
static struct setter_reuse_state g_reuse_ssharp;

static inline void record_setter_reuse(struct setter_reuse_state *st,
                                       uint64_t rdi, uint64_t k0, uint64_t k1,
                                       uint64_t k2, uint64_t k3)
{
    if (st->has_last &&
        st->last_rdi == rdi && st->last_k0 == k0 &&
        st->last_k1 == k1 && st->last_k2 == k2 && st->last_k3 == k3) {
        __atomic_fetch_add(&st->frame_same, 1ull, __ATOMIC_RELAXED);
    } else {
        st->last_rdi = rdi;
        st->last_k0 = k0;
        st->last_k1 = k1;
        st->last_k2 = k2;
        st->last_k3 = k3;
        st->has_last = 1ull;
    }

    uint64_t h = (k0 * 0x9e3779b97f4a7c15ull) ^ (k1 * 0xbf58476d1ce4e5b9ull) ^
                 (k2 * 0x94d049bb133111ebull) ^ (k3 * 0xd6e8feb86659fd93ull);
    uint32_t idx = (uint32_t)((h ^ (h >> 32)) & 63u);
    struct setter_cache64_entry *e = &st->cache[idx];
    if (e->valid && e->k0 == k0 && e->k1 == k1 && e->k2 == k2 && e->k3 == k3) {
        __atomic_fetch_add(&st->frame_hit64, 1ull, __ATOMIC_RELAXED);
    } else {
        e->k0 = k0;
        e->k1 = k1;
        e->k2 = k2;
        e->k3 = k3;
        e->valid = 1ull;
    }
}

static inline uint64_t hash_guest_desc(uint64_t membase, uint64_t ptr,
                                       uint32_t count, uint32_t desc_bytes)
{
    uint64_t h = 0xcbf29ce484222325ull;
    if (membase != 0 && ptr != 0 && count != 0u) {
        uint32_t n = count > 8u ? 8u : count;
        uint32_t total = n * desc_bytes;
        const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(membase + ptr);
        for (uint32_t i = 0; i < total; i++) {
            h ^= (uint64_t)p[i];
            h *= 0x100000001b3ull;
        }
    }
    return h;
}

static inline uint64_t read_gfx_ctx(uint64_t membase)
{
    if (membase == 0) {
        return 0;
    }
    return *(const volatile uint64_t *)(uintptr_t)(membase + ORBIS_RHI_POC_GFX_CTX_OFF);
}

static inline void record_prim(uint32_t prim_type, uint32_t num_prims)
{
    if (prim_type < 8u) {
        __atomic_fetch_add(&g_frame_prim_hist[prim_type], 1ull, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&g_frame_prim_other, 1ull, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&g_frame_last_prim_type, prim_type, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_frame_num_prims, (uint64_t)num_prims, __ATOMIC_RELAXED);
}

static inline void record_gfx_ctx(uint64_t membase)
{
    uint64_t gfx = read_gfx_ctx(membase);
    if (gfx != 0) {
        __atomic_fetch_add(&g_frame_gfx_ctx_nn, 1ull, __ATOMIC_RELAXED);
        __atomic_store_n(&g_last_gfx_ctx, gfx, __ATOMIC_RELAXED);
    }
}

void orbis_rhi_poc_on_rhi_draw_idx(uint64_t membase, uint64_t idx_buf,
                                   uint32_t prim_type, uint64_t guest_rsp)
{
    (void)idx_buf;
    uint32_t num_prims = 0;
    if (membase != 0 && guest_rsp > 0x1000ull) {
        num_prims = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsp + 8ull);
    }
    __atomic_fetch_add(&g_frame_rhi_draw_idx, 1ull, __ATOMIC_RELAXED);
    record_prim(prim_type, num_prims);
    record_gfx_ctx(membase);
}

void orbis_rhi_poc_on_rhi_draw_idx_up(uint64_t membase, uint64_t rhi_this,
                                      uint32_t prim_type, uint32_t min_vtx,
                                      uint32_t num_vtx, uint32_t start_idx,
                                      uint32_t num_prims)
{
    (void)rhi_this;
    (void)min_vtx;
    (void)num_vtx;
    (void)start_idx;
    __atomic_fetch_add(&g_frame_rhi_draw_idx_up, 1ull, __ATOMIC_RELAXED);
    record_prim(prim_type, num_prims);
    record_gfx_ctx(membase);
}

void orbis_rhi_poc_on_rhi_draw_prim(uint64_t membase, uint32_t prim_type,
                                    uint32_t base_vertex, uint32_t num_prims)
{
    (void)base_vertex;
    __atomic_fetch_add(&g_frame_rhi_draw_prim, 1ull, __ATOMIC_RELAXED);
    record_prim(prim_type, num_prims);
    record_gfx_ctx(membase);
}

void orbis_rhi_poc_on_rhi_set_bss(uint64_t membase, uint64_t rdi,
                                   uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8)
{
    __atomic_fetch_add(&g_frame_rhi_set_bss, 1ull, __ATOMIC_RELAXED);
    record_setter_reuse(&g_reuse_bss, rdi, rsi, rdx, rcx, r8);
    record_gfx_ctx(membase);
}

void orbis_rhi_poc_on_rhi_set_vp(uint64_t membase, uint32_t min_x, uint32_t min_y,
                                 uint32_t max_x, uint32_t max_y)
{
    (void)min_x;
    (void)min_y;
    (void)max_x;
    (void)max_y;
    __atomic_fetch_add(&g_frame_rhi_set_vp, 1ull, __ATOMIC_RELAXED);
    record_gfx_ctx(membase);
}

void orbis_rhi_poc_on_gnm_draw_idx(uint64_t membase, uint64_t dcb_ptr, uint32_t idx_count)
{
    (void)membase;
    (void)idx_count;
    __atomic_fetch_add(&g_frame_gnm_draw_idx, 1ull, __ATOMIC_RELAXED);
    if (dcb_ptr != 0) {
        __atomic_fetch_add(&g_frame_dcb_nn, 1ull, __ATOMIC_RELAXED);
        __atomic_store_n(&g_last_dcb, dcb_ptr, __ATOMIC_RELAXED);
    }
}

void orbis_rhi_poc_on_gnm_draw_idx_auto(uint64_t membase, uint64_t dcb_ptr, uint32_t idx_count)
{
    (void)membase;
    (void)idx_count;
    __atomic_fetch_add(&g_frame_gnm_draw_idx_auto, 1ull, __ATOMIC_RELAXED);
    if (dcb_ptr != 0) {
        __atomic_fetch_add(&g_frame_dcb_nn, 1ull, __ATOMIC_RELAXED);
        __atomic_store_n(&g_last_dcb, dcb_ptr, __ATOMIC_RELAXED);
    }
}

void orbis_rhi_poc_on_set_rt(void) { __atomic_fetch_add(&g_frame_set_rt, 1ull, __ATOMIC_RELAXED); }
void orbis_rhi_poc_on_set_rtm(void) { __atomic_fetch_add(&g_frame_set_rtm, 1ull, __ATOMIC_RELAXED); }
void orbis_rhi_poc_on_set_rhi_d(void) { __atomic_fetch_add(&g_frame_set_rhi_d, 1ull, __ATOMIC_RELAXED); }
void orbis_rhi_poc_on_set_rhi_c(void) { __atomic_fetch_add(&g_frame_set_rhi_c, 1ull, __ATOMIC_RELAXED); }
void orbis_rhi_poc_on_set_shreg(uint64_t membase, uint64_t dcb, uint32_t stage,
                                uint32_t start_reg, uint64_t values,
                                uint32_t num_dwords)
{
    (void)membase;
    (void)dcb;
    (void)stage;
    (void)start_reg;
    (void)values;
    (void)num_dwords;
    __atomic_fetch_add(&g_frame_set_shreg, 1ull, __ATOMIC_RELAXED);
}
void orbis_rhi_poc_on_set_tsharp(uint64_t membase, uint64_t rdi,
                                  uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8)
{
    uint64_t stage_slot = ((uint64_t)(uint32_t)rsi << 32) | (uint64_t)(uint32_t)rdx;
    uint64_t count = (uint64_t)(uint32_t)rcx;
    uint64_t dh = hash_guest_desc(membase, r8, (uint32_t)rcx, 32u);
    __atomic_fetch_add(&g_frame_set_tsharp, 1ull, __ATOMIC_RELAXED);
    record_setter_reuse(&g_reuse_tsharp, rdi, stage_slot, count, dh, 0ull);
}
void orbis_rhi_poc_on_set_ssharp(uint64_t membase, uint64_t rdi,
                                  uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8)
{
    uint64_t stage_slot = ((uint64_t)(uint32_t)rsi << 32) | (uint64_t)(uint32_t)rdx;
    uint64_t count = (uint64_t)(uint32_t)rcx;
    uint64_t dh = hash_guest_desc(membase, r8, (uint32_t)rcx, 16u);
    __atomic_fetch_add(&g_frame_set_ssharp, 1ull, __ATOMIC_RELAXED);
    record_setter_reuse(&g_reuse_ssharp, rdi, stage_slot, count, dh, 0ull);
}
void orbis_rhi_poc_on_set_blend(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx)
{
    __atomic_fetch_add(&g_frame_set_blend, 1ull, __ATOMIC_RELAXED);
    record_setter_reuse(&g_reuse_blend, rdi, rsi, rdx, rcx, 0ull);
}
void orbis_rhi_poc_on_set_gnm_d(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx)
{
    __atomic_fetch_add(&g_frame_set_gnm_d, 1ull, __ATOMIC_RELAXED);
    record_setter_reuse(&g_reuse_gnm_d, rdi, rsi, rdx, rcx, 0ull);
}

void orbis_rhi_poc_on_flip(void)
{
    uint64_t seq = __atomic_add_fetch(&g_flip_seq, 1ull, __ATOMIC_RELAXED);
    uint64_t rhi_idx = __atomic_exchange_n(&g_frame_rhi_draw_idx, 0ull, __ATOMIC_RELAXED);
    uint64_t rhi_idx_up = __atomic_exchange_n(&g_frame_rhi_draw_idx_up, 0ull, __ATOMIC_RELAXED);
    uint64_t rhi_prim = __atomic_exchange_n(&g_frame_rhi_draw_prim, 0ull, __ATOMIC_RELAXED);
    uint64_t gnm_idx = __atomic_exchange_n(&g_frame_gnm_draw_idx, 0ull, __ATOMIC_RELAXED);
    uint64_t gnm_auto = __atomic_exchange_n(&g_frame_gnm_draw_idx_auto, 0ull, __ATOMIC_RELAXED);
    uint64_t set_bss = __atomic_exchange_n(&g_frame_rhi_set_bss, 0ull, __ATOMIC_RELAXED);
    uint64_t set_vp = __atomic_exchange_n(&g_frame_rhi_set_vp, 0ull, __ATOMIC_RELAXED);
    uint64_t set_rt = __atomic_exchange_n(&g_frame_set_rt, 0ull, __ATOMIC_RELAXED);
    uint64_t set_rtm = __atomic_exchange_n(&g_frame_set_rtm, 0ull, __ATOMIC_RELAXED);
    uint64_t set_rhi_d = __atomic_exchange_n(&g_frame_set_rhi_d, 0ull, __ATOMIC_RELAXED);
    uint64_t set_rhi_c = __atomic_exchange_n(&g_frame_set_rhi_c, 0ull, __ATOMIC_RELAXED);
    uint64_t set_shreg = __atomic_exchange_n(&g_frame_set_shreg, 0ull, __ATOMIC_RELAXED);
    uint64_t set_tsharp = __atomic_exchange_n(&g_frame_set_tsharp, 0ull, __ATOMIC_RELAXED);
    uint64_t set_ssharp = __atomic_exchange_n(&g_frame_set_ssharp, 0ull, __ATOMIC_RELAXED);
    uint64_t set_blend = __atomic_exchange_n(&g_frame_set_blend, 0ull, __ATOMIC_RELAXED);
    uint64_t set_gnm_d = __atomic_exchange_n(&g_frame_set_gnm_d, 0ull, __ATOMIC_RELAXED);
    uint64_t num_prims = __atomic_exchange_n(&g_frame_num_prims, 0ull, __ATOMIC_RELAXED);
    uint32_t last_pt = __atomic_exchange_n(&g_frame_last_prim_type, 0u, __ATOMIC_RELAXED);
    uint64_t pt0 = __atomic_exchange_n(&g_frame_prim_hist[0], 0ull, __ATOMIC_RELAXED);
    uint64_t pt1 = __atomic_exchange_n(&g_frame_prim_hist[1], 0ull, __ATOMIC_RELAXED);
    uint64_t pt2 = __atomic_exchange_n(&g_frame_prim_hist[2], 0ull, __ATOMIC_RELAXED);
    uint64_t pt3 = __atomic_exchange_n(&g_frame_prim_hist[3], 0ull, __ATOMIC_RELAXED);
    uint64_t pt4 = __atomic_exchange_n(&g_frame_prim_hist[4], 0ull, __ATOMIC_RELAXED);
    uint64_t pt_other = __atomic_exchange_n(&g_frame_prim_other, 0ull, __ATOMIC_RELAXED);
    for (int i = 5; i < 8; i++) {
        pt_other += __atomic_exchange_n(&g_frame_prim_hist[i], 0ull, __ATOMIC_RELAXED);
    }
    uint64_t gfx_nn = __atomic_exchange_n(&g_frame_gfx_ctx_nn, 0ull, __ATOMIC_RELAXED);
    uint64_t dcb_nn = __atomic_exchange_n(&g_frame_dcb_nn, 0ull, __ATOMIC_RELAXED);
    uint64_t last_gfx = __atomic_load_n(&g_last_gfx_ctx, __ATOMIC_RELAXED);
    uint64_t last_dcb = __atomic_load_n(&g_last_dcb, __ATOMIC_RELAXED);

    static uint64_t w_rhi_idx, w_rhi_idx_up, w_rhi_prim, w_gnm_idx, w_gnm_auto;
    static uint64_t w_set_bss, w_set_vp, w_num_prims;
    static uint64_t w_set_rt, w_set_rtm, w_set_rhi_d, w_set_rhi_c;
    static uint64_t w_set_shreg, w_set_tsharp, w_set_ssharp, w_set_blend, w_set_gnm_d;
    static uint64_t w_pt0, w_pt1, w_pt2, w_pt3, w_pt4, w_pt_other;
    static uint64_t w_gfx_nn, w_dcb_nn;
    static uint64_t t_rhi_draws, t_gnm_draws, t_set_bss, t_set_vp, t_num_prims;

    __atomic_fetch_add(&w_rhi_idx, rhi_idx, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_rhi_idx_up, rhi_idx_up, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_rhi_prim, rhi_prim, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_gnm_idx, gnm_idx, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_gnm_auto, gnm_auto, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_bss, set_bss, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_vp, set_vp, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_rt, set_rt, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_rtm, set_rtm, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_rhi_d, set_rhi_d, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_rhi_c, set_rhi_c, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_shreg, set_shreg, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_tsharp, set_tsharp, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_ssharp, set_ssharp, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_blend, set_blend, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_set_gnm_d, set_gnm_d, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_num_prims, num_prims, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_pt0, pt0, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_pt1, pt1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_pt2, pt2, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_pt3, pt3, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_pt4, pt4, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_pt_other, pt_other, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_gfx_nn, gfx_nn, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_dcb_nn, dcb_nn, __ATOMIC_RELAXED);

    uint64_t tot_rhi = __atomic_add_fetch(&t_rhi_draws, rhi_idx + rhi_idx_up + rhi_prim, __ATOMIC_RELAXED);
    uint64_t tot_gnm = __atomic_add_fetch(&t_gnm_draws, gnm_idx + gnm_auto, __ATOMIC_RELAXED);
    uint64_t tot_bss = __atomic_add_fetch(&t_set_bss, set_bss, __ATOMIC_RELAXED);
    uint64_t tot_vp = __atomic_add_fetch(&t_set_vp, set_vp, __ATOMIC_RELAXED);
    uint64_t tot_prims = __atomic_add_fetch(&t_num_prims, num_prims, __ATOMIC_RELAXED);

    static uint64_t w_same_bss, w_hit_bss, w_same_blend, w_hit_blend;
    static uint64_t w_same_gnm_d, w_hit_gnm_d, w_same_tsharp, w_hit_tsharp;
    static uint64_t w_same_ssharp, w_hit_ssharp;
    __atomic_fetch_add(&w_same_bss, __atomic_exchange_n(&g_reuse_bss.frame_same, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_hit_bss, __atomic_exchange_n(&g_reuse_bss.frame_hit64, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_same_blend, __atomic_exchange_n(&g_reuse_blend.frame_same, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_hit_blend, __atomic_exchange_n(&g_reuse_blend.frame_hit64, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_same_gnm_d, __atomic_exchange_n(&g_reuse_gnm_d.frame_same, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_hit_gnm_d, __atomic_exchange_n(&g_reuse_gnm_d.frame_hit64, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_same_tsharp, __atomic_exchange_n(&g_reuse_tsharp.frame_same, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_hit_tsharp, __atomic_exchange_n(&g_reuse_tsharp.frame_hit64, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_same_ssharp, __atomic_exchange_n(&g_reuse_ssharp.frame_same, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_fetch_add(&w_hit_ssharp, __atomic_exchange_n(&g_reuse_ssharp.frame_hit64, 0ull, __ATOMIC_RELAXED), __ATOMIC_RELAXED);

    if ((seq % 60ull) != 0ull) {
        return;
    }

    uint64_t wr_idx = __atomic_exchange_n(&w_rhi_idx, 0ull, __ATOMIC_RELAXED);
    uint64_t wr_up = __atomic_exchange_n(&w_rhi_idx_up, 0ull, __ATOMIC_RELAXED);
    uint64_t wr_prim = __atomic_exchange_n(&w_rhi_prim, 0ull, __ATOMIC_RELAXED);
    uint64_t wg_idx = __atomic_exchange_n(&w_gnm_idx, 0ull, __ATOMIC_RELAXED);
    uint64_t wg_auto = __atomic_exchange_n(&w_gnm_auto, 0ull, __ATOMIC_RELAXED);
    uint64_t w_bss = __atomic_exchange_n(&w_set_bss, 0ull, __ATOMIC_RELAXED);
    uint64_t w_vp = __atomic_exchange_n(&w_set_vp, 0ull, __ATOMIC_RELAXED);
    uint64_t w_rt = __atomic_exchange_n(&w_set_rt, 0ull, __ATOMIC_RELAXED);
    uint64_t w_rtm = __atomic_exchange_n(&w_set_rtm, 0ull, __ATOMIC_RELAXED);
    uint64_t w_rhi_d = __atomic_exchange_n(&w_set_rhi_d, 0ull, __ATOMIC_RELAXED);
    uint64_t w_rhi_c = __atomic_exchange_n(&w_set_rhi_c, 0ull, __ATOMIC_RELAXED);
    uint64_t w_shreg = __atomic_exchange_n(&w_set_shreg, 0ull, __ATOMIC_RELAXED);
    uint64_t w_tsharp = __atomic_exchange_n(&w_set_tsharp, 0ull, __ATOMIC_RELAXED);
    uint64_t w_ssharp = __atomic_exchange_n(&w_set_ssharp, 0ull, __ATOMIC_RELAXED);
    uint64_t w_blend = __atomic_exchange_n(&w_set_blend, 0ull, __ATOMIC_RELAXED);
    uint64_t w_gnm_d = __atomic_exchange_n(&w_set_gnm_d, 0ull, __ATOMIC_RELAXED);
    uint64_t w_prims = __atomic_exchange_n(&w_num_prims, 0ull, __ATOMIC_RELAXED);
    uint64_t wp0 = __atomic_exchange_n(&w_pt0, 0ull, __ATOMIC_RELAXED);
    uint64_t wp1 = __atomic_exchange_n(&w_pt1, 0ull, __ATOMIC_RELAXED);
    uint64_t wp2 = __atomic_exchange_n(&w_pt2, 0ull, __ATOMIC_RELAXED);
    uint64_t wp3 = __atomic_exchange_n(&w_pt3, 0ull, __ATOMIC_RELAXED);
    uint64_t wp4 = __atomic_exchange_n(&w_pt4, 0ull, __ATOMIC_RELAXED);
    uint64_t wpo = __atomic_exchange_n(&w_pt_other, 0ull, __ATOMIC_RELAXED);
    uint64_t w_gfx = __atomic_exchange_n(&w_gfx_nn, 0ull, __ATOMIC_RELAXED);
    uint64_t w_dcb = __atomic_exchange_n(&w_dcb_nn, 0ull, __ATOMIC_RELAXED);

    char line[448];
    int n = snprintf(line, sizeof(line),
        "[orbis-rhi-poc] flips=%llu avg60(rhi=%llu[idx=%llu,up=%llu,prim=%llu] gnm=%llu[idx=%llu,auto=%llu] "
        "bss=%llu vp=%llu prims=%llu gfx_nn=%llu dcb_nn=%llu) "
        "tot(rhi=%llu gnm=%llu bss=%llu vp=%llu prims=%llu) "
        "pt0..4=%llu,%llu,%llu,%llu,%llu other=%llu last_pt=%u last_gfx=0x%llx last_dcb=0x%llx",
        (unsigned long long)seq,
        (unsigned long long)((wr_idx + wr_up + wr_prim) / 60ull),
        (unsigned long long)(wr_idx / 60ull),
        (unsigned long long)(wr_up / 60ull),
        (unsigned long long)(wr_prim / 60ull),
        (unsigned long long)((wg_idx + wg_auto) / 60ull),
        (unsigned long long)(wg_idx / 60ull),
        (unsigned long long)(wg_auto / 60ull),
        (unsigned long long)(w_bss / 60ull),
        (unsigned long long)(w_vp / 60ull),
        (unsigned long long)(w_prims / 60ull),
        (unsigned long long)(w_gfx / 60ull),
        (unsigned long long)(w_dcb / 60ull),
        (unsigned long long)tot_rhi,
        (unsigned long long)tot_gnm,
        (unsigned long long)tot_bss,
        (unsigned long long)tot_vp,
        (unsigned long long)tot_prims,
        (unsigned long long)wp0, (unsigned long long)wp1, (unsigned long long)wp2,
        (unsigned long long)wp3, (unsigned long long)wp4, (unsigned long long)wpo,
        last_pt,
        (unsigned long long)last_gfx,
        (unsigned long long)last_dcb);
    if (n > 0) {
        if (lift_session_log_line) {
            lift_session_log_line(line);
        }
        fprintf(stderr, "%s\n", line);
    }

    char sline[256];
    int sn = snprintf(sline, sizeof(sline),
        "[orbis-rhi-poc] setters: rt=%llu rtm=%llu rhi_d=%llu rhi_c=%llu "
        "shreg=%llu tsharp=%llu ssharp=%llu blend=%llu gnm_d=%llu",
        (unsigned long long)(w_rt / 60ull),
        (unsigned long long)(w_rtm / 60ull),
        (unsigned long long)(w_rhi_d / 60ull),
        (unsigned long long)(w_rhi_c / 60ull),
        (unsigned long long)(w_shreg / 60ull),
        (unsigned long long)(w_tsharp / 60ull),
        (unsigned long long)(w_ssharp / 60ull),
        (unsigned long long)(w_blend / 60ull),
        (unsigned long long)(w_gnm_d / 60ull));
    if (sn > 0) {
        if (lift_session_log_line) {
            lift_session_log_line(sline);
        }
        fprintf(stderr, "%s\n", sline);
    }

    uint64_t sbss = __atomic_exchange_n(&w_same_bss, 0ull, __ATOMIC_RELAXED);
    uint64_t hbss = __atomic_exchange_n(&w_hit_bss, 0ull, __ATOMIC_RELAXED);
    uint64_t sblend = __atomic_exchange_n(&w_same_blend, 0ull, __ATOMIC_RELAXED);
    uint64_t hblend = __atomic_exchange_n(&w_hit_blend, 0ull, __ATOMIC_RELAXED);
    uint64_t sgnm_d = __atomic_exchange_n(&w_same_gnm_d, 0ull, __ATOMIC_RELAXED);
    uint64_t hgnm_d = __atomic_exchange_n(&w_hit_gnm_d, 0ull, __ATOMIC_RELAXED);
    uint64_t stsharp = __atomic_exchange_n(&w_same_tsharp, 0ull, __ATOMIC_RELAXED);
    uint64_t htsharp = __atomic_exchange_n(&w_hit_tsharp, 0ull, __ATOMIC_RELAXED);
    uint64_t sssharp = __atomic_exchange_n(&w_same_ssharp, 0ull, __ATOMIC_RELAXED);
    uint64_t hssharp = __atomic_exchange_n(&w_hit_ssharp, 0ull, __ATOMIC_RELAXED);

    char rline[256];
    int rn = snprintf(rline, sizeof(rline),
        "[orbis-rhi-poc] reuse: bss(same=%llu%%,hit64=%llu%%) blend(same=%llu%%,hit64=%llu%%) "
        "gnm_d(same=%llu%%,hit64=%llu%%) tsharp(same=%llu%%,hit64=%llu%%) ssharp(same=%llu%%,hit64=%llu%%)",
        (unsigned long long)(w_bss ? (sbss * 100ull) / w_bss : 0ull),
        (unsigned long long)(w_bss ? (hbss * 100ull) / w_bss : 0ull),
        (unsigned long long)(w_blend ? (sblend * 100ull) / w_blend : 0ull),
        (unsigned long long)(w_blend ? (hblend * 100ull) / w_blend : 0ull),
        (unsigned long long)(w_gnm_d ? (sgnm_d * 100ull) / w_gnm_d : 0ull),
        (unsigned long long)(w_gnm_d ? (hgnm_d * 100ull) / w_gnm_d : 0ull),
        (unsigned long long)(w_tsharp ? (stsharp * 100ull) / w_tsharp : 0ull),
        (unsigned long long)(w_tsharp ? (htsharp * 100ull) / w_tsharp : 0ull),
        (unsigned long long)(w_ssharp ? (sssharp * 100ull) / w_ssharp : 0ull),
        (unsigned long long)(w_ssharp ? (hssharp * 100ull) / w_ssharp : 0ull));
    if (rn > 0) {
        if (lift_session_log_line) {
            lift_session_log_line(rline);
        }
        fprintf(stderr, "%s\n", rline);
    }
}
