/*
 * L1 Native Pass DCB IT_NOP token producer (ME1_NATIVE_PASS_DCB_TOKEN).
 * Compiled with -mgeneral-regs-only: hook entrypoints make ZERO external calls
 * and avoid memcpy/memset so Thor SIMD/FP registers are untouched.
 */
#include <stdint.h>
#include <stdio.h>

#ifndef ME1_NATIVE_PASS_DCB_TOKEN
#define ME1_NATIVE_PASS_DCB_TOKEN 0
#endif

#ifndef ME1_NATIVE_PASS_TOKEN_EXEC_P2
#define ME1_NATIVE_PASS_TOKEN_EXEC_P2 0
#endif

#ifndef ME1_NATIVE_PASS_TOKEN_EXEC_P1
#define ME1_NATIVE_PASS_TOKEN_EXEC_P1 0
#endif

extern void __attribute__((weak)) lift_session_log_line(const char *line);

/* PM4 Type3 IT_NOP (opcode 0x10), count=2 (3 payload dwords, 4 dwords total). */
#define NPAS_PM4_NOP_HDR      0xC0021000u
#define NPAS_TOKEN_MAGIC      0x4E504153u /* 'NPAS' */
#define NPAS_FLAG_PING        1u
#define NPAS_FLAG_EXEC        2u
#define NPAS_LOG_INTERVAL     300ULL

/* OrbisRHI GfxContext offsets (same as orbis_rhi_b1_shadow.c). */
#define NPAS_ORBIS_GFX_CTX_OFF 0x2776db0ULL
#define NPAS_ORBIS_CTX_ADD     0x180ULL
#define NPAS_ORBIS_VB0_OFF     0x208a0ULL

/* Pass #2 multi-draw slice capture ring (pure-C, zero external calls). */
#define NPAS_P2_SLICE_SLOTS   64u
#define NPAS_P2_SLICE_MASK    (NPAS_P2_SLICE_SLOTS - 1u)
#define NPAS_P2_MAX_DRAWS     128u
#define NPAS_EXEC_SLICE_SLOTS 2048u
#define NPAS_EXEC_SLICE_MASK  (NPAS_EXEC_SLICE_SLOTS - 1u)
#define NPAS_P2_WIDTH         1920u
#define NPAS_P2_HEIGHT        1080u

/* OrbisRHI live render-target state offsets in ctx = *(tls_ptr - 8) (T4997). */
#define NPAS_CTX_DEPTH_RT_OFF 0x200a0ULL
#define NPAS_CTX_COLOR_RT0_OFF 0x200d8ULL

typedef struct NativePassP2DrawC {
    uint64_t pipeline_id;
    uint64_t vb0_id;
    uint32_t vb0_offset;
    uint32_t vb0_stride;
    uint64_t ib_id;
    uint32_t ib_offset;
    uint32_t index_type; /* 1 = UInt16, 2 = UInt32 */
    uint32_t index_count;
    uint32_t instance_count;
    uint32_t first_index;
    int32_t  vertex_offset;
    uint32_t first_instance;
} NativePassP2DrawC;

typedef struct NativePassP2SliceDescC {
    uint64_t pass_id;
    uint64_t ds_id;
    uint32_t width;
    uint32_t height;
    uint32_t clear_mask;
    uint32_t draw_count;
    const NativePassP2DrawC *draws;
} NativePassP2SliceDescC;

struct npas_p2_slice_slot {
    uint32_t slice_id;
    uint32_t ready;
    uint64_t pass_id;
    uint64_t ds_id;
    uint32_t width;
    uint32_t height;
    uint32_t draw_count;
    NativePassP2DrawC draws[NPAS_P2_MAX_DRAWS];
};

struct npas_exec_slice_slot {
    uint32_t slice_id;
    uint32_t ready;
    uint64_t pass_id;
    uint64_t ds_id;
    uint32_t width;
    uint32_t height;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    uint32_t has_color;
    uint64_t rt0_id;
#endif
    NativePassP2DrawC draw;
};

static struct npas_p2_slice_slot g_p2_slices[NPAS_P2_SLICE_SLOTS];
static struct npas_exec_slice_slot g_exec_slices[NPAS_EXEC_SLICE_SLOTS];

