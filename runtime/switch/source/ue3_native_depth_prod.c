/*
 * L1 UE3 Native Depth Pre-Pass pure-GPR producer (ME1_UE3_NATIVE_DEPTH_PASS, T5046).
 *
 * Compiled with -mgeneral-regs-only, -fno-builtin-memset, -fno-builtin-memcpy,
 * -fno-tree-loop-distribute-patterns:
 *   - Zero external calls on hot paths.
 *   - Zero FP/NEON instructions (matrices copied/checked as uint32_t bit patterns).
 *   - Lock-free atomic state transitions (FREE -> WRITING -> READY -> CONSUMED -> FREE)
 *     between game producer thread and CP Vulkan consumer thread.
 */
#include <stddef.h>
#include <stdint.h>

#define UE3_NDP_RING_SLOTS      16u
#define UE3_NDP_MAX_DRAWS       1024u

/* Batch slot atomic states. */
#define UE3_NDP_STATE_FREE      0u
#define UE3_NDP_STATE_WRITING   1u
#define UE3_NDP_STATE_READY     2u
#define UE3_NDP_STATE_CONSUMED  3u

/* PM4 Type3 IT_NOP (opcode 0x10), count=2 (3 payload dwords, 16 bytes total). */
#define UE3_NDP_PM4_NOP_HDR     0xC0021000u
#define UE3_NDP_TOKEN_MAGIC     0x55453344u /* "UE3D" */

/* Guest address space bound (40-bit PS4 virtual address space). */
#define UE3_NDP_GUEST_MIN       0x10000ULL
#define UE3_NDP_GUEST_MAX       0x10000000000ULL

/* OrbisRHI live state offsets in ctx = *(tls_ptr - 8). */
#define UE3_NDP_CTX_DEPTH_OFF   0x200a0ULL
#define UE3_NDP_CTX_COLOR_OFF   0x200d8ULL
#define UE3_NDP_CTX_VB0_OFF     0x208a0ULL
#define UE3_NDP_CTX_DCB_OFF     0x209e8ULL

/* FViewInfo offsets (verified in ejec. 1300 / p268 on ue3-viewinfo.bin and T5102):
 *   +0x1f0: TranslatedViewProjectionMatrix (float[16], 64 B)
 *   +0x270: PreViewTranslation (float[3], 12 B)
 *   +0x598: StaticMeshVisibilityMap inline TBitArray
 */
#define UE3_NDP_VIEWPROJ_OFF        0x1f0ULL
#define UE3_NDP_PRE_VIEW_TRANS_OFF  0x270ULL
#define UE3_NDP_VIEW_VIS_INLINE_OFF 0x598ULL
#define UE3_NDP_VIEW_VIS_SECOND_OFF 0x5a8ULL
#define UE3_NDP_VIEWINFO_END        0x5b0ULL

/* UE3 FSceneRenderer / FScene / List 0 (PositionOnlyDepthDrawList) offsets (T5102). */
#define UE3_NDP_RENDERER_SCENE_OFF  0x00ULL
#define UE3_NDP_DPG_STRIDE          0xd20ULL
#define UE3_NDP_LIST0_POSONLY_OFF   0x10ULL
#define UE3_NDP_LINK_STRIDE_POSONLY 0x68ULL
#define UE3_NDP_LINK_COMPACT_OFF    0x00ULL
#define UE3_NDP_LINK_NUM_OFF        0x08ULL
#define UE3_NDP_LINK_ELEMS_OFF      0x10ULL
#define UE3_NDP_LINK_FLAGS_OFF      0x38ULL
#define UE3_NDP_ELEM_STRIDE         0x18ULL
#define UE3_NDP_ELEM_MESH_OFF       0x08ULL
#define UE3_NDP_MAX_POLICIES        4096u
#define UE3_NDP_MAX_ELEMS_PER_LINK  16384u
#define UE3_NDP_MAX_LINK_IDX        65536u
#define UE3_NDP_MAX_VIS_WORD_IDX    65536u

