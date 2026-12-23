/*
 * L1 UE3 Static BasePass shadow verifier pure-GPR producer
 * (ME1_UE3_BASEPASS_SHADOW, T5062 Paso 1A / T5064 Paso 1B).
 *
 * Compiled with -mgeneral-regs-only, -fno-builtin-memset, -fno-builtin-memcpy,
 * -fno-tree-loop-distribute-patterns:
 *   - 100% observer (0 draws suppressed).
 *   - Zero FP/NEON instructions, zero external calls.
 *   - Captures follower (ordinal > 0) geometry/IB, VBs 0..3, and VS/PS CBs 0..3
 *     into an immutable 2048-slot ring (FREE -> READY -> FREE) before
 *     __real__fn_0x13781b0 runs.
 *   - Injects a 20-byte PM4 Type3 IT_NOP ("UE3B") with slot index into the
 *     live DCB before each static draw inside _fn_0x11fa7c0.
 */
#include <stddef.h>
#include <stdint.h>

/* PM4 Type3 IT_NOP (opcode 0x10), count=3 (4 payload dwords, 20 bytes total). */
#define UE3_BP_PM4_NOP_HDR   0xC0031000u
#define UE3_BP_TOKEN_MAGIC   0x55453342u /* "UE3B" */

/* Guest address space bound (40-bit PS4 virtual address space). */
#define UE3_BP_GUEST_MIN     0x10000ULL
#define UE3_BP_GUEST_MAX     0x10000000000ULL

/* OrbisRHI live state offsets.
 * VBs (0x208a0) and DCB (0x209e8) live on ctx = *(tls_ptr - 8).
 * CB TArrays (0x20ba0 VS, 0x20bb0 PS) live on rhi_obj = *(membase + 0x2776db0) (GDynamicRHI).
 */
#define UE3_BP_GDYNAMICRHI_VA    0x2776db0ULL
#define UE3_BP_CTX_POLY_CTRL_OFF 0x2004cULL
#define UE3_BP_CTX_VB0_OFF       0x208a0ULL
#define UE3_BP_CTX_DCB_OFF       0x209e8ULL
#define UE3_BP_CTX_CB_VS_OFF     0x20ba0ULL
#define UE3_BP_CTX_CB_PS_OFF     0x20bb0ULL
#define UE3_BP_CTX_PS_SAMP_OFF   0x20200ULL
#define UE3_BP_CTX_PS_TEX_OFF    0x20580ULL
#define UE3_BP_GFX_CUE_OFF       0x1c8ULL
#define UE3_BP_CUE_PS_OFFS_OFF   0xa968ULL  /* 0xa960 + 1*8 (stage 1 = PS) */
#define UE3_BP_CUE_PS_TBL_OFF    0x1890ULL  /* 0x0090 + 1*0x1800 */
#define UE3_BP_INO_TEX_ARR_OFF   0x1eULL
#define UE3_BP_INO_SAMP_ARR_OFF  0x5eULL
#define UE3_BP_MAX_PS_TEX_SAMP   16u

/* Immutable ring constants (must match ue3_bp_shadow_state.h). */
#define UE3_BP_RING_SLOTS    4096u
#define UE3_BP_RING_MASK     (UE3_BP_RING_SLOTS - 1u)
#define UE3_BP_SLOT_NONE     0xFFFFFFFFu
#define UE3_BP_MAX_VBS       4u
#define UE3_BP_MAX_CBS       4u
#define UE3_BP_CB_MAX_BYTES  4096u
#define UE3_BP_CB_MAX_QWORDS (UE3_BP_CB_MAX_BYTES / 8u)
#define UE3_BP_CB_BLOB_BYTES (16u * 1024u * 1024u)
#define UE3_BP_CB_BLOB_MASK  (UE3_BP_CB_BLOB_BYTES - 1u)

#define UE3_BP_SLOT_FREE     0u
#define UE3_BP_SLOT_READY    1u

#define UE3_BP_ROLE_SHADOW          0u
#define UE3_BP_ROLE_LEADER          1u
#define UE3_BP_ROLE_LEADER_CACHED   2u
#define UE3_BP_ROLE_FOLLOWER_ACTIVE 3u
#define UE3_BP_ROLE_DYN_SHADOW      4u

#define UE3_BP_LIST_STACK_DEPTH     8u
#define UE3_BP_DYN_FIRST_LIST       5u
#define UE3_BP_DYN_NUM_LISTS        3u

struct Ue3BpShadowVb {
    uint64_t addr;
    uint32_t size;
    uint32_t stride;
};

struct Ue3BpShadowCb {
    uint64_t data_ptr;
    uint32_t dirty_bytes;
    uint32_t dirty;
    uint32_t blob_off;
    uint32_t copied_bytes;
    uint32_t valid;
    uint32_t _pad;
};

struct Ue3BpShadowSlot {
    uint32_t state;
    uint32_t pass_seq;
    uint32_t group_id;
    uint32_t ordinal;

    uint64_t ib_guest_addr;
    uint32_t ib_fmt;
    uint32_t first_index;
    uint32_t num_prims;
    uint32_t min_vtx;
    uint32_t max_vtx;
    uint32_t num_instances;
    uint32_t geom_valid;
    uint32_t vb_valid_mask;
    uint32_t cb_vs_arr_num;
    uint32_t cb_ps_arr_num;

    struct Ue3BpShadowVb vb[UE3_BP_MAX_VBS];
    struct Ue3BpShadowCb cb_vs[UE3_BP_MAX_CBS];
    struct Ue3BpShadowCb cb_ps[UE3_BP_MAX_CBS];

    uint32_t poly_ctrl_raw;
    uint32_t poly_ctrl_valid;

    uint64_t policy_ptr;
    uint64_t bss_ptr;
    uint32_t list_id;
    uint32_t _pad_key;
    uint64_t blob_end;
};

_Static_assert(sizeof(struct Ue3BpShadowVb) == 16u, "Ue3BpShadowVb size");
_Static_assert(sizeof(struct Ue3BpShadowCb) == 32u, "Ue3BpShadowCb size");
_Static_assert(offsetof(struct Ue3BpShadowSlot, ib_guest_addr) == 0x10u, "ib_guest_addr off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, cb_vs_arr_num) == 0x38u, "cb_vs_arr_num off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, cb_ps_arr_num) == 0x3cu, "cb_ps_arr_num off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, vb) == 0x40u, "vb off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, cb_vs) == 0x80u, "cb_vs off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, cb_ps) == 0x100u, "cb_ps off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, poly_ctrl_raw) == 0x180u, "poly_ctrl_raw off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, poly_ctrl_valid) == 0x184u, "poly_ctrl_valid off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, policy_ptr) == 0x188u, "policy_ptr off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, bss_ptr) == 0x190u, "bss_ptr off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, list_id) == 0x198u, "list_id off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, _pad_key) == 0x19cu, "_pad_key off");
_Static_assert(offsetof(struct Ue3BpShadowSlot, blob_end) == 0x1a0u, "blob_end off");
_Static_assert(sizeof(struct Ue3BpShadowSlot) == 0x1a8u, "Ue3BpShadowSlot size");

static uint32_t g_in_bp_depth = 0u;
static uint32_t g_pass_seq = 0u;
static uint32_t g_group_id = 0u;
static uint32_t g_ordinal = 0u;
static uint32_t g_cur_list_id = 0u;
static uint64_t g_cur_light_key = 0ULL;
static uint32_t g_list_stack[UE3_BP_LIST_STACK_DEPTH];
static uint64_t g_light_key_stack[UE3_BP_LIST_STACK_DEPTH];
static uint64_t g_cur_bss_ptr = 0ULL;
static uint32_t g_ring_cursor = 0u;
static uint64_t g_skip_dcb = 0ULL;
static uint64_t g_ring_full = 0ULL;
static uint64_t g_fallback_draws = 0ULL;
static _Atomic uint64_t g_prod_suppressed = 0ULL;
static _Atomic uint64_t g_prod_ldr_suppressed = 0ULL;
static _Atomic uint64_t g_prod_dyn_bad_ptr = 0ULL;
static _Atomic uint64_t g_prod_dyn_nested = 0ULL;
static _Atomic uint64_t g_prod_dyn_seen[UE3_BP_DYN_NUM_LISTS];
static _Atomic uint64_t g_prod_dyn_suppressed[UE3_BP_DYN_NUM_LISTS];
static _Atomic uint64_t g_prod_dyn_rej_geom[UE3_BP_DYN_NUM_LISTS];
static _Atomic uint64_t g_prod_dyn_rej_cb_sz[UE3_BP_DYN_NUM_LISTS];
static _Atomic uint64_t g_prod_dyn_rej_cb_val[UE3_BP_DYN_NUM_LISTS];
static _Atomic uint64_t g_prod_dyn_rej_unlearned[UE3_BP_DYN_NUM_LISTS];
static _Atomic uint32_t g_dyn_max_cb_bytes[UE3_BP_DYN_NUM_LISTS];
/* Per-list dynamic active bitmask: bit0=L5 (#3 Dyn BP), bit1=L6 (#4 Dyn Depth), bit2=L7 (#1 Lights) */
static _Atomic uint32_t g_dyn_active_mask = 0x7u;

static inline void record_dyn_max_cb_bytes(uint32_t dyn_idx, uint32_t bytes)
{
    if (dyn_idx >= UE3_BP_DYN_NUM_LISTS) {
        return;
    }
    uint32_t cur = __atomic_load_n(&g_dyn_max_cb_bytes[dyn_idx], __ATOMIC_RELAXED);
    while (bytes > cur) {
        if (__atomic_compare_exchange_n(&g_dyn_max_cb_bytes[dyn_idx], &cur, bytes, 1,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            break;
        }
    }
}

static inline int is_guest_ptr(uint64_t p)
{
    return p > UE3_BP_GUEST_MIN && p < UE3_BP_GUEST_MAX;
}

static inline int is_guest_ptr4(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 3ULL) == 0ULL);
}

static inline int is_guest_ptr8(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 7ULL) == 0ULL);
}

#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
/* Carbon Fase B2 lock-free learned leader tag table (zero mutexes, pure-GPR). */
#define UE3_BP_LEARNED_SLOTS     1024u
#define UE3_BP_LEARNED_MASK      (UE3_BP_LEARNED_SLOTS - 1u)
#define UE3_BP_DYN_LEARNED_SLOTS 32768u
#define UE3_BP_DYN_LEARNED_MASK  (UE3_BP_DYN_LEARNED_SLOTS - 1u)