static uint32_t g_in_p2_span = 0u;
static uint32_t g_cur_slice_id = 0u;
static uint64_t g_cur_ds_id = 0ULL;
static uint32_t g_next_slice_id = 1u;
static uint64_t g_next_pass_id = 1ULL;

/* Last OrbisRHI draw wrapper (_fn_0x1636500) metadata for DrawIndex capture. */
static uint32_t g_last_idx_type = 0u; /* 1 = UInt16, 2 = UInt32, 0 = unknown */
static int32_t  g_last_min_vtx = 0;
static uint32_t g_last_prim_type = 0u;

static uint64_t g_subs = 0ULL;
static uint64_t g_b260_all = 0ULL;
static uint64_t g_p2_setrt = 0ULL;
static uint64_t g_p2_draws = 0ULL;
static uint64_t g_ctx_p2_draws = 0ULL;
static uint64_t g_tok_emit = 0ULL;
static uint64_t g_tok_cons = 0ULL;
static uint64_t g_tok_exec = 0ULL;
static uint64_t g_tok_bad = 0ULL;
#if !ME1_NATIVE_PASS_TOKEN_EXEC_P2
static uint64_t g_tok_skip = 0ULL;
#endif
static uint64_t g_cap_ok = 0ULL;
static uint64_t g_cap_rej = 0ULL;
static uint64_t g_sup_ok = 0ULL;
static uint64_t g_fb_pred = 0ULL;
static uint64_t g_fb_arg = 0ULL;
static uint64_t g_fb_dcb = 0ULL;
static uint64_t g_fb_slice = 0ULL;
static uint64_t g_exec_ok = 0ULL;
static uint64_t g_exec_fb = 0ULL;
static uint64_t g_p2_fb_pipe = 0ULL;
static uint64_t g_p2_fb_rt = 0ULL;
static uint64_t g_p2_fb_buf = 0ULL;
static uint64_t g_p2_fb_be = 0ULL;
static uint64_t g_fb_draw_ok = 0ULL;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
static uint64_t g_p1_sup_ok = 0ULL;
static uint64_t g_p1_exec_ok = 0ULL;
static uint64_t g_p1_exec_fb = 0ULL;
static uint64_t g_p1_fb_pipe = 0ULL;
static uint64_t g_p1_fb_rt = 0ULL;
static uint64_t g_p1_fb_buf = 0ULL;
static uint64_t g_p1_fb_be = 0ULL;
#endif

static inline int is_guest_ptr(uint64_t p)
{
    return p > 0x10000ULL && p < 0x10000000000ULL;
}

static inline uint32_t map_idx_fmt_to_type(uint32_t idx_fmt)
{
    if (idx_fmt == 0u || idx_fmt == 2u) {
        return 1u; /* IndexType::UInt16 */
    }
    if (idx_fmt == 1u || idx_fmt == 4u) {
        return 2u; /* IndexType::UInt32 */
    }
    return 0u;
}

#if !ME1_NATIVE_PASS_TOKEN_EXEC_P2
static void emit_token_to_dcb(uint64_t membase, uint64_t tls_off,
                              uint32_t slice_id, uint32_t flags)
{
    if (!membase || !is_guest_ptr(tls_off)) {
        __atomic_fetch_add(&g_tok_skip, 1ULL, __ATOMIC_RELAXED);
        return;
    }
    uint64_t tls_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + tls_off);
    if (!is_guest_ptr(tls_ptr) || tls_ptr < 8ULL) {
        __atomic_fetch_add(&g_tok_skip, 1ULL, __ATOMIC_RELAXED);
        return;
    }
    uint64_t ctx = *(const volatile uint64_t *)(uintptr_t)(membase + (tls_ptr - 8ULL));
    if (!is_guest_ptr(ctx)) {
        __atomic_fetch_add(&g_tok_skip, 1ULL, __ATOMIC_RELAXED);
        return;
    }
    uint64_t dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + 0x209e8ULL);
    if (!is_guest_ptr(dcb)) {
        __atomic_fetch_add(&g_tok_skip, 1ULL, __ATOMIC_RELAXED);
        return;
    }

    /* Gnmx DCB layout: +0x00 = m_beginptr, +0x08 = m_endptr, +0x10 = m_cmdptr. */
    uint64_t begin_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ULL);
    uint64_t end_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x08ULL);
    uint64_t cmd_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL);

    if (!is_guest_ptr(begin_ptr) || !is_guest_ptr(end_ptr) || !is_guest_ptr(cmd_ptr) ||
        cmd_ptr < begin_ptr || cmd_ptr > end_ptr ||
        (cmd_ptr & 3ULL) != 0ULL || (end_ptr - cmd_ptr) < 16ULL) {
        __atomic_fetch_add(&g_tok_skip, 1ULL, __ATOMIC_RELAXED);
        return;
    }

    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
    dst[0] = NPAS_PM4_NOP_HDR;
    dst[1] = NPAS_TOKEN_MAGIC;
    dst[2] = slice_id;
    dst[3] = flags;
    *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 16ULL;

    __atomic_fetch_add(&g_tok_emit, 1ULL, __ATOMIC_RELAXED);
}
#endif