/* Binary-compatible with native_pass::Ue3StaticDepthDraw (104 bytes). */
typedef struct Ue3NativeDepthDrawC {
    uint64_t ib_guest_addr;          /* 0x00 */
    uint64_t vb0_guest_addr;         /* 0x08 */
    uint32_t first_index;            /* 0x10 */
    uint32_t num_prims;              /* 0x14 */
    uint32_t min_vtx;                /* 0x18 */
    uint32_t max_vtx;                /* 0x1c */
    uint32_t vb0_size;               /* 0x20 */
    uint32_t vb0_stride;             /* 0x24 */
    uint32_t local_to_world_u32[16]; /* 0x28..0x67 */
} Ue3NativeDepthDrawC;

typedef struct Ue3NativeDepthBatchC {
    volatile uint32_t state;
    uint32_t seq;
    uint32_t count;
    uint32_t esi;
    uint64_t rt0_ptr;
    uint64_t ds_ptr;
    uint64_t dcb_ptr;
    uint32_t view_proj_u32[16];
    uint32_t pre_view_translation[3];
    uint32_t _pad_pvt;
    Ue3NativeDepthDrawC draws[UE3_NDP_MAX_DRAWS];
} Ue3NativeDepthBatchC;

_Static_assert(sizeof(Ue3NativeDepthDrawC) == 104u, "Ue3NativeDepthDrawC size mismatch");
_Static_assert(offsetof(Ue3NativeDepthDrawC, local_to_world_u32) == 0x28u, "l2w offset mismatch");

static Ue3NativeDepthBatchC g_batches[UE3_NDP_RING_SLOTS];

static uint32_t g_in_prepass = 0u;
static uint32_t g_prepass_closed = 0u;
static uint32_t g_active_slot = 0u;
static uint32_t g_next_slot_hint = 0u;
static uint32_t g_next_seq = 1u;

/* Exact ordered FMeshElement* pointers from List 0 (PositionOnlyDepthDrawList). */
static uint64_t g_list0_meshes[UE3_NDP_MAX_DRAWS];
static uint32_t g_list0_expected = 0u;
static uint32_t g_list0_cursor = 0u;

static uint64_t g_prod_draws_fb = 0ULL;
static uint64_t g_prod_skip_dcb = 0ULL;
static uint64_t g_prod_recycled = 0ULL;
static uint64_t g_prod_rej_non_list0 = 0ULL;

static inline int is_guest_ptr(uint64_t p)
{
    return p > UE3_NDP_GUEST_MIN && p < UE3_NDP_GUEST_MAX;
}

static inline int is_guest_ptr4(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 3ULL) == 0ULL);
}

static inline int is_guest_ptr8(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 7ULL) == 0ULL);
}

static inline int is_finite_f32_bits(uint32_t bits)
{
    return (bits & 0x7f800000u) != 0x7f800000u;
}

static inline int copy_and_check_mat4_u32(uint32_t *dst, uint64_t membase, uint64_t guest_addr)
{
    const volatile uint32_t *src =
        (const volatile uint32_t *)(uintptr_t)(membase + guest_addr);
    volatile uint32_t *out = (volatile uint32_t *)dst;
    for (uint32_t i = 0u; i < 16u; ++i) {
        uint32_t w = src[i];
        if (!is_finite_f32_bits(w)) {
            return 0;
        }
        out[i] = w;
    }
    return 1;
}

static inline int copy_and_check_vec3_u32(uint32_t *dst, uint64_t membase, uint64_t guest_addr)
{
    const volatile uint32_t *src =
        (const volatile uint32_t *)(uintptr_t)(membase + guest_addr);
    volatile uint32_t *out = (volatile uint32_t *)dst;
    for (uint32_t i = 0u; i < 3u; ++i) {
        uint32_t w = src[i];
        if (!is_finite_f32_bits(w)) {
            return 0;
        }
        out[i] = w;
    }
    return 1;
}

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