struct Ue3BpLearnedEntry {
    _Atomic uint64_t policy_ptr;
    _Atomic uint64_t bss_ptr;
    _Atomic uint64_t cb_vs_min_sz; /* 4 x uint16_t required copied_bytes per VS CB slot */
    _Atomic uint64_t cb_ps_min_sz; /* 4 x uint16_t required copied_bytes per PS CB slot */
    _Atomic uint32_t list_id;
    _Atomic uint32_t gen;
    _Atomic uint32_t vb_mask;
    _Atomic uint32_t cb_vs_mask;
    _Atomic uint32_t cb_ps_mask;
    _Atomic uint32_t pub_seq;
};

static struct Ue3BpLearnedEntry g_learned[UE3_BP_LEARNED_SLOTS];
static _Atomic uint32_t g_learned_gen = 1u;
static _Atomic uint32_t g_learned_pub_seq = 0u;

/* Isolated dynamic learned table for L5/L6/L7 (zero eviction of static 0..4). */
static struct Ue3BpLearnedEntry g_dyn_learned[UE3_BP_DYN_LEARNED_SLOTS];
static _Atomic uint32_t g_dyn_learned_gen = 1u;
static _Atomic uint32_t g_dyn_learned_pub_seq = 0u;

static inline uint32_t ue3_bp_learned_hash_raw(uint32_t list_id, uint64_t policy_ptr,
                                               uint64_t bss_ptr)
{
    uint64_t h = 14695981039346656037ULL;
    h ^= policy_ptr;
    h *= 1099511628211ULL;
    h ^= bss_ptr;
    h *= 1099511628211ULL;
    h ^= (uint64_t)list_id;
    h *= 1099511628211ULL;
    h ^= h >> 33;
    return (uint32_t)h;
}

static inline uint32_t ue3_bp_learned_hash(uint32_t list_id, uint64_t policy_ptr,
                                           uint64_t bss_ptr)
{
    return ue3_bp_learned_hash_raw(list_id, policy_ptr, bss_ptr) & UE3_BP_LEARNED_MASK;
}

static inline uint32_t ue3_bp_dyn_learned_hash(uint32_t list_id, uint64_t policy_ptr,
                                               uint64_t bss_ptr)
{
    return ue3_bp_learned_hash_raw(list_id, policy_ptr, bss_ptr) & UE3_BP_DYN_LEARNED_MASK;
}

static inline uint64_t ue3_bp_pack_cb_sizes(const struct Ue3BpShadowCb cbs[UE3_BP_MAX_CBS])
{
    uint64_t p = 0ULL;
    for (uint32_t i = 0u; i < UE3_BP_MAX_CBS; ++i) {
        uint64_t sz = (cbs[i].valid != 0u) ? (uint64_t)cbs[i].copied_bytes : 0ULL;
        if (sz > 0xffffULL) {
            sz = 0xffffULL;
        }
        p |= (sz << (i * 16u));
    }
    return p;
}

static inline int ue3_bp_cb_sizes_cover(uint64_t have_packed, uint32_t req_mask,
                                        uint64_t req_min_packed)
{
    for (uint32_t i = 0u; i < UE3_BP_MAX_CBS; ++i) {
        if (((req_mask >> i) & 1u) != 0u) {
            uint32_t req = (uint32_t)((req_min_packed >> (i * 16u)) & 0xffffULL);
            uint32_t have = (uint32_t)((have_packed >> (i * 16u)) & 0xffffULL);
            if (have < req) {
                return 0;
            }
        }
    }
    return 1;
}

static inline int ue3_bp_learned_lookup_impl(const struct Ue3BpLearnedEntry *tbl,
                                             _Atomic uint32_t *gen_ptr, uint32_t idx,
                                             uint32_t list_id, uint64_t policy_ptr,
                                             uint64_t bss_ptr, uint32_t vb_mask,
                                             uint32_t cb_vs_mask, uint32_t cb_ps_mask,
                                             uint64_t cb_vs_sz_packed,
                                             uint64_t cb_ps_sz_packed)
{
    uint32_t g1 = __atomic_load_n(gen_ptr, __ATOMIC_ACQUIRE);
    if (g1 == 0u) {
        return 0;
    }
    const struct Ue3BpLearnedEntry *e = &tbl[idx];
    uint32_t s1 = __atomic_load_n(&e->pub_seq, __ATOMIC_ACQUIRE);
    if (s1 == 0u || s1 == 0xFFFFFFFFu) {
        return 0;
    }
    uint64_t pp = __atomic_load_n(&e->policy_ptr, __ATOMIC_RELAXED);
    uint64_t bp = __atomic_load_n(&e->bss_ptr, __ATOMIC_RELAXED);
    uint64_t evsz = __atomic_load_n(&e->cb_vs_min_sz, __ATOMIC_RELAXED);
    uint64_t epsz = __atomic_load_n(&e->cb_ps_min_sz, __ATOMIC_RELAXED);
    uint32_t lid = __atomic_load_n(&e->list_id, __ATOMIC_RELAXED);
    uint32_t eg = __atomic_load_n(&e->gen, __ATOMIC_RELAXED);
    uint32_t evb = __atomic_load_n(&e->vb_mask, __ATOMIC_RELAXED);
    uint32_t ecvs = __atomic_load_n(&e->cb_vs_mask, __ATOMIC_RELAXED);
    uint32_t ecps = __atomic_load_n(&e->cb_ps_mask, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uint32_t s2 = __atomic_load_n(&e->pub_seq, __ATOMIC_ACQUIRE);
    uint32_t g2 = __atomic_load_n(gen_ptr, __ATOMIC_ACQUIRE);
    return (s1 == s2 && g1 == g2 && eg == g1 && pp == policy_ptr && bp == bss_ptr &&
            lid == list_id && (vb_mask & evb) == evb && (cb_vs_mask & ecvs) == ecvs &&
            (cb_ps_mask & ecps) == ecps &&
            ue3_bp_cb_sizes_cover(cb_vs_sz_packed, ecvs, evsz) &&
            ue3_bp_cb_sizes_cover(cb_ps_sz_packed, ecps, epsz))
               ? 1
               : 0;
}

static inline int ue3_bp_learned_lookup(uint32_t list_id, uint64_t policy_ptr,
                                        uint64_t bss_ptr, uint32_t vb_mask,
                                        uint32_t cb_vs_mask, uint32_t cb_ps_mask,
                                        uint64_t cb_vs_sz_packed, uint64_t cb_ps_sz_packed)
{
    return ue3_bp_learned_lookup_impl(
        g_learned, &g_learned_gen, ue3_bp_learned_hash(list_id, policy_ptr, bss_ptr), list_id,
        policy_ptr, bss_ptr, vb_mask, cb_vs_mask, cb_ps_mask, cb_vs_sz_packed, cb_ps_sz_packed);
}

static inline int ue3_bp_dyn_learned_lookup(uint32_t list_id, uint64_t policy_ptr,
                                            uint64_t bss_ptr, uint32_t vb_mask,
                                            uint32_t cb_vs_mask, uint32_t cb_ps_mask,
                                            uint64_t cb_vs_sz_packed, uint64_t cb_ps_sz_packed)
{
    return ue3_bp_learned_lookup_impl(
        g_dyn_learned, &g_dyn_learned_gen,
        ue3_bp_dyn_learned_hash(list_id, policy_ptr, bss_ptr), list_id, policy_ptr, bss_ptr,
        vb_mask, cb_vs_mask, cb_ps_mask, cb_vs_sz_packed, cb_ps_sz_packed);
}

static uint32_t g_leader_ok = 0u;
static uint32_t g_leader_vb_mask = 0u;
static uint32_t g_leader_cb_vs_mask = 0u;
static uint32_t g_leader_cb_ps_mask = 0u;
static uint64_t g_prod_rej_guard = 0ULL;

static inline int slot_geom_ib_valid_for_active(const struct Ue3BpShadowSlot *s)
{
    if (s->geom_valid == 0u || s->num_prims == 0u || s->ib_guest_addr == 0ULL ||
        s->vb_valid_mask == 0u) {
        return 0;
    }
    if (s->ib_fmt != 0u && s->ib_fmt != 1u && s->ib_fmt != 2u && s->ib_fmt != 4u) {
        return 0;
    }
    return 1;
}

/* Replicate deterministic CP Ue3BpActiveOnLeaderDraw / ValidateFollower CB guards:
 * only reject actively dirty CBs exceeding 512 B (ldr_rej_sz) or uncopied dirty CBs.
 * Do not reject cb_*_arr_num > 4 (normal OrbisRHI TArray size) or clean/unused slots. */
static inline int slot_cbs_valid_for_active(const struct Ue3BpShadowSlot *s,
                                            uint32_t *out_vs_mask,
                                            uint32_t *out_ps_mask)
{
    *out_vs_mask = 0u;
    *out_ps_mask = 0u;
    uint32_t vs_mask = 0u;
    uint32_t ps_mask = 0u;
    for (uint32_t i = 0u; i < UE3_BP_MAX_CBS; ++i) {
        const struct Ue3BpShadowCb *cv = &s->cb_vs[i];
        if (cv->dirty != 0u &&
            (cv->dirty_bytes > UE3_BP_CB_MAX_BYTES || (cv->data_ptr != 0ULL && cv->valid == 0u))) {
            return 0;
        }
        if (cv->valid != 0u) {
            vs_mask |= (1u << i);
        }

        const struct Ue3BpShadowCb *cp = &s->cb_ps[i];
        if (cp->dirty != 0u &&
            (cp->dirty_bytes > UE3_BP_CB_MAX_BYTES || (cp->data_ptr != 0ULL && cp->valid == 0u))) {
            return 0;
        }
        if (cp->valid != 0u) {
            ps_mask |= (1u << i);
        }
    }
    *out_vs_mask = vs_mask;
    *out_ps_mask = ps_mask;
    return 1;
}

/* Pure-GPR fast pre-check for dynamic lists BEFORE ring allocation or CB memcpy.
 * Returns 0 = OK, 1 = rej_geom, 2 = rej_cb_sz, 3 = rej_cb_val. */
static inline uint32_t check_cb_tarray_fast(uint64_t membase, uint64_t rhi_obj, uint64_t tarray_off,
                                            uint32_t dyn_idx)
{
    if (!is_guest_ptr8(rhi_obj) || !is_guest_ptr8(rhi_obj + tarray_off) ||
        !is_guest_ptr8(rhi_obj + tarray_off + 0x10ULL)) {
        return 0u;
    }
    uint64_t arr_data = *(const volatile uint64_t *)(uintptr_t)(membase + rhi_obj + tarray_off);
    uint32_t arr_num  = *(const volatile uint32_t *)(uintptr_t)(membase + rhi_obj + tarray_off + 8ULL);
    if (!is_guest_ptr8(arr_data)) {
        return 0u;
    }
    uint32_t n = (arr_num > UE3_BP_MAX_CBS) ? UE3_BP_MAX_CBS : arr_num;
    for (uint32_t i = 0u; i < n; ++i) {
        uint64_t elem_off = arr_data + (uint64_t)i * 8ULL;
        if (!is_guest_ptr8(elem_off)) {
            continue;
        }
        uint64_t cb = *(const volatile uint64_t *)(uintptr_t)(membase + elem_off);
        if (!is_guest_ptr8(cb) || !is_guest_ptr8(cb + 0x58ULL)) {
            continue;
        }
        uint32_t dirty = *(const volatile uint32_t *)(uintptr_t)(membase + cb + 0x38ULL);
        if (dirty == 0u) {
            continue;
        }
        uint64_t data_ptr    = *(const volatile uint64_t *)(uintptr_t)(membase + cb + 0x40ULL);
        uint32_t dirty_bytes = *(const volatile uint32_t *)(uintptr_t)(membase + cb + 0x48ULL);
        uint32_t max_bytes   = *(const volatile uint32_t *)(uintptr_t)(membase + cb + 0x50ULL);
        uint32_t flush_bytes = (dirty_bytes > max_bytes) ? dirty_bytes : max_bytes;
        if (flush_bytes == 0u) {
            flush_bytes = 4u;
        }
        record_dyn_max_cb_bytes(dyn_idx, flush_bytes);
        if (flush_bytes > UE3_BP_CB_MAX_BYTES) {
            return 2u;
        }
        uint32_t need_bytes = (flush_bytes + 7u) & ~7u;
        if (data_ptr != 0ULL &&
            !(is_guest_ptr8(data_ptr) && is_guest_ptr8(data_ptr + (uint64_t)need_bytes))) {
            return 3u;
        }
    }
    return 0u;
}

static inline uint32_t check_dyn_geom_and_cbs_fast(uint64_t membase, uint64_t ctx,
                                                   uint64_t guest_rsi, uint32_t dyn_idx)
{
    uint32_t geom_ok = 0u;
    if (is_guest_ptr8(guest_rsi) && is_guest_ptr8(guest_rsi + 0xe0ULL)) {
        uint32_t num_prims = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd4ULL);
        if (num_prims != 0u) {
            uint64_t p00 = *(const volatile uint64_t *)(uintptr_t)(membase + guest_rsi);
            if (is_guest_ptr8(p00) && is_guest_ptr8(p00 + 0x28ULL)) {
                uint64_t ib_rhi = *(const volatile uint64_t *)(uintptr_t)(membase + p00 + 0x28ULL);
                if (is_guest_ptr8(ib_rhi) && is_guest_ptr8(ib_rhi + 0x180ULL)) {
                    uint32_t ib_fmt = *(const volatile uint32_t *)(uintptr_t)(membase + ib_rhi + 0x7cULL);
                    int32_t ring_idx =
                        *(const volatile int32_t *)(uintptr_t)(membase + ib_rhi + 0x5cULL);
                    if ((ib_fmt == 0u || ib_fmt == 1u || ib_fmt == 2u || ib_fmt == 4u) &&
                        ring_idx >= 0 && ring_idx < 8) {
                        uint64_t slot_off = ib_rhi + 8ULL + (uint64_t)(uint32_t)ring_idx * 40ULL;
                        if (is_guest_ptr8(slot_off)) {
                            uint64_t ib_addr =
                                *(const volatile uint64_t *)(uintptr_t)(membase + slot_off);
                            if (is_guest_ptr(ib_addr)) {
                                geom_ok = 1u;
                            }
                        }
                    }
                }
            }
        }
    }
    if (geom_ok == 0u) {
        return 1u;
    }
    uint32_t vb_valid_mask = 0u;
    if (is_guest_ptr8(ctx + UE3_BP_CTX_VB0_OFF) &&
        is_guest_ptr8(ctx + UE3_BP_CTX_VB0_OFF + 64ULL)) {
        for (uint32_t i = 0u; i < UE3_BP_MAX_VBS; ++i) {
            uint64_t voff = ctx + UE3_BP_CTX_VB0_OFF + (uint64_t)i * 16ULL;
            uint64_t addr = *(const volatile uint64_t *)(uintptr_t)(membase + voff);
            if (is_guest_ptr(addr)) {
                vb_valid_mask |= (1u << i);
            }
        }
    }
    if (vb_valid_mask == 0u) {
        return 1u;
    }
    uint64_t rhi_obj = *(const volatile uint64_t *)(uintptr_t)(membase + UE3_BP_GDYNAMICRHI_VA);
    uint32_t r = check_cb_tarray_fast(membase, rhi_obj, UE3_BP_CTX_CB_VS_OFF, dyn_idx);
    if (r != 0u) {
        return r;
    }
    return check_cb_tarray_fast(membase, rhi_obj, UE3_BP_CTX_CB_PS_OFF, dyn_idx);
}
#endif