#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
static inline int check_ctx_p1_or_p2_active(uint64_t membase, uint64_t tls_off,
                                            uint64_t *out_rt0_id,
                                            uint64_t *out_ds_id)
{
    if (!membase || !is_guest_ptr(tls_off)) {
        return 0;
    }
    uint64_t tls_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + tls_off);
    if (!is_guest_ptr(tls_ptr) || tls_ptr < 8ULL) {
        return 0;
    }
    uint64_t ctx = *(const volatile uint64_t *)(uintptr_t)(membase + (tls_ptr - 8ULL));
    if (!is_guest_ptr(ctx)) {
        return 0;
    }
    uint64_t color_rt0 = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + NPAS_CTX_COLOR_RT0_OFF);
    uint64_t depth_rt  = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + NPAS_CTX_DEPTH_RT_OFF);
    if (color_rt0 == 0ULL && depth_rt != 0ULL) {
        if (out_rt0_id) {
            *out_rt0_id = 0ULL;
        }
        if (out_ds_id) {
            *out_ds_id = depth_rt;
        }
        return 2;
    }
    if (color_rt0 != 0ULL && depth_rt != 0ULL &&
        is_guest_ptr(color_rt0) && is_guest_ptr(depth_rt)) {
        if (out_rt0_id) {
            *out_rt0_id = color_rt0;
        }
        if (out_ds_id) {
            *out_ds_id = depth_rt;
        }
        return 1;
    }
    return 0;
}
#else
static inline int check_ctx_p2_active(uint64_t membase, uint64_t tls_off,
                                      uint64_t *out_ds_id)
{
    if (!membase || !is_guest_ptr(tls_off)) {
        return 0;
    }
    uint64_t tls_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + tls_off);
    if (!is_guest_ptr(tls_ptr) || tls_ptr < 8ULL) {
        return 0;
    }
    uint64_t ctx = *(const volatile uint64_t *)(uintptr_t)(membase + (tls_ptr - 8ULL));
    if (!is_guest_ptr(ctx)) {
        return 0;
    }
    uint64_t color_rt0 = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + NPAS_CTX_COLOR_RT0_OFF);
    uint64_t depth_rt  = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + NPAS_CTX_DEPTH_RT_OFF);
    if (color_rt0 == 0ULL && depth_rt != 0ULL) {
        if (out_ds_id) {
            *out_ds_id = depth_rt;
        }
        return 1;
    }
    return 0;
}
#endif

static void finish_open_p2_span(uint64_t membase, uint64_t tls_off)
{
    (void)membase;
    (void)tls_off;
    if (__atomic_load_n(&g_in_p2_span, __ATOMIC_ACQUIRE) == 0u) {
        return;
    }
    __atomic_store_n(&g_in_p2_span, 0u, __ATOMIC_RELEASE);
    uint32_t sid = g_cur_slice_id;
    g_cur_slice_id = 0u;
    g_cur_ds_id = 0ULL;
    if (sid == 0u) {
        return;
    }
    struct npas_p2_slice_slot *slot = &g_p2_slices[sid & NPAS_P2_SLICE_MASK];
    if (slot->slice_id == sid && slot->draw_count > 0u) {
        __atomic_store_n(&slot->ready, 1u, __ATOMIC_RELEASE);
    }
}