static inline int check_dcb_has_16b(uint64_t membase, uint64_t dcb,
                                    uint64_t *out_cmd_ptr)
{
    if (!is_guest_ptr8(dcb) || !is_guest_ptr8(dcb + 0x10ULL)) {
        return 0;
    }
    uint64_t begin_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ULL);
    uint64_t end_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x08ULL);
    uint64_t cmd_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL);
    if (!is_guest_ptr(begin_ptr) || !is_guest_ptr(end_ptr) || !is_guest_ptr4(cmd_ptr) ||
        cmd_ptr < begin_ptr || cmd_ptr > end_ptr || (end_ptr - cmd_ptr) < 16ULL) {
        return 0;
    }
    if (out_cmd_ptr != NULL) {
        *out_cmd_ptr = cmd_ptr;
    }
    return 1;
}

static uint32_t collect_list0_visible_meshes(uint64_t membase, uint64_t guest_rdi,
                                             uint32_t esi, uint64_t guest_rdx)
{
    if (!is_guest_ptr8(guest_rdi) || !is_guest_ptr8(guest_rdi + UE3_NDP_RENDERER_SCENE_OFF + 8ULL)) {
        return 0u;
    }
    uint64_t scene = *(const volatile uint64_t *)(uintptr_t)(membase + guest_rdi + UE3_NDP_RENDERER_SCENE_OFF);
    if (!is_guest_ptr8(scene)) {
        return 0u;
    }
    uint64_t list_hdr = scene + (uint64_t)esi * UE3_NDP_DPG_STRIDE + UE3_NDP_LIST0_POSONLY_OFF;
    if (!is_guest_ptr8(list_hdr) || !is_guest_ptr8(list_hdr + 0x18ULL)) {
        return 0u;
    }

    /* StaticMeshVisibilityMap TBitArray: inline words at View+0x598 or secondary ptr at View+0x5a8. */
    uint64_t vis_sec = *(const volatile uint64_t *)(uintptr_t)(membase + guest_rdx + UE3_NDP_VIEW_VIS_SECOND_OFF);
    uint64_t vis_words = is_guest_ptr4(vis_sec) ? vis_sec : (guest_rdx + UE3_NDP_VIEW_VIS_INLINE_OFF);
    if (!is_guest_ptr4(vis_words)) {
        return 0u;
    }

    uint64_t ordered_data = *(const volatile uint64_t *)(uintptr_t)(membase + list_hdr + 0x00ULL);
    int32_t  ordered_num  = *(const volatile int32_t  *)(uintptr_t)(membase + list_hdr + 0x08ULL);
    uint64_t links_data   = *(const volatile uint64_t *)(uintptr_t)(membase + list_hdr + 0x10ULL);
    if (ordered_num <= 0 || !is_guest_ptr4(ordered_data) || !is_guest_ptr8(links_data)) {
        return 0u;
    }

    uint32_t n_pol = (uint32_t)ordered_num;
    if (n_pol > UE3_NDP_MAX_POLICIES) {
        n_pol = UE3_NDP_MAX_POLICIES;
    }

    uint32_t out_n = 0u;
    for (uint32_t p = 0u; p < n_pol && out_n < UE3_NDP_MAX_DRAWS; ++p) {
        int32_t lidx = *(const volatile int32_t *)(uintptr_t)(membase + ordered_data + (uint64_t)p * 4ULL);
        if (lidx < 0 || (uint32_t)lidx >= UE3_NDP_MAX_LINK_IDX) {
            continue;
        }
        uint64_t link = links_data + (uint64_t)(uint32_t)lidx * UE3_NDP_LINK_STRIDE_POSONLY;
        if (!is_guest_ptr8(link) || !is_guest_ptr8(link + UE3_NDP_LINK_STRIDE_POSONLY)) {
            continue;
        }
        int32_t num_elems = *(const volatile int32_t *)(uintptr_t)(membase + link + UE3_NDP_LINK_NUM_OFF);
        if (num_elems <= 0) {
            continue;
        }
        uint64_t compact = *(const volatile uint64_t *)(uintptr_t)(membase + link + UE3_NDP_LINK_COMPACT_OFF);
        uint64_t elems   = *(const volatile uint64_t *)(uintptr_t)(membase + link + UE3_NDP_LINK_ELEMS_OFF);
        if (!is_guest_ptr4(compact) || !is_guest_ptr8(elems)) {
            continue;
        }
        uint8_t pflags = *(const volatile uint8_t *)(uintptr_t)(membase + link + UE3_NDP_LINK_FLAGS_OFF);
        uint32_t passes = ((pflags & 0x4u) != 0u) ? 2u : 1u;
        uint32_t ne = (uint32_t)num_elems;
        if (ne > UE3_NDP_MAX_ELEMS_PER_LINK) {
            ne = UE3_NDP_MAX_ELEMS_PER_LINK;
        }
        for (uint32_t e = 0u; e < ne && out_n < UE3_NDP_MAX_DRAWS; ++e) {
            int32_t  widx = *(const volatile int32_t  *)(uintptr_t)(membase + compact + (uint64_t)e * 8ULL);
            uint32_t mask = *(const volatile uint32_t *)(uintptr_t)(membase + compact + (uint64_t)e * 8ULL + 4ULL);
            if (widx < 0 || (uint32_t)widx >= UE3_NDP_MAX_VIS_WORD_IDX) {
                continue;
            }
            uint32_t vw = *(const volatile uint32_t *)(uintptr_t)(membase + vis_words + (uint64_t)(uint32_t)widx * 4ULL);
            if ((vw & mask) == 0u) {
                continue;
            }
            uint64_t elem_ptr = elems + (uint64_t)e * UE3_NDP_ELEM_STRIDE;
            if (!is_guest_ptr8(elem_ptr + UE3_NDP_ELEM_MESH_OFF)) {
                continue;
            }
            uint64_t mesh_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + elem_ptr + UE3_NDP_ELEM_MESH_OFF);
            if (!is_guest_ptr8(mesh_ptr)) {
                continue;
            }
            for (uint32_t rep = 0u; rep < passes && out_n < UE3_NDP_MAX_DRAWS; ++rep) {
                g_list0_meshes[out_n++] = mesh_ptr;
            }
        }
    }
    return out_n;
}