static struct Ue3BpShadowSlot g_ring[UE3_BP_RING_SLOTS];
static uint8_t g_cb_blob[UE3_BP_CB_BLOB_BYTES] __attribute__((aligned(8)));
static _Atomic uint32_t g_cb_blob_bytes_cfg = UE3_BP_CB_BLOB_BYTES;
static _Atomic uint32_t g_cb_blob_mask_cfg = UE3_BP_CB_BLOB_MASK;
static uint64_t g_cb_blob_head = 0ULL;          /* producer-private (t21) */
static uint64_t g_cb_blob_tail_cached = 0ULL;   /* producer-private cached tail */
static _Atomic uint64_t g_cb_blob_tail = 0ULL;  /* written by consumer (t22) on release_slot */
static uint64_t g_cb_blob_wraps = 0ULL;
static uint64_t g_cb_blob_full = 0ULL;
static uint64_t g_cb_blob_bytes_total = 0ULL;
/* Consumer-private FIFO retire tracking so g_cb_blob_tail never advances past any held slot. */
static uint32_t g_ring_retire_cursor = 0u;
static uint8_t g_slot_done[UE3_BP_RING_SLOTS];
static uint64_t g_slot_done_be[UE3_BP_RING_SLOTS];

static inline int read_ctx_ptr(uint64_t membase, uint64_t tls_off, uint64_t *out_ctx)
{
    *out_ctx = 0ULL;
    if (membase == 0ULL || !is_guest_ptr8(tls_off)) {
        return 0;
    }
    uint64_t tls_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + tls_off);
    if (!is_guest_ptr8(tls_ptr) || tls_ptr < 8ULL) {
        return 0;
    }
    uint64_t ctx = *(const volatile uint64_t *)(uintptr_t)(membase + (tls_ptr - 8ULL));
    if (!is_guest_ptr8(ctx)) {
        return 0;
    }
    *out_ctx = ctx;
    return 1;
}

static inline int read_dcb_for_20b(uint64_t membase, uint64_t dcb, uint64_t *out_cmd_ptr)
{
    if (!is_guest_ptr8(dcb) || !is_guest_ptr8(dcb + 0x10ULL)) {
        return 0;
    }
    uint64_t begin_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ULL);
    uint64_t end_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x08ULL);
    uint64_t cmd_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL);
    if (!is_guest_ptr(begin_ptr) || !is_guest_ptr(end_ptr) || !is_guest_ptr4(cmd_ptr) ||
        cmd_ptr < begin_ptr || cmd_ptr > end_ptr || (end_ptr - cmd_ptr) < 20ULL) {
        return 0;
    }
    *out_cmd_ptr = cmd_ptr;
    return 1;
}

static inline void copy_qwords_gpr(uint8_t *dst_bytes, uint64_t membase,
                                   uint64_t src_guest, uint32_t qword_count)
{
    uint64_t *dst = (uint64_t *)(void *)dst_bytes;
    const uint64_t *src = (const uint64_t *)(uintptr_t)(membase + src_guest);
    for (uint32_t i = 0u; i < qword_count; ++i) {
        dst[i] = src[i];
    }
}