/* Pure-GPR hooks called from native_pass_token_prod.S (0 external calls). */
void me1_native_pass_token_on_ab30(uint64_t membase, uint64_t tls_off,
                                   uint64_t rdi, uint64_t rsi)
{
    (void)rdi;
    (void)rsi;
    finish_open_p2_span(membase, tls_off);
}

void me1_native_pass_token_on_b260(uint64_t membase, uint64_t tls_off,
                                   uint64_t rt0, uint64_t ds)
{
    __atomic_fetch_add(&g_b260_all, 1ULL, __ATOMIC_RELAXED);
    finish_open_p2_span(membase, tls_off);
    if (rt0 == 0ULL && ds != 0ULL) {
        __atomic_fetch_add(&g_p2_setrt, 1ULL, __ATOMIC_RELAXED);
        uint32_t sid = __atomic_fetch_add(&g_next_slice_id, 1u, __ATOMIC_RELAXED);
        if (sid == 0u) {
            sid = __atomic_fetch_add(&g_next_slice_id, 1u, __ATOMIC_RELAXED);
        }
        struct npas_p2_slice_slot *slot = &g_p2_slices[sid & NPAS_P2_SLICE_MASK];
        __atomic_store_n(&slot->ready, 0u, __ATOMIC_RELEASE);
        slot->slice_id = sid;
        slot->pass_id = __atomic_fetch_add(&g_next_pass_id, 1ULL, __ATOMIC_RELAXED);
        slot->ds_id = ds;
        slot->width = NPAS_P2_WIDTH;
        slot->height = NPAS_P2_HEIGHT;
        slot->draw_count = 0u;
        g_cur_slice_id = sid;
        g_cur_ds_id = ds;
        __atomic_store_n(&g_in_p2_span, 1u, __ATOMIC_RELEASE);
#if !ME1_NATIVE_PASS_TOKEN_EXEC_P2
        emit_token_to_dcb(membase, tls_off, sid, NPAS_FLAG_PING);
#endif
    }
}

void me1_native_pass_token_on_6500(uint64_t membase, uint64_t rhi_this,
                                   uint32_t prim_type, uint32_t min_vtx,
                                   uint32_t start_idx)
{
    (void)start_idx;
    g_last_prim_type = prim_type;
    g_last_min_vtx = (int32_t)min_vtx;
    if (membase != 0ULL && is_guest_ptr(rhi_this)) {
        uint32_t idx_fmt = *(const volatile uint32_t *)(uintptr_t)(membase + rhi_this + 0x7cULL);
        g_last_idx_type = map_idx_fmt_to_type(idx_fmt);
    } else {
        g_last_idx_type = 0u;
    }
}