static void ue3_native_depth_flush_batch(uint64_t membase, uint64_t tls_off)
{
    if (g_in_prepass == 0u) {
        return;
    }
    g_in_prepass = 0u;
    g_prepass_closed = 1u;

    uint32_t slot = g_active_slot;
    Ue3NativeDepthBatchC *b = &g_batches[slot];
    if (b->count == 0u) {
        __atomic_store_n(&b->state, UE3_NDP_STATE_FREE, __ATOMIC_RELEASE);
        return;
    }

    uint64_t ctx = 0ULL;
    uint64_t dcb = b->dcb_ptr;
    if (read_ctx_ptr(membase, tls_off, &ctx) && is_guest_ptr8(ctx + UE3_NDP_CTX_DCB_OFF)) {
        uint64_t cur_dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_DCB_OFF);
        if (is_guest_ptr8(cur_dcb)) {
            dcb = cur_dcb;
        }
    }

    uint64_t cmd_ptr = 0ULL;
    if (membase == 0ULL || !check_dcb_has_16b(membase, dcb, &cmd_ptr)) {
        __atomic_fetch_add(&g_prod_skip_dcb, 1ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&b->state, UE3_NDP_STATE_FREE, __ATOMIC_RELEASE);
        return;
    }

    uint32_t seq = b->seq;
    /* Publish batch before injecting the IT_NOP token so CP sees READY. */
    __atomic_store_n(&b->state, UE3_NDP_STATE_READY, __ATOMIC_RELEASE);

    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
    dst[0] = UE3_NDP_PM4_NOP_HDR;
    dst[1] = UE3_NDP_TOKEN_MAGIC;
    dst[2] = slot;
    dst[3] = seq;
    *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 16ULL;
}