static inline void capture_cb_tarray(uint64_t membase, uint64_t rhi_obj, uint64_t tarray_off,
                                     struct Ue3BpShadowCb out[UE3_BP_MAX_CBS],
                                     uint32_t *out_arr_num, uint32_t dyn_idx,
                                     int *out_blob_full)
{
    *out_arr_num = 0u;
    for (uint32_t i = 0u; i < UE3_BP_MAX_CBS; ++i) {
        out[i].data_ptr = 0ULL;
        out[i].dirty_bytes = 0u;
        out[i].dirty = 0u;
        out[i].blob_off = 0u;
        out[i].copied_bytes = 0u;
        out[i].valid = 0u;
        out[i]._pad = 0u;
    }
    if (!is_guest_ptr8(rhi_obj) || !is_guest_ptr8(rhi_obj + tarray_off) ||
        !is_guest_ptr8(rhi_obj + tarray_off + 0x10ULL)) {
        return;
    }
    uint64_t arr_data = *(const volatile uint64_t *)(uintptr_t)(membase + rhi_obj + tarray_off);
    uint32_t arr_num  = *(const volatile uint32_t *)(uintptr_t)(membase + rhi_obj + tarray_off + 8ULL);
    *out_arr_num = arr_num;
    if (!is_guest_ptr8(arr_data)) {
        return;
    }
    uint32_t n = (arr_num > UE3_BP_MAX_CBS) ? UE3_BP_MAX_CBS : arr_num;
    for (uint32_t i = 0u; i < n; ++i) {
        uint64_t elem_off = arr_data + (uint64_t)i * 8ULL;
        if (!is_guest_ptr8(elem_off)) {
            continue;
        }
        uint64_t cb = *(const volatile uint64_t *)(uintptr_t)(membase + elem_off);
        if (!is_guest_ptr8(cb) || !is_guest_ptr8(cb + 0x58ULL)) {
            continue;
        }
        uint32_t dirty       = *(const volatile uint32_t *)(uintptr_t)(membase + cb + 0x38ULL);
        uint64_t data_ptr    = *(const volatile uint64_t *)(uintptr_t)(membase + cb + 0x40ULL);
        uint32_t dirty_bytes = *(const volatile uint32_t *)(uintptr_t)(membase + cb + 0x48ULL);
        uint32_t max_bytes   = *(const volatile uint32_t *)(uintptr_t)(membase + cb + 0x50ULL);
        uint32_t flush_bytes = (dirty_bytes > max_bytes) ? dirty_bytes : max_bytes;
        if (flush_bytes == 0u) {
            flush_bytes = 4u;
        }
        out[i].data_ptr = data_ptr;
        out[i].dirty_bytes = flush_bytes;
        out[i].dirty = dirty;
        if (dirty != 0u) {
            record_dyn_max_cb_bytes(dyn_idx, flush_bytes);
        }
        if (flush_bytes <= UE3_BP_CB_MAX_BYTES) {
            /* Match legacy 512 B minimum copy so cb.copied_bytes >= eldr.cbs[i].size (GPU V# size). */
            uint32_t copy_bytes = (flush_bytes < 512u) ? 512u : flush_bytes;
            uint32_t need_bytes = (copy_bytes + 7u) & ~7u;
            if (need_bytes > UE3_BP_CB_MAX_BYTES) {
                need_bytes = UE3_BP_CB_MAX_BYTES;
            }
            if (is_guest_ptr8(data_ptr) &&
                is_guest_ptr8(data_ptr + (uint64_t)need_bytes)) {
                const uint32_t blob_bytes = __atomic_load_n(&g_cb_blob_bytes_cfg, __ATOMIC_RELAXED);
                const uint32_t blob_mask = __atomic_load_n(&g_cb_blob_mask_cfg, __ATOMIC_RELAXED);
                uint32_t off = (uint32_t)(g_cb_blob_head & blob_mask);
                uint32_t pad = ((blob_bytes - off) < need_bytes) ? (blob_bytes - off) : 0u;
                uint64_t used = g_cb_blob_head - g_cb_blob_tail_cached;
                if (used + (uint64_t)pad + (uint64_t)need_bytes > (uint64_t)blob_bytes) {
                    g_cb_blob_tail_cached = __atomic_load_n(&g_cb_blob_tail, __ATOMIC_ACQUIRE);
                    used = g_cb_blob_head - g_cb_blob_tail_cached;
                    if (used + (uint64_t)pad + (uint64_t)need_bytes > (uint64_t)blob_bytes) {
                        __atomic_fetch_add(&g_cb_blob_full, 1ULL, __ATOMIC_RELAXED);
                        *out_blob_full = 1;
                        continue;
                    }
                }
                if (pad != 0u) {
                    g_cb_blob_head += (uint64_t)pad;
                    off = 0u;
                    g_cb_blob_wraps += 1ULL;
                }
                g_cb_blob_head += (uint64_t)need_bytes;
                g_cb_blob_bytes_total += (uint64_t)need_bytes;
                copy_qwords_gpr(g_cb_blob + off, membase, data_ptr, need_bytes / 8u);
                out[i].blob_off = off;
                out[i].copied_bytes = need_bytes;
                out[i].valid = 1u;
            }
        }
    }
}

static inline int capture_follower_slot(struct Ue3BpShadowSlot *s, uint64_t membase,
                                        uint64_t ctx, uint64_t guest_rsi)
{
    uint64_t head_save = g_cb_blob_head;
    s->pass_seq = g_pass_seq;
    s->group_id = g_group_id;
    s->ordinal  = g_ordinal;
    s->blob_end = 0ULL;

    /* 1) Geometry & IB from guest_rsi (FMeshElement*). */
    s->ib_guest_addr = 0ULL;
    s->ib_fmt = 0u;
    s->first_index = 0u;
    s->num_prims = 0u;
    s->min_vtx = 0u;
    s->max_vtx = 0u;
    s->num_instances = 1u;
    s->geom_valid = 0u;

    if (is_guest_ptr8(guest_rsi) && is_guest_ptr8(guest_rsi + 0xe0ULL)) {
        s->first_index = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd0ULL);
        s->num_prims   = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd4ULL);
        s->min_vtx     = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd8ULL);
        s->max_vtx     = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xdcULL);

        uint64_t p00 = *(const volatile uint64_t *)(uintptr_t)(membase + guest_rsi);
        if (is_guest_ptr8(p00) && is_guest_ptr8(p00 + 0x28ULL)) {
            uint64_t ib_rhi = *(const volatile uint64_t *)(uintptr_t)(membase + p00 + 0x28ULL);
            if (is_guest_ptr8(ib_rhi) && is_guest_ptr8(ib_rhi + 0x180ULL)) {
                s->ib_fmt = *(const volatile uint32_t *)(uintptr_t)(membase + ib_rhi + 0x7cULL);
                int32_t ring_idx =
                    *(const volatile int32_t *)(uintptr_t)(membase + ib_rhi + 0x5cULL);
                if (ring_idx >= 0 && ring_idx < 8) {
                    uint64_t slot_off = ib_rhi + 8ULL + (uint64_t)(uint32_t)ring_idx * 40ULL;
                    if (is_guest_ptr8(slot_off)) {
                        uint64_t ib_addr = *(const volatile uint64_t *)(uintptr_t)(membase + slot_off);
                        if (is_guest_ptr(ib_addr)) {
                            s->ib_guest_addr = ib_addr;
                            s->geom_valid = 1u;
                        }
                    }
                }
            }
        }
    }

    /* 2) VBs (streams 0..3) from ctx + 0x208a0 (16 B per FOrbisVertexStream). */
    s->vb_valid_mask = 0u;
    if (is_guest_ptr8(ctx + UE3_BP_CTX_VB0_OFF) &&
        is_guest_ptr8(ctx + UE3_BP_CTX_VB0_OFF + 64ULL)) {
        for (uint32_t i = 0u; i < UE3_BP_MAX_VBS; ++i) {
            uint64_t voff = ctx + UE3_BP_CTX_VB0_OFF + (uint64_t)i * 16ULL;
            uint64_t addr   = *(const volatile uint64_t *)(uintptr_t)(membase + voff);
            uint32_t size   = *(const volatile uint32_t *)(uintptr_t)(membase + voff + 8ULL);
            uint32_t stride = *(const volatile uint32_t *)(uintptr_t)(membase + voff + 12ULL);
            s->vb[i].addr = addr;
            s->vb[i].size = size;
            s->vb[i].stride = stride;
            if (is_guest_ptr(addr)) {
                s->vb_valid_mask |= (1u << i);
            }
        }
    } else {
        for (uint32_t i = 0u; i < UE3_BP_MAX_VBS; ++i) {
            s->vb[i].addr = 0ULL;
            s->vb[i].size = 0u;
            s->vb[i].stride = 0u;
        }
    }

    /* 3) CBs VS (rhi_obj + 0x20ba0) and PS (rhi_obj + 0x20bb0), slots 0..3. */
    uint32_t dyn_idx = (g_cur_list_id >= UE3_BP_DYN_FIRST_LIST &&
                        g_cur_list_id < (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS))
                           ? (g_cur_list_id - UE3_BP_DYN_FIRST_LIST)
                           : UE3_BP_DYN_NUM_LISTS;
    uint64_t rhi_obj = *(const volatile uint64_t *)(uintptr_t)(membase + UE3_BP_GDYNAMICRHI_VA);
    int blob_full = 0;
    capture_cb_tarray(membase, rhi_obj, UE3_BP_CTX_CB_VS_OFF, s->cb_vs, &s->cb_vs_arr_num,
                      dyn_idx, &blob_full);
    capture_cb_tarray(membase, rhi_obj, UE3_BP_CTX_CB_PS_OFF, s->cb_ps, &s->cb_ps_arr_num,
                      dyn_idx, &blob_full);
    if (blob_full != 0) {
        g_cb_blob_head = head_save;
        s->blob_end = 0ULL;
        return 0;
    }
    s->blob_end = (g_cb_blob_head > head_save) ? g_cb_blob_head : 0ULL;

    /* 4) Pending PA_SU_SC_MODE_CNTL (reg 0x205, AmdGpu::PolygonControl::raw) at ctx + 0x2004c,
     *    masked with 0x393fffu matching _fn_0x13c900. */
    s->poly_ctrl_raw = 0u;
    s->poly_ctrl_valid = 0u;
    if (is_guest_ptr4(ctx + UE3_BP_CTX_POLY_CTRL_OFF) &&
        is_guest_ptr4(ctx + UE3_BP_CTX_POLY_CTRL_OFF + 4ULL)) {
        s->poly_ctrl_raw =
            *(const volatile uint32_t *)(uintptr_t)(membase + ctx + UE3_BP_CTX_POLY_CTRL_OFF) &
            0x393fffu;
        s->poly_ctrl_valid = 1u;
    }
    return 1;
}

static inline void ue3_bp_push_list(uint32_t list_id, uint64_t light_key)
{
    ++g_pass_seq;
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    g_pass_seq &= 0x0FFFFFFFu;
#endif
    if (g_pass_seq == 0u) {
        ++g_pass_seq;
    }
    if (g_in_bp_depth > 0u) {
        __atomic_fetch_add(&g_prod_dyn_nested, 1ULL, __ATOMIC_RELAXED);
    }
    if (g_in_bp_depth < UE3_BP_LIST_STACK_DEPTH) {
        g_list_stack[g_in_bp_depth] = list_id;
        g_light_key_stack[g_in_bp_depth] = light_key;
    }
    ++g_in_bp_depth;
    g_group_id = 0u;
    g_ordinal = 0u;
    g_cur_list_id = list_id;
    g_cur_light_key = light_key;
    g_cur_bss_ptr = 0ULL;
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    g_leader_ok = 0u;
    g_leader_vb_mask = 0u;
    g_leader_cb_vs_mask = 0u;
    g_leader_cb_ps_mask = 0u;
#endif
}