uint32_t me1_native_pass_token_on_draw_idx(uint64_t membase, uint64_t dcb,
                                           uint32_t index_count, uint64_t index_addr,
                                           uint32_t draw_mod, uint64_t tls_off)
{
    (void)draw_mod;
    const uint32_t in_span = __atomic_load_n(&g_in_p2_span, __ATOMIC_ACQUIRE);
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    uint64_t ctx_rt0 = 0ULL;
    uint64_t ctx_ds = 0ULL;
    const int ctx_mode = check_ctx_p1_or_p2_active(membase, tls_off, &ctx_rt0, &ctx_ds);
    const int ctx_p1 = (ctx_mode == 1);
    const int ctx_p2 = (ctx_mode == 2);
    if (ctx_p2) {
        __atomic_fetch_add(&g_ctx_p2_draws, 1ULL, __ATOMIC_RELAXED);
    }
    if (in_span == 0u && !ctx_p2 && !ctx_p1) {
        return 0u;
    }
    if (!ctx_p1) {
        __atomic_fetch_add(&g_p2_draws, 1ULL, __ATOMIC_RELAXED);
    }
#else
    uint64_t ctx_ds = 0ULL;
    const int ctx_p2 = check_ctx_p2_active(membase, tls_off, &ctx_ds);
    if (ctx_p2) {
        __atomic_fetch_add(&g_ctx_p2_draws, 1ULL, __ATOMIC_RELAXED);
    }
    if (in_span == 0u && !ctx_p2) {
        return 0u;
    }
    __atomic_fetch_add(&g_p2_draws, 1ULL, __ATOMIC_RELAXED);
#endif

#if ME1_NATIVE_PASS_TOKEN_EXEC_P2
    /* Check DCB predication bit (+0x28 bit 0); fallback cleanly if predicated. */
    if (membase != 0ULL && is_guest_ptr(dcb)) {
        uint32_t pred = *(const volatile uint32_t *)(uintptr_t)(membase + dcb + 0x28ULL);
        if ((pred & 1u) != 0u) {
            __atomic_fetch_add(&g_fb_pred, 1ULL, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
            return 0u;
        }
    }

    const uint32_t idx_type = g_last_idx_type;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    const uint32_t has_color = ctx_p1 ? 1u : 0u;
    const uint64_t rt0_id = ctx_p1 ? ctx_rt0 : 0ULL;
    const uint64_t ds_id = (ctx_p1 || ctx_p2) ? ctx_ds : g_cur_ds_id;
#else
    const uint64_t ds_id = (ctx_p2 && ctx_ds != 0ULL) ? ctx_ds : g_cur_ds_id;
#endif
    if (membase == 0ULL || index_count == 0u || !is_guest_ptr(index_addr) ||
        (idx_type != 1u && idx_type != 2u) || ds_id == 0ULL) {
        __atomic_fetch_add(&g_fb_arg, 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    if (!is_guest_ptr(dcb)) {
        __atomic_fetch_add(&g_fb_dcb, 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    /* Gnmx DCB layout: +0x00 = m_beginptr, +0x08 = m_endptr, +0x10 = m_cmdptr. */
    uint64_t begin_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ULL);
    uint64_t end_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x08ULL);
    uint64_t cmd_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL);
    if (!is_guest_ptr(begin_ptr) || !is_guest_ptr(end_ptr) || !is_guest_ptr(cmd_ptr) ||
        cmd_ptr < begin_ptr || cmd_ptr > end_ptr ||
        (cmd_ptr & 3ULL) != 0ULL || (end_ptr - cmd_ptr) < 16ULL) {
        __atomic_fetch_add(&g_fb_dcb, 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    uint32_t sid = __atomic_fetch_add(&g_next_slice_id, 1u, __ATOMIC_RELAXED);
    if (sid == 0u) {
        sid = __atomic_fetch_add(&g_next_slice_id, 1u, __ATOMIC_RELAXED);
    }
    if (sid == 0u) {
        __atomic_fetch_add(&g_fb_slice, 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    uint64_t vb0_addr = 0ULL;
    uint32_t vb0_stride = 0u;
    uint64_t gfx = *(const volatile uint64_t *)(uintptr_t)(membase + NPAS_ORBIS_GFX_CTX_OFF);
    if (is_guest_ptr(gfx)) {
        uint64_t ctx = gfx + NPAS_ORBIS_CTX_ADD;
        vb0_addr = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + NPAS_ORBIS_VB0_OFF);
        vb0_stride = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + NPAS_ORBIS_VB0_OFF + 12ULL);
    }

    struct npas_exec_slice_slot *eslot = &g_exec_slices[sid & NPAS_EXEC_SLICE_MASK];
    __atomic_store_n(&eslot->ready, 0u, __ATOMIC_RELEASE);
    eslot->slice_id = sid;
    eslot->pass_id = __atomic_fetch_add(&g_next_pass_id, 1ULL, __ATOMIC_RELAXED);
    eslot->ds_id = ds_id;
    eslot->width = NPAS_P2_WIDTH;
    eslot->height = NPAS_P2_HEIGHT;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    eslot->has_color = has_color;
    eslot->rt0_id = rt0_id;
#endif
    eslot->draw.pipeline_id = 0ULL;
    eslot->draw.vb0_id = vb0_addr;
    eslot->draw.vb0_offset = 0u;
    eslot->draw.vb0_stride = vb0_stride;
    eslot->draw.ib_id = index_addr;
    eslot->draw.ib_offset = 0u;
    eslot->draw.index_type = idx_type;
    eslot->draw.index_count = index_count;
    eslot->draw.instance_count = 1u;
    eslot->draw.first_index = 0u;
    eslot->draw.vertex_offset = g_last_min_vtx;
    eslot->draw.first_instance = 0u;
    __atomic_store_n(&eslot->ready, 1u, __ATOMIC_RELEASE);

    /* Emit 4-dword IT_NOP kTokenFlagExec directly into DCB and suppress PM4 DrawIndex. */
    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
    dst[0] = NPAS_PM4_NOP_HDR;
    dst[1] = NPAS_TOKEN_MAGIC;
    dst[2] = sid;
    dst[3] = NPAS_FLAG_EXEC;
    *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 16ULL;

    __atomic_fetch_add(&g_tok_emit, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_cap_ok, 1ULL, __ATOMIC_RELAXED);
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    if (has_color != 0u) {
        __atomic_fetch_add(&g_p1_sup_ok, 1ULL, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&g_sup_ok, 1ULL, __ATOMIC_RELAXED);
    }
#else
    __atomic_fetch_add(&g_sup_ok, 1ULL, __ATOMIC_RELAXED);
#endif
    return 1u;
#else
    if (in_span == 0u) {
        return 0u;
    }
    uint32_t sid = g_cur_slice_id;
    uint32_t idx_type = g_last_idx_type;
    if (sid == 0u || index_count == 0u || !is_guest_ptr(index_addr) ||
        (idx_type != 1u && idx_type != 2u)) {
        __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    /* Check DCB predication bit (+0x28 bit 0); reject predicated draws cleanly. */
    if (membase != 0ULL && is_guest_ptr(dcb)) {
        uint32_t pred = *(const volatile uint32_t *)(uintptr_t)(membase + dcb + 0x28ULL);
        if ((pred & 1u) != 0u) {
            __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
            return 0u;
        }
    }

    struct npas_p2_slice_slot *slot = &g_p2_slices[sid & NPAS_P2_SLICE_MASK];
    if (slot->slice_id != sid || slot->draw_count >= NPAS_P2_MAX_DRAWS) {
        __atomic_fetch_add(&g_cap_rej, 1ULL, __ATOMIC_RELAXED);
        return 0u;
    }

    uint64_t vb0_addr = 0ULL;
    uint32_t vb0_stride = 0u;
    if (membase != 0ULL) {
        uint64_t gfx = *(const volatile uint64_t *)(uintptr_t)(membase + NPAS_ORBIS_GFX_CTX_OFF);
        if (is_guest_ptr(gfx)) {
            uint64_t ctx = gfx + NPAS_ORBIS_CTX_ADD;
            vb0_addr = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + NPAS_ORBIS_VB0_OFF);
            vb0_stride = *(const volatile uint32_t *)(uintptr_t)(membase + ctx + NPAS_ORBIS_VB0_OFF + 12ULL);
        }
    }

    NativePassP2DrawC *dst = &slot->draws[slot->draw_count++];
    dst->pipeline_id = 0ULL;
    dst->vb0_id = vb0_addr;
    dst->vb0_offset = 0u;
    dst->vb0_stride = vb0_stride;
    dst->ib_id = index_addr;
    dst->ib_offset = 0u;
    dst->index_type = idx_type;
    dst->index_count = index_count;
    dst->instance_count = 1u;
    dst->first_index = 0u;
    dst->vertex_offset = g_last_min_vtx;
    dst->first_instance = 0u;

    __atomic_fetch_add(&g_cap_ok, 1ULL, __ATOMIC_RELAXED);
    return 0u;
#endif
}

/* CP-thread reader: fetches a finalized Pass #2 slice descriptor by slice_id. */
int me1_native_pass_token_fetch_p2_slice(uint32_t slice_id,
                                         NativePassP2SliceDescC *out_desc)
{
    if (slice_id == 0u || !out_desc) {
        return 0;
    }
    const struct npas_exec_slice_slot *eslot = &g_exec_slices[slice_id & NPAS_EXEC_SLICE_MASK];
    if (__atomic_load_n(&eslot->ready, __ATOMIC_ACQUIRE) != 0u &&
        eslot->slice_id == slice_id) {
        out_desc->pass_id = eslot->pass_id;
        out_desc->ds_id = eslot->ds_id;
        out_desc->width = eslot->width;
        out_desc->height = eslot->height;
        out_desc->clear_mask = 0u;
        out_desc->draw_count = 1u;
        out_desc->draws = &eslot->draw;
        return 1;
    }
    const struct npas_p2_slice_slot *slot = &g_p2_slices[slice_id & NPAS_P2_SLICE_MASK];
    if (__atomic_load_n(&slot->ready, __ATOMIC_ACQUIRE) == 0u ||
        slot->slice_id != slice_id || slot->draw_count == 0u) {
        return 0;
    }
    out_desc->pass_id = slot->pass_id;
    out_desc->ds_id = slot->ds_id;
    out_desc->width = slot->width;
    out_desc->height = slot->height;
    out_desc->clear_mask = 0u;
    out_desc->draw_count = slot->draw_count;
    out_desc->draws = slot->draws;
    return 1;
}

#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
int me1_native_pass_token_fetch_exec_slice(uint32_t slice_id,
                                           NativePassP2SliceDescC *out_desc,
                                           uint32_t *out_has_color,
                                           uint64_t *out_rt0_id)
{
    if (slice_id == 0u || !out_desc) {
        return 0;
    }
    const struct npas_exec_slice_slot *eslot = &g_exec_slices[slice_id & NPAS_EXEC_SLICE_MASK];
    if (__atomic_load_n(&eslot->ready, __ATOMIC_ACQUIRE) != 0u &&
        eslot->slice_id == slice_id) {
        out_desc->pass_id = eslot->pass_id;
        out_desc->ds_id = eslot->ds_id;
        out_desc->width = eslot->width;
        out_desc->height = eslot->height;
        out_desc->clear_mask = 0u;
        out_desc->draw_count = 1u;
        out_desc->draws = &eslot->draw;
        if (out_has_color) {
            *out_has_color = eslot->has_color;
        }
        if (out_rt0_id) {
            *out_rt0_id = eslot->rt0_id;
        }
        return 1;
    }
    if (out_has_color) {
        *out_has_color = 0u;
    }
    if (out_rt0_id) {
        *out_rt0_id = 0ULL;
    }
    return me1_native_pass_token_fetch_p2_slice(slice_id, out_desc);
}

void me1_native_pass_token_on_cp_p1_exec(void)
{
    __atomic_fetch_add(&g_tok_cons, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_tok_exec, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_p1_exec_ok, 1ULL, __ATOMIC_RELAXED);
}

void me1_native_pass_token_on_cp_p1_exec_fb(uint32_t reason)
{
    __atomic_fetch_add(&g_tok_bad, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_p1_exec_fb, 1ULL, __ATOMIC_RELAXED);
    if (reason == 1u) {
        __atomic_fetch_add(&g_p1_fb_pipe, 1ULL, __ATOMIC_RELAXED);
    } else if (reason == 2u) {
        __atomic_fetch_add(&g_p1_fb_rt, 1ULL, __ATOMIC_RELAXED);
    } else if (reason == 3u) {
        __atomic_fetch_add(&g_p1_fb_buf, 1ULL, __ATOMIC_RELAXED);
    } else if (reason == 4u) {
        __atomic_fetch_add(&g_p1_fb_be, 1ULL, __ATOMIC_RELAXED);
    }
}
#endif

/* Consumer callbacks called from CP thread (vk_rasterizer.cpp). */
void me1_native_pass_token_on_cp_ping(void)
{
    __atomic_fetch_add(&g_tok_cons, 1ULL, __ATOMIC_RELAXED);
}

void me1_native_pass_token_on_cp_exec(void)
{
    __atomic_fetch_add(&g_tok_cons, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_tok_exec, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_exec_ok, 1ULL, __ATOMIC_RELAXED);
}

void me1_native_pass_token_on_cp_exec_fb(void)
{
    __atomic_fetch_add(&g_tok_bad, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_exec_fb, 1ULL, __ATOMIC_RELAXED);
}

void me1_native_pass_token_on_cp_exec_fb_reason(uint32_t reason)
{
    __atomic_fetch_add(&g_tok_bad, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_exec_fb, 1ULL, __ATOMIC_RELAXED);
    if (reason == 1u) {
        __atomic_fetch_add(&g_p2_fb_pipe, 1ULL, __ATOMIC_RELAXED);
    } else if (reason == 2u) {
        __atomic_fetch_add(&g_p2_fb_rt, 1ULL, __ATOMIC_RELAXED);
    } else if (reason == 3u) {
        __atomic_fetch_add(&g_p2_fb_buf, 1ULL, __ATOMIC_RELAXED);
    } else if (reason == 4u) {
        __atomic_fetch_add(&g_p2_fb_be, 1ULL, __ATOMIC_RELAXED);
    }
}

void me1_native_pass_token_on_cp_fb_draw(uint32_t count)
{
    if (count > 0u) {
        __atomic_fetch_add(&g_fb_draw_ok, (uint64_t)count, __ATOMIC_RELAXED);
    }
}

void me1_native_pass_token_on_cp_bad(void)
{
    __atomic_fetch_add(&g_tok_bad, 1ULL, __ATOMIC_RELAXED);
}

/* Periodic telemetry called from lift_videocore_bridge.c on submit. */
void me1_native_pass_token_on_submit(void)
{
    uint64_t subs = __atomic_fetch_add(&g_subs, 1ULL, __ATOMIC_RELAXED) + 1ULL;
    if ((subs % NPAS_LOG_INTERVAL) != 0ULL) {
        return;
    }
    if (!lift_session_log_line) {
        return;
    }
    char buf[896];
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    snprintf(buf, sizeof(buf),
             "[NATIVE_PASS_TOKEN] subs=%llu b260_all=%llu p2_setrt=%llu p2_draws=%llu ctx_p2_draws=%llu tok_emit=%llu tok_cons=%llu tok_exec=%llu tok_bad=%llu cap_ok=%llu cap_rej=%llu sup_ok=%llu fb_pred=%llu fb_arg=%llu fb_dcb=%llu fb_slice=%llu exec_ok=%llu exec_fb=%llu p2_fb_pipe=%llu p2_fb_rt=%llu p2_fb_buf=%llu p2_fb_be=%llu fb_draw_ok=%llu p1_sup_ok=%llu p1_exec_ok=%llu p1_exec_fb=%llu p1_fb_pipe=%llu p1_fb_rt=%llu p1_fb_buf=%llu p1_fb_be=%llu",
             (unsigned long long)subs,
             (unsigned long long)__atomic_load_n(&g_b260_all, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_setrt, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_draws, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_ctx_p2_draws, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_emit, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_cons, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_exec, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_bad, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_cap_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_cap_rej, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_sup_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_pred, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_arg, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_dcb, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_slice, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_exec_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_exec_fb, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_pipe, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_rt, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_buf, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_be, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_draw_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_sup_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_exec_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_exec_fb, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_fb_pipe, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_fb_rt, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_fb_buf, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p1_fb_be, __ATOMIC_RELAXED));
#else
    snprintf(buf, sizeof(buf),
             "[NATIVE_PASS_TOKEN] subs=%llu b260_all=%llu p2_setrt=%llu p2_draws=%llu ctx_p2_draws=%llu tok_emit=%llu tok_cons=%llu tok_exec=%llu tok_bad=%llu cap_ok=%llu cap_rej=%llu sup_ok=%llu fb_pred=%llu fb_arg=%llu fb_dcb=%llu fb_slice=%llu exec_ok=%llu exec_fb=%llu p2_fb_pipe=%llu p2_fb_rt=%llu p2_fb_buf=%llu p2_fb_be=%llu fb_draw_ok=%llu",
             (unsigned long long)subs,
             (unsigned long long)__atomic_load_n(&g_b260_all, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_setrt, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_draws, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_ctx_p2_draws, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_emit, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_cons, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_exec, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_tok_bad, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_cap_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_cap_rej, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_sup_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_pred, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_arg, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_dcb, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_slice, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_exec_ok, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_exec_fb, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_pipe, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_rt, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_buf, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_p2_fb_be, __ATOMIC_RELAXED),
             (unsigned long long)__atomic_load_n(&g_fb_draw_ok, __ATOMIC_RELAXED));
#endif
    lift_session_log_line(buf);
}