void ue3_native_depth_on_123ead0_enter(uint64_t membase, uint64_t tls_off,
                                       uint64_t guest_rsi, uint64_t guest_rdx,
                                       uint64_t guest_rdi)
{
    if (g_in_prepass != 0u) {
        return;
    }
    g_prepass_closed = 1u;
    g_list0_expected = 0u;
    g_list0_cursor = 0u;

    /* Restrict strictly to SDPG_World (esi == 1): skip SDPG_Foreground (esi == 2) overlays. */
    uint32_t esi = (uint32_t)guest_rsi;
    if (esi != 1u) {
        return;
    }
    if (membase == 0ULL || !is_guest_ptr8(guest_rdx) ||
        guest_rdx > (UE3_NDP_GUEST_MAX - UE3_NDP_VIEWINFO_END)) {
        return;
    }

    uint32_t expected = collect_list0_visible_meshes(membase, guest_rdi, esi, guest_rdx);
    if (expected == 0u) {
        return;
    }

    uint64_t ctx = 0ULL;
    if (!read_ctx_ptr(membase, tls_off, &ctx)) {
        return;
    }
    if (!is_guest_ptr8(ctx + UE3_NDP_CTX_DCB_OFF)) {
        return;
    }
    uint64_t rt0 = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_COLOR_OFF);
    uint64_t ds  = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_DEPTH_OFF);
    uint64_t dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_DCB_OFF);

    if (!check_dcb_has_16b(membase, dcb, NULL)) {
        __atomic_fetch_add(&g_prod_skip_dcb, 1ULL, __ATOMIC_RELAXED);
        return;
    }

    uint32_t chosen = UE3_NDP_RING_SLOTS;
    uint32_t start = g_next_slot_hint & (UE3_NDP_RING_SLOTS - 1u);
    for (uint32_t i = 0u; i < UE3_NDP_RING_SLOTS; ++i) {
        uint32_t idx = (start + i) & (UE3_NDP_RING_SLOTS - 1u);
        uint32_t expected = UE3_NDP_STATE_FREE;
        if (__atomic_compare_exchange_n(&g_batches[idx].state, &expected,
                                        UE3_NDP_STATE_WRITING, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            chosen = idx;
            break;
        }
    }
    if (chosen >= UE3_NDP_RING_SLOTS) {
        /* T5047: recycle oldest READY slot without touching WRITING/CONSUMED. */
        for (uint32_t attempt = 0u; attempt < UE3_NDP_RING_SLOTS; ++attempt) {
            uint32_t best_idx = UE3_NDP_RING_SLOTS;
            uint32_t best_seq = 0u;
            for (uint32_t i = 0u; i < UE3_NDP_RING_SLOTS; ++i) {
                uint32_t st = __atomic_load_n(&g_batches[i].state, __ATOMIC_ACQUIRE);
                if (st == UE3_NDP_STATE_FREE) {
                    uint32_t exp_free = UE3_NDP_STATE_FREE;
                    if (__atomic_compare_exchange_n(&g_batches[i].state, &exp_free,
                                                    UE3_NDP_STATE_WRITING, 0,
                                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                        chosen = i;
                        break;
                    }
                } else if (st == UE3_NDP_STATE_READY) {
                    uint32_t s = g_batches[i].seq;
                    if (best_idx >= UE3_NDP_RING_SLOTS || (int32_t)(s - best_seq) < 0) {
                        best_idx = i;
                        best_seq = s;
                    }
                }
            }
            if (chosen < UE3_NDP_RING_SLOTS) {
                break;
            }
            if (best_idx >= UE3_NDP_RING_SLOTS) {
                break;
            }
            uint32_t exp_ready = UE3_NDP_STATE_READY;
            if (__atomic_compare_exchange_n(&g_batches[best_idx].state, &exp_ready,
                                            UE3_NDP_STATE_WRITING, 0,
                                            __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                chosen = best_idx;
                __atomic_fetch_add(&g_prod_recycled, 1ULL, __ATOMIC_RELAXED);
                break;
            }
        }
    }
    if (chosen >= UE3_NDP_RING_SLOTS) {
        __atomic_fetch_add(&g_prod_skip_dcb, 1ULL, __ATOMIC_RELAXED);
        return;
    }

    Ue3NativeDepthBatchC *b = &g_batches[chosen];
    if (!copy_and_check_mat4_u32(b->view_proj_u32, membase, guest_rdx + UE3_NDP_VIEWPROJ_OFF) ||
        !copy_and_check_vec3_u32(b->pre_view_translation, membase,
                                 guest_rdx + UE3_NDP_PRE_VIEW_TRANS_OFF)) {
        __atomic_store_n(&b->state, UE3_NDP_STATE_FREE, __ATOMIC_RELEASE);
        return;
    }

    uint32_t seq = g_next_seq++;
    if (seq == 0u) {
        seq = g_next_seq++;
    }
    b->seq = seq;
    b->count = 0u;
    b->esi = esi;
    b->rt0_ptr = rt0;
    b->ds_ptr = ds;
    b->dcb_ptr = dcb;

    g_next_slot_hint = (chosen + 1u) & (UE3_NDP_RING_SLOTS - 1u);
    g_active_slot = chosen;
    g_list0_expected = expected;
    g_list0_cursor = 0u;
    g_prepass_closed = 0u;
    g_in_prepass = 1u;
}

/* Returns 1 if captured (caller skips __real__fn_0x13781b0), 0 to run fallback. */
int ue3_native_depth_on_13781b0(uint64_t membase, uint64_t tls_off, uint64_t guest_rsi)
{
    if (g_in_prepass == 0u) {
        if (g_prepass_closed != 0u) {
            __atomic_fetch_add(&g_prod_rej_non_list0, 1ULL, __ATOMIC_RELAXED);
        }
        return 0;
    }

    /* Verify exact membership in List 0 (PositionOnlyDepthDrawList) in order.
     * As soon as a draw outside List 0 arrives (Lists 1-3 or dynamic/skeletal),
     * flush the List 0 batch + "UE3D" token BEFORE that draw runs so we never
     * capture non-List-0 geometry or inherit dynamic viewport/scissor/depth. */
    uint32_t match_idx = UE3_NDP_MAX_DRAWS;
    for (uint32_t i = g_list0_cursor; i < g_list0_expected; ++i) {
        if (g_list0_meshes[i] == guest_rsi) {
            match_idx = i;
            break;
        }
    }
    if (match_idx >= g_list0_expected) {
        ue3_native_depth_flush_batch(membase, tls_off);
        __atomic_fetch_add(&g_prod_rej_non_list0, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    g_list0_cursor = match_idx + 1u;

    Ue3NativeDepthBatchC *b = &g_batches[g_active_slot];
    if (b->count >= UE3_NDP_MAX_DRAWS) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    if (membase == 0ULL || !is_guest_ptr8(guest_rsi) ||
        guest_rsi > (UE3_NDP_GUEST_MAX - 0x100ULL)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t ctx = 0ULL;
    if (!read_ctx_ptr(membase, tls_off, &ctx) ||
        !is_guest_ptr8(ctx + UE3_NDP_CTX_VB0_OFF + 16ULL)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t vb0_addr   = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_VB0_OFF);
    uint32_t vb0_size   = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_VB0_OFF + 8ULL);
    uint32_t vb0_stride = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + UE3_NDP_CTX_VB0_OFF + 12ULL);
    if (!is_guest_ptr8(vb0_addr) || vb0_stride != 12u) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t p00 = *(const volatile uint64_t *)(uintptr_t)(membase + guest_rsi + 0x00ULL);
    if (!is_guest_ptr8(p00) || !is_guest_ptr8(p00 + 0x28ULL)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    uint64_t ib_rhi = *(const volatile uint64_t *)(uintptr_t)(membase + p00 + 0x28ULL);
    if (!is_guest_ptr8(ib_rhi) || !is_guest_ptr8(ib_rhi + 0x180ULL)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint32_t ib_fmt = *(const volatile uint32_t *)(uintptr_t)(membase + ib_rhi + 0x7cULL);
    int32_t ring_idx = *(const volatile int32_t *)(uintptr_t)(membase + ib_rhi + 0x5cULL);
    if (ib_fmt != 0u || ring_idx < 0 || ring_idx >= 2) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t slot_off = ib_rhi + 8ULL + (uint64_t)(uint32_t)ring_idx * 40ULL;
    if (!is_guest_ptr8(slot_off)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    uint64_t ib_addr = *(const volatile uint64_t *)(uintptr_t)(membase + slot_off);
    if (!is_guest_ptr8(ib_addr)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint32_t first_index = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd0ULL);
    uint32_t num_prims   = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd4ULL);
    uint32_t min_vtx     = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xd8ULL);
    uint32_t max_vtx     = *(const volatile uint32_t *)(uintptr_t)(membase + guest_rsi + 0xdcULL);

    if (num_prims == 0u || num_prims > 0x55555555u || min_vtx > max_vtx) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t vb_need = ((uint64_t)max_vtx + 1ULL) * 12ULL;
    if ((uint64_t)vb0_size < vb_need) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    Ue3NativeDepthDrawC *d = &b->draws[b->count];
    if (!copy_and_check_mat4_u32(d->local_to_world_u32, membase, guest_rsi + 0x50ULL)) {
        __atomic_fetch_add(&g_prod_draws_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    d->ib_guest_addr = ib_addr;
    d->vb0_guest_addr = vb0_addr;
    d->first_index = first_index;
    d->num_prims = num_prims;
    d->min_vtx = min_vtx;
    d->max_vtx = max_vtx;
    d->vb0_size = vb0_size;
    d->vb0_stride = vb0_stride;
    b->count += 1u;
    if (g_list0_cursor >= g_list0_expected) {
        ue3_native_depth_flush_batch(membase, tls_off);
    }
    return 1;
}

void ue3_native_depth_on_123ead0_exit(uint64_t membase, uint64_t tls_off)
{
    if (g_in_prepass != 0u) {
        ue3_native_depth_flush_batch(membase, tls_off);
    }
    g_prepass_closed = 0u;
}

/* CP consumer interface (called from vk_rasterizer.cpp). */
const Ue3NativeDepthBatchC *ue3_native_depth_acquire_batch(uint32_t batch_id, uint32_t seq)
{
    if (batch_id >= UE3_NDP_RING_SLOTS) {
        return NULL;
    }
    Ue3NativeDepthBatchC *b = &g_batches[batch_id];
    uint32_t expected = UE3_NDP_STATE_READY;
    if (!__atomic_compare_exchange_n(&b->state, &expected, UE3_NDP_STATE_CONSUMED, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        return NULL;
    }
    if (b->seq != seq) {
        /* Slot holds a newer READY batch (after recycling); restore READY. */
        __atomic_store_n(&b->state, UE3_NDP_STATE_READY, __ATOMIC_RELEASE);
        return NULL;
    }
    return b;
}

const uint32_t *ue3_native_depth_batch_pre_view_translation(const Ue3NativeDepthBatchC *b)
{
    return (b != NULL) ? b->pre_view_translation : NULL;
}

void ue3_native_depth_release_batch(uint32_t batch_id)
{
    if (batch_id >= UE3_NDP_RING_SLOTS) {
        return;
    }
    __atomic_store_n(&g_batches[batch_id].state, UE3_NDP_STATE_FREE, __ATOMIC_RELEASE);
}

void ue3_native_depth_get_prod_stats(uint64_t *out_draws_fb, uint64_t *out_skip_dcb,
                                     uint64_t *out_recycled)
{
    if (out_draws_fb != NULL) {
        *out_draws_fb = __atomic_load_n(&g_prod_draws_fb, __ATOMIC_RELAXED);
    }
    if (out_skip_dcb != NULL) {
        *out_skip_dcb = __atomic_load_n(&g_prod_skip_dcb, __ATOMIC_RELAXED);
    }
    if (out_recycled != NULL) {
        *out_recycled = __atomic_load_n(&g_prod_recycled, __ATOMIC_RELAXED);
    }
}

uint64_t ue3_native_depth_get_rej_non_list0(void)
{
    return __atomic_load_n(&g_prod_rej_non_list0, __ATOMIC_RELAXED);
}