void ue3_bp_shadow_on_11fa7c0_enter(uint32_t list_id)
{
    ue3_bp_push_list(list_id, 0ULL);
}

void ue3_bp_shadow_on_light_enter(uint64_t membase, uint64_t light_ptr)
{
    uint64_t lkey = 0ULL;
    if (membase != 0ULL && is_guest_ptr8(light_ptr) && is_guest_ptr8(light_ptr + 0x28ULL)) {
        uint64_t f00 = *(const volatile uint64_t *)(uintptr_t)(membase + light_ptr + 0x00ULL);
        uint32_t f1c = *(const volatile uint32_t *)(uintptr_t)(membase + light_ptr + 0x1cULL);
        uint32_t f20 = *(const volatile uint32_t *)(uintptr_t)(membase + light_ptr + 0x20ULL);
        uint32_t f24 = *(const volatile uint32_t *)(uintptr_t)(membase + light_ptr + 0x24ULL);
        lkey = 14695981039346656037ULL;
        lkey ^= light_ptr;
        lkey *= 1099511628211ULL;
        lkey ^= f00;
        lkey *= 1099511628211ULL;
        lkey ^= (uint64_t)f1c;
        lkey *= 1099511628211ULL;
        lkey ^= (uint64_t)f20;
        lkey *= 1099511628211ULL;
        lkey ^= (uint64_t)f24;
        lkey *= 1099511628211ULL;
    } else {
        __atomic_fetch_add(&g_prod_dyn_bad_ptr, 1ULL, __ATOMIC_RELAXED);
    }
    ue3_bp_push_list(7u, lkey);
}

void ue3_bp_shadow_on_11fa7c0_exit(void)
{
    if (g_in_bp_depth > 0u) {
        --g_in_bp_depth;
    }
    if (g_in_bp_depth > 0u && g_in_bp_depth <= UE3_BP_LIST_STACK_DEPTH) {
        g_cur_list_id = g_list_stack[g_in_bp_depth - 1u];
        g_cur_light_key = g_light_key_stack[g_in_bp_depth - 1u];
    } else {
        g_cur_list_id = 0u;
        g_cur_light_key = 0ULL;
    }
    g_cur_bss_ptr = 0ULL;
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    g_leader_ok = 0u;
    g_leader_vb_mask = 0u;
    g_leader_cb_vs_mask = 0u;
    g_leader_cb_ps_mask = 0u;
#endif
}

void ue3_bp_shadow_on_11fdd30(uint64_t bss_ptr)
{
    if (g_in_bp_depth != 0u) {
        ++g_group_id;
        g_ordinal = 0u;
        g_cur_bss_ptr = bss_ptr;
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
        g_leader_ok = 0u;
        g_leader_vb_mask = 0u;
        g_leader_cb_vs_mask = 0u;
        g_leader_cb_ps_mask = 0u;
#endif
    }
}

static inline uint64_t ue3_bp_hash_ps_tex_samp(uint64_t membase, uint64_t dctx,
                                               uint64_t ddcb, uint64_t h, int *out_ok)
{
    *out_ok = 0;
    if (!is_guest_ptr8(dctx + UE3_BP_CTX_PS_SAMP_OFF) ||
        !is_guest_ptr8(dctx + UE3_BP_CTX_PS_TEX_OFF + (UE3_BP_MAX_PS_TEX_SAMP * 8ULL))) {
        return h;
    }
    const uint64_t cue = ddcb + UE3_BP_GFX_CUE_OFF;
    if (!is_guest_ptr8(cue + UE3_BP_CUE_PS_OFFS_OFF)) {
        return h;
    }
    const uint64_t ps_offs =
        *(const volatile uint64_t *)(uintptr_t)(membase + cue + UE3_BP_CUE_PS_OFFS_OFF);
    if (!is_guest_ptr8(ps_offs) || !is_guest_ptr8(ps_offs + 0x80ULL)) {
        return h;
    }
    const uint64_t fnv_prime = 1099511628211ULL;
    for (uint32_t s = 0u; s < UE3_BP_MAX_PS_TEX_SAMP; ++s) {
        const uint16_t toff = *(const volatile uint16_t *)(uintptr_t)(
            membase + ps_offs + UE3_BP_INO_TEX_ARR_OFF + (uint64_t)s * 2ULL);
        if (toff != 0xffffu) {
            const uint64_t tp = *(const volatile uint64_t *)(uintptr_t)(
                membase + dctx + UE3_BP_CTX_PS_TEX_OFF + (uint64_t)s * 8ULL);
            h ^= ((uint64_t)s << 48) ^ tp;
            h *= fnv_prime;
            const uint64_t inl =
                cue + UE3_BP_CUE_PS_TBL_OFF + (uint64_t)(toff & 0x3fffu) * 4ULL;
            if ((toff & 0x8000u) == 0u && is_guest_ptr4(inl) && is_guest_ptr4(inl + 0x1cULL)) {
                const volatile uint32_t *td = (const volatile uint32_t *)(uintptr_t)(membase + inl);
                for (uint32_t w = 0u; w < 8u; ++w) {
                    h ^= (uint64_t)td[w];
                    h *= fnv_prime;
                }
            } else if (is_guest_ptr8(tp) && is_guest_ptr8(tp + 0x18ULL)) {
                const volatile uint64_t *tq = (const volatile uint64_t *)(uintptr_t)(membase + tp);
                h ^= tq[0]; h *= fnv_prime;
                h ^= tq[1]; h *= fnv_prime;
                h ^= tq[2]; h *= fnv_prime;
                h ^= tq[3]; h *= fnv_prime;
            }
        }
        const uint16_t soff = *(const volatile uint16_t *)(uintptr_t)(
            membase + ps_offs + UE3_BP_INO_SAMP_ARR_OFF + (uint64_t)s * 2ULL);
        if (soff != 0xffffu) {
            const uint64_t sp = *(const volatile uint64_t *)(uintptr_t)(
                membase + dctx + UE3_BP_CTX_PS_SAMP_OFF + (uint64_t)s * 8ULL);
            h ^= (1ULL << 63) ^ ((uint64_t)s << 48) ^ sp;
            h *= fnv_prime;
            const uint64_t inl =
                cue + UE3_BP_CUE_PS_TBL_OFF + (uint64_t)(soff & 0x3fffu) * 4ULL;
            if ((soff & 0x8000u) == 0u && is_guest_ptr4(inl) && is_guest_ptr4(inl + 0x0cULL)) {
                const volatile uint32_t *sd = (const volatile uint32_t *)(uintptr_t)(membase + inl);
                for (uint32_t w = 0u; w < 4u; ++w) {
                    h ^= (uint64_t)sd[w];
                    h *= fnv_prime;
                }
            } else if (is_guest_ptr8(sp) && is_guest_ptr8(sp + 0x08ULL)) {
                const volatile uint64_t *sq = (const volatile uint64_t *)(uintptr_t)(membase + sp);
                h ^= sq[0]; h *= fnv_prime;
                h ^= sq[1]; h *= fnv_prime;
            }
        }
    }
    *out_ok = 1;
    return h;
}

uint32_t ue3_bp_shadow_on_13781b0(uint64_t membase, uint64_t tls_off, uint64_t guest_rsi,
                                  uint64_t policy_ptr)
{
    if (g_in_bp_depth == 0u) {
        return 0u;
    }

    /* Block 2 Stage 2: Dynamic lists (L5/L6/L7) as 1-draw cached-leader groups.
     * NEVER emit ROLE_FOLLOWER_ACTIVE; NEVER key on raw stack x24! */
    if (g_cur_list_id >= UE3_BP_DYN_FIRST_LIST &&
        g_cur_list_id < (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        uint64_t mat_proxy = 0ULL;
        if (membase != 0ULL && is_guest_ptr8(policy_ptr) && is_guest_ptr8(policy_ptr + 0x10ULL)) {
            mat_proxy = *(const volatile uint64_t *)(uintptr_t)(membase + policy_ptr + 0x10ULL);
        } else {
            __atomic_fetch_add(&g_prod_dyn_bad_ptr, 1ULL, __ATOMIC_RELAXED);
            return 0u;
        }
        uint64_t eff_policy = mat_proxy;
        if (is_guest_ptr8(policy_ptr + 0x08ULL)) {
            const uint64_t vf_ptr =
                *(const volatile uint64_t *)(uintptr_t)(membase + policy_ptr + 0x08ULL);
            eff_policy ^= (vf_ptr * 0x9e3779b97f4a7c15ULL);
            eff_policy *= 1099511628211ULL;
        }
        if (g_cur_list_id == 7u) {
            if (g_cur_light_key == 0ULL) {
                return 0u;
            }
            eff_policy ^= g_cur_light_key;
            eff_policy *= 1099511628211ULL;
        }
        const uint32_t dyn_idx = g_cur_list_id - UE3_BP_DYN_FIRST_LIST;
        __atomic_fetch_add(&g_prod_dyn_seen[dyn_idx], 1ULL, __ATOMIC_RELAXED);

        uint32_t suppress_dyn = 0u;
        uint64_t dctx = 0ULL;
        uint64_t ddcb = 0ULL;
        uint64_t dcmd = 0ULL;
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
        const uint32_t dyn_mask = __atomic_load_n(&g_dyn_active_mask, __ATOMIC_RELAXED);
        const int dyn_enabled = (((dyn_mask >> dyn_idx) & 1u) != 0u);
        if (!read_ctx_ptr(membase, tls_off, &dctx)) {
            __atomic_fetch_add(&g_prod_dyn_rej_geom[dyn_idx], 1ULL, __ATOMIC_RELAXED);
            ++g_ordinal;
            return 0u;
        }
        const uint32_t fast_rej = check_dyn_geom_and_cbs_fast(membase, dctx, guest_rsi, dyn_idx);
        if (fast_rej != 0u) {
            if (fast_rej == 1u) {
                __atomic_fetch_add(&g_prod_dyn_rej_geom[dyn_idx], 1ULL, __ATOMIC_RELAXED);
            } else if (fast_rej == 2u) {
                __atomic_fetch_add(&g_prod_dyn_rej_cb_sz[dyn_idx], 1ULL, __ATOMIC_RELAXED);
            } else {
                __atomic_fetch_add(&g_prod_dyn_rej_cb_val[dyn_idx], 1ULL, __ATOMIC_RELAXED);
            }
            ++g_ordinal;
            return 0u;
        }
        if (!dyn_enabled) {
            __atomic_fetch_add(&g_prod_dyn_rej_unlearned[dyn_idx], 1ULL, __ATOMIC_RELAXED);
            ++g_ordinal;
            return 0u;
        }
        if (is_guest_ptr8(dctx + UE3_BP_CTX_DCB_OFF)) {
            ddcb = *(const volatile uint64_t *)(uintptr_t)(membase + dctx + UE3_BP_CTX_DCB_OFF);
            if (read_dcb_for_20b(membase, ddcb, &dcmd)) {
                if (g_cur_list_id == 5u || g_cur_list_id == 7u) {
                    int ps_ok = 0;
                    eff_policy = ue3_bp_hash_ps_tex_samp(membase, dctx, ddcb, eff_policy, &ps_ok);
                    if (!ps_ok) {
                        __atomic_fetch_add(&g_prod_dyn_rej_unlearned[dyn_idx], 1ULL, __ATOMIC_RELAXED);
                        ++g_ordinal;
                        return 0u;
                    }
                }
                uint32_t cand = g_ring_cursor & UE3_BP_RING_MASK;
                if (__atomic_load_n(&g_ring[cand].state, __ATOMIC_ACQUIRE) == UE3_BP_SLOT_FREE) {
                    uint64_t head_save = g_cb_blob_head;
                    if (!capture_follower_slot(&g_ring[cand], membase, dctx, guest_rsi)) {
                        g_cb_blob_head = head_save;
                        ++g_ordinal;
                        return 0u;
                    }
                    g_ring[cand].pass_seq = g_pass_seq & 0x0FFFFFFFu;
                    g_ring[cand].policy_ptr = eff_policy;
                    g_ring[cand].bss_ptr = g_cur_bss_ptr;
                    g_ring[cand].list_id = g_cur_list_id;
                    g_ring[cand]._pad_key = 0u;

                    const struct Ue3BpShadowSlot *ds = &g_ring[cand];
                    uint32_t dvs_mask = 0u;
                    uint32_t dps_mask = 0u;
                    if (!slot_geom_ib_valid_for_active(ds)) {
                        g_cb_blob_head = head_save;
                        __atomic_fetch_add(&g_prod_dyn_rej_geom[dyn_idx], 1ULL, __ATOMIC_RELAXED);
                        ++g_ordinal;
                        return 0u;
                    }
                    if (!slot_cbs_valid_for_active(ds, &dvs_mask, &dps_mask)) {
                        g_cb_blob_head = head_save;
                        __atomic_fetch_add(&g_prod_dyn_rej_cb_val[dyn_idx], 1ULL, __ATOMIC_RELAXED);
                        ++g_ordinal;
                        return 0u;
                    }

                    uint32_t role = UE3_BP_ROLE_DYN_SHADOW;
                    if (ue3_bp_dyn_learned_lookup(g_cur_list_id, eff_policy, g_cur_bss_ptr,
                                                  ds->vb_valid_mask, dvs_mask, dps_mask,
                                                  ue3_bp_pack_cb_sizes(ds->cb_vs),
                                                  ue3_bp_pack_cb_sizes(ds->cb_ps))) {
                        role = UE3_BP_ROLE_LEADER_CACHED;
                        suppress_dyn = 1u;
                    } else {
                        __atomic_fetch_add(&g_prod_dyn_rej_unlearned[dyn_idx], 1ULL, __ATOMIC_RELAXED);
                    }
                    ++g_ring_cursor;
                    __atomic_store_n(&g_ring[cand].state, UE3_BP_SLOT_READY, __ATOMIC_RELEASE);

                    volatile uint32_t *pkt = (volatile uint32_t *)(uintptr_t)(membase + dcmd);
                    pkt[0] = UE3_BP_PM4_NOP_HDR;
                    pkt[1] = UE3_BP_TOKEN_MAGIC;
                    pkt[2] = (role << 28) | (g_pass_seq & 0x0FFFFFFFu);
                    pkt[3] = ((g_group_id & 0xFFFFu) << 16) | (g_ordinal & 0xFFFFu);
                    pkt[4] = cand;
                    __atomic_thread_fence(__ATOMIC_RELEASE);
                    *(volatile uint64_t *)(uintptr_t)(membase + ddcb + 0x10ULL) = dcmd + 20ULL;
                } else {
                    __atomic_fetch_add(&g_ring_full, 1ULL, __ATOMIC_RELAXED);
                }
            } else {
                __atomic_fetch_add(&g_skip_dcb, 1ULL, __ATOMIC_RELAXED);
            }
        }
#else
        if (read_ctx_ptr(membase, tls_off, &dctx) && is_guest_ptr8(dctx + UE3_BP_CTX_DCB_OFF)) {
            ddcb = *(const volatile uint64_t *)(uintptr_t)(membase + dctx + UE3_BP_CTX_DCB_OFF);
            if (read_dcb_for_20b(membase, ddcb, &dcmd)) {
                uint32_t cand = g_ring_cursor & UE3_BP_RING_MASK;
                if (__atomic_load_n(&g_ring[cand].state, __ATOMIC_ACQUIRE) == UE3_BP_SLOT_FREE) {
                    uint64_t head_save = g_cb_blob_head;
                    if (!capture_follower_slot(&g_ring[cand], membase, dctx, guest_rsi)) {
                        g_cb_blob_head = head_save;
                        ++g_ordinal;
                        return 0u;
                    }
                    ++g_ring_cursor;
                    g_ring[cand].pass_seq = g_pass_seq & 0x0FFFFFFFu;
                    g_ring[cand].policy_ptr = eff_policy;
                    g_ring[cand].bss_ptr = g_cur_bss_ptr;
                    g_ring[cand].list_id = g_cur_list_id;
                    g_ring[cand]._pad_key = 0u;
                    __atomic_store_n(&g_ring[cand].state, UE3_BP_SLOT_READY, __ATOMIC_RELEASE);

                    volatile uint32_t *pkt = (volatile uint32_t *)(uintptr_t)(membase + dcmd);
                    pkt[0] = UE3_BP_PM4_NOP_HDR;
                    pkt[1] = UE3_BP_TOKEN_MAGIC;
                    pkt[2] = (UE3_BP_ROLE_DYN_SHADOW << 28) | (g_pass_seq & 0x0FFFFFFFu);
                    pkt[3] = ((g_group_id & 0xFFFFu) << 16) | (g_ordinal & 0xFFFFu);
                    pkt[4] = cand;
                    __atomic_thread_fence(__ATOMIC_RELEASE);
                    *(volatile uint64_t *)(uintptr_t)(membase + ddcb + 0x10ULL) = dcmd + 20ULL;
                } else {
                    __atomic_fetch_add(&g_ring_full, 1ULL, __ATOMIC_RELAXED);
                }
            } else {
                __atomic_fetch_add(&g_skip_dcb, 1ULL, __ATOMIC_RELAXED);
            }
        }
#endif
        ++g_ordinal;
        if (suppress_dyn != 0u) {
            __atomic_fetch_add(&g_prod_dyn_suppressed[dyn_idx], 1ULL, __ATOMIC_RELAXED);
            return 1u;
        }
        return 0u;
    }

    uint64_t ctx = 0ULL;
    uint64_t dcb = 0ULL;
    uint64_t cmd_ptr = 0ULL;
    int injected = 0;

#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    const uint32_t pass_seq = g_pass_seq & 0x0FFFFFFFu;
    if (g_ordinal == 0u) {
        g_leader_ok = 0u;
        if (read_ctx_ptr(membase, tls_off, &ctx) && is_guest_ptr8(ctx + UE3_BP_CTX_DCB_OFF)) {
            dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_BP_CTX_DCB_OFF);
            if (read_dcb_for_20b(membase, dcb, &cmd_ptr)) {
                uint32_t slot_idx = UE3_BP_SLOT_NONE;
                uint32_t cand = g_ring_cursor & UE3_BP_RING_MASK;
                if (__atomic_load_n(&g_ring[cand].state, __ATOMIC_ACQUIRE) == UE3_BP_SLOT_FREE) {
                    uint64_t head_save = g_cb_blob_head;
                    if (capture_follower_slot(&g_ring[cand], membase, ctx, guest_rsi)) {
                        ++g_ring_cursor;
                        g_ring[cand].pass_seq = pass_seq;
                        g_ring[cand].policy_ptr = policy_ptr;
                        g_ring[cand].bss_ptr = g_cur_bss_ptr;
                        g_ring[cand].list_id = g_cur_list_id;
                        g_ring[cand]._pad_key = 0u;
                        __atomic_store_n(&g_ring[cand].state, UE3_BP_SLOT_READY, __ATOMIC_RELEASE);
                        slot_idx = cand;
                    } else {
                        g_cb_blob_head = head_save;
                    }
                } else {
                    __atomic_fetch_add(&g_ring_full, 1ULL, __ATOMIC_RELAXED);
                }

                uint32_t role = UE3_BP_ROLE_LEADER;
                uint32_t suppress_ldr = 0u;
                if (slot_idx != UE3_BP_SLOT_NONE) {
                    const struct Ue3BpShadowSlot *ls = &g_ring[slot_idx];
                    uint32_t ldr_vs_mask = 0u;
                    uint32_t ldr_ps_mask = 0u;
                    if (slot_geom_ib_valid_for_active(ls) &&
                        slot_cbs_valid_for_active(ls, &ldr_vs_mask, &ldr_ps_mask)) {
                        if (ue3_bp_learned_lookup(g_cur_list_id, policy_ptr, g_cur_bss_ptr,
                                                  ls->vb_valid_mask, ldr_vs_mask, ldr_ps_mask,
                                                  ue3_bp_pack_cb_sizes(ls->cb_vs),
                                                  ue3_bp_pack_cb_sizes(ls->cb_ps))) {
                            g_leader_vb_mask = ls->vb_valid_mask;
                            g_leader_cb_vs_mask = ldr_vs_mask;
                            g_leader_cb_ps_mask = ldr_ps_mask;
                            g_leader_ok = 1u;
                            role = UE3_BP_ROLE_LEADER_CACHED;
                            suppress_ldr = 1u;
                        }
                    } else {
                        __atomic_fetch_add(&g_prod_rej_guard, 1ULL, __ATOMIC_RELAXED);
                    }
                }

                volatile uint32_t *pkt = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
                pkt[0] = UE3_BP_PM4_NOP_HDR;
                pkt[1] = UE3_BP_TOKEN_MAGIC;
                pkt[2] = (role << 28) | pass_seq;
                pkt[3] = ((g_group_id & 0xFFFFu) << 16) | 0u;
                pkt[4] = slot_idx;
                __atomic_thread_fence(__ATOMIC_RELEASE);
                *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 20ULL;
                injected = 1;
                if (suppress_ldr != 0u) {
                    __atomic_fetch_add(&g_prod_ldr_suppressed, 1ULL, __ATOMIC_RELAXED);
                    ++g_ordinal;
                    return 1u;
                }
            }
        }
        if (!injected) {
            __atomic_fetch_add(&g_skip_dcb, 1ULL, __ATOMIC_RELAXED);
        }
        ++g_ordinal;
        return 0u;
    }

    if (g_leader_ok != 0u &&
        read_ctx_ptr(membase, tls_off, &ctx) && is_guest_ptr8(ctx + UE3_BP_CTX_DCB_OFF)) {
        dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_BP_CTX_DCB_OFF);
        if (read_dcb_for_20b(membase, dcb, &cmd_ptr)) {
            uint32_t cand = g_ring_cursor & UE3_BP_RING_MASK;
            if (__atomic_load_n(&g_ring[cand].state, __ATOMIC_ACQUIRE) == UE3_BP_SLOT_FREE) {
                uint64_t head_save = g_cb_blob_head;
                if (!capture_follower_slot(&g_ring[cand], membase, ctx, guest_rsi)) {
                    g_cb_blob_head = head_save;
                    __atomic_fetch_add(&g_fallback_draws, 1ULL, __ATOMIC_RELAXED);
                    ++g_ordinal;
                    return 0u;
                }
                g_ring[cand].pass_seq = pass_seq;
                g_ring[cand].policy_ptr = policy_ptr;
                g_ring[cand].bss_ptr = g_cur_bss_ptr;
                g_ring[cand].list_id = g_cur_list_id;
                g_ring[cand]._pad_key = 0u;
                const struct Ue3BpShadowSlot *s = &g_ring[cand];
                uint32_t fol_vs_mask = 0u;
                uint32_t fol_ps_mask = 0u;
                if (slot_geom_ib_valid_for_active(s) &&
                    (s->vb_valid_mask & g_leader_vb_mask) == g_leader_vb_mask &&
                    slot_cbs_valid_for_active(s, &fol_vs_mask, &fol_ps_mask) &&
                    (fol_vs_mask & g_leader_cb_vs_mask) == g_leader_cb_vs_mask &&
                    (fol_ps_mask & g_leader_cb_ps_mask) == g_leader_cb_ps_mask) {
                    ++g_ring_cursor;
                    __atomic_store_n(&g_ring[cand].state, UE3_BP_SLOT_READY, __ATOMIC_RELEASE);

                    volatile uint32_t *pkt = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
                    pkt[0] = UE3_BP_PM4_NOP_HDR;
                    pkt[1] = UE3_BP_TOKEN_MAGIC;
                    pkt[2] = (UE3_BP_ROLE_FOLLOWER_ACTIVE << 28) | pass_seq;
                    pkt[3] = ((g_group_id & 0xFFFFu) << 16) | (g_ordinal & 0xFFFFu);
                    pkt[4] = cand;
                    __atomic_thread_fence(__ATOMIC_RELEASE);
                    *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 20ULL;
                    __atomic_fetch_add(&g_prod_suppressed, 1ULL, __ATOMIC_RELAXED);
                    ++g_ordinal;
                    return 1u;
                }
                g_cb_blob_head = head_save;
                __atomic_fetch_add(&g_prod_rej_guard, 1ULL, __ATOMIC_RELAXED);
            } else {
                __atomic_fetch_add(&g_ring_full, 1ULL, __ATOMIC_RELAXED);
            }
        } else {
            __atomic_fetch_add(&g_skip_dcb, 1ULL, __ATOMIC_RELAXED);
        }
    }

    __atomic_fetch_add(&g_fallback_draws, 1ULL, __ATOMIC_RELAXED);
    ++g_ordinal;
    return 0u;
#else
    if (read_ctx_ptr(membase, tls_off, &ctx) && is_guest_ptr8(ctx + UE3_BP_CTX_DCB_OFF)) {
        dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_BP_CTX_DCB_OFF);
        if (read_dcb_for_20b(membase, dcb, &cmd_ptr)) {
            uint32_t slot_idx = UE3_BP_SLOT_NONE;
            if (g_ordinal > 0u) {
                uint32_t cand = g_ring_cursor & UE3_BP_RING_MASK;
                if (__atomic_load_n(&g_ring[cand].state, __ATOMIC_ACQUIRE) == UE3_BP_SLOT_FREE) {
                    uint64_t head_save = g_cb_blob_head;
                    if (capture_follower_slot(&g_ring[cand], membase, ctx, guest_rsi)) {
                        ++g_ring_cursor;
                        g_ring[cand].policy_ptr = policy_ptr;
                        g_ring[cand].bss_ptr = g_cur_bss_ptr;
                        g_ring[cand].list_id = g_cur_list_id;
                        g_ring[cand]._pad_key = 0u;
                        __atomic_store_n(&g_ring[cand].state, UE3_BP_SLOT_READY, __ATOMIC_RELEASE);
                        slot_idx = cand;
                    } else {
                        g_cb_blob_head = head_save;
                    }
                } else {
                    __atomic_fetch_add(&g_ring_full, 1ULL, __ATOMIC_RELAXED);
                }
            }

            volatile uint32_t *pkt = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
            pkt[0] = UE3_BP_PM4_NOP_HDR;
            pkt[1] = UE3_BP_TOKEN_MAGIC;
            pkt[2] = g_pass_seq;
            pkt[3] = ((g_group_id & 0xFFFFu) << 16) | (g_ordinal & 0xFFFFu);
            pkt[4] = slot_idx;
            __atomic_thread_fence(__ATOMIC_RELEASE);
            *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 20ULL;
            injected = 1;
        }
    }

    if (!injected) {
        __atomic_fetch_add(&g_skip_dcb, 1ULL, __ATOMIC_RELAXED);
    }

    ++g_ordinal;
    return 0u;
#endif
}

const struct Ue3BpShadowSlot *ue3_bp_shadow_acquire_slot(uint32_t slot_idx)
{
    if (slot_idx >= UE3_BP_RING_SLOTS) {
        return NULL;
    }
    if (__atomic_load_n(&g_ring[slot_idx].state, __ATOMIC_ACQUIRE) != UE3_BP_SLOT_READY) {
        return NULL;
    }
    return &g_ring[slot_idx];
}

const uint8_t *ue3_bp_shadow_get_cb_blob(void)
{
    return g_cb_blob;
}

uint32_t ue3_bp_shadow_get_dyn_max_cb_bytes(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0u;
    }
    return __atomic_load_n(&g_dyn_max_cb_bytes[list_id - UE3_BP_DYN_FIRST_LIST], __ATOMIC_RELAXED);
}

void ue3_bp_shadow_get_blob_stats(uint64_t *wraps, uint64_t *full, uint64_t *bytes_total)
{
    if (wraps != NULL) {
        *wraps = __atomic_load_n(&g_cb_blob_wraps, __ATOMIC_RELAXED);
    }
    if (full != NULL) {
        *full = __atomic_load_n(&g_cb_blob_full, __ATOMIC_RELAXED);
    }
    if (bytes_total != NULL) {
        *bytes_total = __atomic_load_n(&g_cb_blob_bytes_total, __ATOMIC_RELAXED);
    }
}

void ue3_bp_shadow_release_slot(uint32_t slot_idx)
{
    if (slot_idx >= UE3_BP_RING_SLOTS) {
        return;
    }
    if (g_slot_done[slot_idx] != 0u ||
        __atomic_load_n(&g_ring[slot_idx].state, __ATOMIC_ACQUIRE) != UE3_BP_SLOT_READY) {
        return;
    }
    /* Consumer-only FIFO retirement: advance g_cb_blob_tail strictly in slot order so it can
     * never overtake a concurrently held slot (e.g. pending_leader while follower runs). */
    g_slot_done[slot_idx] = 1u;
    g_slot_done_be[slot_idx] = g_ring[slot_idx].blob_end;

    uint64_t cur_tail = __atomic_load_n(&g_cb_blob_tail, __ATOMIC_RELAXED);
    uint64_t new_tail = cur_tail;
    uint32_t retire_start = g_ring_retire_cursor;
    uint32_t retire_count = 0u;
    while (retire_count < UE3_BP_RING_SLOTS) {
        uint32_t r = (retire_start + retire_count) & UE3_BP_RING_MASK;
        if (g_slot_done[r] == 0u) {
            break;
        }
        uint64_t be = g_slot_done_be[r];
        if (be != 0ULL && be > new_tail) {
            new_tail = be;
        }
        g_slot_done[r] = 0u;
        g_slot_done_be[r] = 0ULL;
        ++retire_count;
    }
    if (retire_count == 0u) {
        return;
    }
    g_ring_retire_cursor = (retire_start + retire_count) & UE3_BP_RING_MASK;
    /* Advance g_cb_blob_tail (release) BEFORE marking slots FREE (release). */
    if (new_tail > cur_tail) {
        __atomic_store_n(&g_cb_blob_tail, new_tail, __ATOMIC_RELEASE);
    }
    for (uint32_t i = 0u; i < retire_count; ++i) {
        uint32_t r = (retire_start + i) & UE3_BP_RING_MASK;
        __atomic_store_n(&g_ring[r].state, UE3_BP_SLOT_FREE, __ATOMIC_RELEASE);
    }
}

uint64_t ue3_bp_shadow_get_skip_dcb(void)
{
    return __atomic_load_n(&g_skip_dcb, __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_ring_full(void)
{
    return __atomic_load_n(&g_ring_full, __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_fallback_draws(void)
{
    return __atomic_load_n(&g_fallback_draws, __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_suppressed(void)
{
    return __atomic_load_n(&g_prod_suppressed, __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_ldr_suppressed(void)
{
    return __atomic_load_n(&g_prod_ldr_suppressed, __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_bad_ptr(void)
{
    return __atomic_load_n(&g_prod_dyn_bad_ptr, __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_nested(void)
{
    return __atomic_load_n(&g_prod_dyn_nested, __ATOMIC_RELAXED);
}

uint32_t ue3_bp_shadow_get_dyn_mask(void)
{
    return __atomic_load_n(&g_dyn_active_mask, __ATOMIC_RELAXED);
}

void ue3_bp_shadow_set_dyn_mask(uint32_t mask)
{
    __atomic_store_n(&g_dyn_active_mask, mask & 0x7u, __ATOMIC_RELAXED);
}

uint32_t ue3_bp_shadow_set_cb_blob_mb(uint32_t mb)
{
    /* Only power-of-2 sizes 4, 8, or 16 MiB (backing array is 16 MiB). */
    uint32_t clamped = 16u;
    if (mb == 4u || mb == 8u || mb == 16u) {
        clamped = mb;
    }
    uint32_t bytes = clamped * 1024u * 1024u;
    __atomic_store_n(&g_cb_blob_bytes_cfg, bytes, __ATOMIC_RELAXED);
    __atomic_store_n(&g_cb_blob_mask_cfg, bytes - 1u, __ATOMIC_RELAXED);
    return clamped;
}

uint64_t ue3_bp_shadow_get_dyn_seen(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0ULL;
    }
    return __atomic_load_n(&g_prod_dyn_seen[list_id - UE3_BP_DYN_FIRST_LIST], __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_suppressed(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0ULL;
    }
    return __atomic_load_n(&g_prod_dyn_suppressed[list_id - UE3_BP_DYN_FIRST_LIST],
                           __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_rej_geom(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0ULL;
    }
    return __atomic_load_n(&g_prod_dyn_rej_geom[list_id - UE3_BP_DYN_FIRST_LIST],
                           __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_rej_cb_sz(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0ULL;
    }
    return __atomic_load_n(&g_prod_dyn_rej_cb_sz[list_id - UE3_BP_DYN_FIRST_LIST],
                           __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_rej_cb_val(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0ULL;
    }
    return __atomic_load_n(&g_prod_dyn_rej_cb_val[list_id - UE3_BP_DYN_FIRST_LIST],
                           __ATOMIC_RELAXED);
}

uint64_t ue3_bp_shadow_get_dyn_rej_unlearned(uint32_t list_id)
{
    if (list_id < UE3_BP_DYN_FIRST_LIST ||
        list_id >= (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS)) {
        return 0ULL;
    }
    return __atomic_load_n(&g_prod_dyn_rej_unlearned[list_id - UE3_BP_DYN_FIRST_LIST],
                           __ATOMIC_RELAXED);
}

void ue3_bp_shadow_mark_learned_sz(uint32_t list_id, uint64_t policy_ptr, uint64_t bss_ptr,
                                   uint32_t vb_mask, uint32_t cb_vs_mask, uint32_t cb_ps_mask,
                                   uint64_t cb_vs_min_sz, uint64_t cb_ps_min_sz)
{
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    const int is_dyn = (list_id >= UE3_BP_DYN_FIRST_LIST &&
                        list_id < (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS));
    _Atomic uint32_t *gen_ptr = is_dyn ? &g_dyn_learned_gen : &g_learned_gen;
    _Atomic uint32_t *seq_ptr = is_dyn ? &g_dyn_learned_pub_seq : &g_learned_pub_seq;
    struct Ue3BpLearnedEntry *tbl = is_dyn ? g_dyn_learned : g_learned;
    uint32_t cur_gen = __atomic_load_n(gen_ptr, __ATOMIC_ACQUIRE);
    if (cur_gen == 0u) {
        return;
    }
    uint32_t idx = is_dyn ? ue3_bp_dyn_learned_hash(list_id, policy_ptr, bss_ptr)
                          : ue3_bp_learned_hash(list_id, policy_ptr, bss_ptr);
    struct Ue3BpLearnedEntry *e = &tbl[idx];
    if (__atomic_load_n(&e->pub_seq, __ATOMIC_ACQUIRE) == 0xFFFFFFFFu &&
        __atomic_load_n(&e->gen, __ATOMIC_RELAXED) == cur_gen &&
        __atomic_load_n(&e->list_id, __ATOMIC_RELAXED) == list_id &&
        __atomic_load_n(&e->policy_ptr, __ATOMIC_RELAXED) == policy_ptr &&
        __atomic_load_n(&e->bss_ptr, __ATOMIC_RELAXED) == bss_ptr) {
        return;
    }
    uint32_t seq = __atomic_fetch_add(seq_ptr, 1u, __ATOMIC_RELAXED) + 1u;
    if (seq == 0u || seq == 0xFFFFFFFFu) {
        seq = __atomic_fetch_add(seq_ptr, 1u, __ATOMIC_RELAXED) + 1u;
        if (seq == 0u || seq == 0xFFFFFFFFu) {
            seq = 1u;
        }
    }
    __atomic_store_n(&e->pub_seq, 0u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&e->policy_ptr, policy_ptr, __ATOMIC_RELAXED);
    __atomic_store_n(&e->bss_ptr, bss_ptr, __ATOMIC_RELAXED);
    __atomic_store_n(&e->cb_vs_min_sz, cb_vs_min_sz, __ATOMIC_RELAXED);
    __atomic_store_n(&e->cb_ps_min_sz, cb_ps_min_sz, __ATOMIC_RELAXED);
    __atomic_store_n(&e->list_id, list_id, __ATOMIC_RELAXED);
    __atomic_store_n(&e->gen, cur_gen, __ATOMIC_RELAXED);
    __atomic_store_n(&e->vb_mask, vb_mask, __ATOMIC_RELAXED);
    __atomic_store_n(&e->cb_vs_mask, cb_vs_mask, __ATOMIC_RELAXED);
    __atomic_store_n(&e->cb_ps_mask, cb_ps_mask, __ATOMIC_RELAXED);
    __atomic_store_n(&e->pub_seq, seq, __ATOMIC_RELEASE);
#else
    (void)list_id;
    (void)policy_ptr;
    (void)bss_ptr;
    (void)vb_mask;
    (void)cb_vs_mask;
    (void)cb_ps_mask;
    (void)cb_vs_min_sz;
    (void)cb_ps_min_sz;
#endif
}

void ue3_bp_shadow_mark_learned(uint32_t list_id, uint64_t policy_ptr, uint64_t bss_ptr,
                                uint32_t vb_mask, uint32_t cb_vs_mask, uint32_t cb_ps_mask)
{
    ue3_bp_shadow_mark_learned_sz(list_id, policy_ptr, bss_ptr, vb_mask, cb_vs_mask, cb_ps_mask,
                                  0ULL, 0ULL);
}

void ue3_bp_shadow_unmark_learned(uint32_t list_id, uint64_t policy_ptr, uint64_t bss_ptr)
{
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    const int is_dyn = (list_id >= UE3_BP_DYN_FIRST_LIST &&
                        list_id < (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS));
    struct Ue3BpLearnedEntry *tbl = is_dyn ? g_dyn_learned : g_learned;
    uint32_t idx = is_dyn ? ue3_bp_dyn_learned_hash(list_id, policy_ptr, bss_ptr)
                          : ue3_bp_learned_hash(list_id, policy_ptr, bss_ptr);
    struct Ue3BpLearnedEntry *e = &tbl[idx];
    uint64_t pp = __atomic_load_n(&e->policy_ptr, __ATOMIC_RELAXED);
    uint64_t bp = __atomic_load_n(&e->bss_ptr, __ATOMIC_RELAXED);
    uint32_t lid = __atomic_load_n(&e->list_id, __ATOMIC_RELAXED);
    if (pp == policy_ptr && bp == bss_ptr && lid == list_id) {
        __atomic_store_n(&e->pub_seq, 0u, __ATOMIC_RELEASE);
    }
#else
    (void)list_id;
    (void)policy_ptr;
    (void)bss_ptr;
#endif
}

void ue3_bp_shadow_quarantine_learned(uint32_t list_id, uint64_t policy_ptr, uint64_t bss_ptr)
{
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    const int is_dyn = (list_id >= UE3_BP_DYN_FIRST_LIST &&
                        list_id < (UE3_BP_DYN_FIRST_LIST + UE3_BP_DYN_NUM_LISTS));
    _Atomic uint32_t *gen_ptr = is_dyn ? &g_dyn_learned_gen : &g_learned_gen;
    struct Ue3BpLearnedEntry *tbl = is_dyn ? g_dyn_learned : g_learned;
    uint32_t cur_gen = __atomic_load_n(gen_ptr, __ATOMIC_ACQUIRE);
    if (cur_gen == 0u) {
        return;
    }
    uint32_t idx = is_dyn ? ue3_bp_dyn_learned_hash(list_id, policy_ptr, bss_ptr)
                          : ue3_bp_learned_hash(list_id, policy_ptr, bss_ptr);
    struct Ue3BpLearnedEntry *e = &tbl[idx];
    __atomic_store_n(&e->pub_seq, 0u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&e->policy_ptr, policy_ptr, __ATOMIC_RELAXED);
    __atomic_store_n(&e->bss_ptr, bss_ptr, __ATOMIC_RELAXED);
    __atomic_store_n(&e->list_id, list_id, __ATOMIC_RELAXED);
    __atomic_store_n(&e->gen, cur_gen, __ATOMIC_RELAXED);
    __atomic_store_n(&e->pub_seq, 0xFFFFFFFFu, __ATOMIC_RELEASE);
#else
    (void)list_id;
    (void)policy_ptr;
    (void)bss_ptr;
#endif
}

void ue3_bp_shadow_invalidate_learned(void)
{
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    uint32_t next = __atomic_fetch_add(&g_learned_gen, 1u, __ATOMIC_RELEASE) + 1u;
    if (next == 0u) {
        __atomic_store_n(&g_learned_gen, 1u, __ATOMIC_RELEASE);
    }
    uint32_t dnext = __atomic_fetch_add(&g_dyn_learned_gen, 1u, __ATOMIC_RELEASE) + 1u;
    if (dnext == 0u) {
        __atomic_store_n(&g_dyn_learned_gen, 1u, __ATOMIC_RELEASE);
    }
#endif
}
