/*
 * Stage 2 UE3 Native Occlusion Batcher pure-GPR producer (UE3_NATIVE_OCCL Option A).
 *
 * Wraps _fn_0x12285f0 (FOcclusionQueryBatcher::Flush()).
 * Compiled with -mgeneral-regs-only, -fno-builtin-memset, -fno-builtin-memcpy,
 * -fno-tree-loop-distribute-patterns:
 *   - Zero external calls on hot paths.
 *   - Zero FP/NEON instructions (box floats copied as uint32_t bit patterns).
 *   - Lock-free atomic state transitions (FREE -> WRITING -> READY -> CONSUMED -> FREE)
 *     between game producer thread (t21) and CP Vulkan consumer thread (t22).
 */
#include <stddef.h>
#include <stdint.h>

#define UE3_NOCCL_RING_SLOTS    16u
#define UE3_NOCCL_MAX_QUERIES   256u
#define UE3_NOCCL_MAX_BOXES     512u
#define UE3_NOCCL_MAX_PER_BATCH 10u

/* Batch slot atomic states. */
#define UE3_NOCCL_STATE_FREE     0u
#define UE3_NOCCL_STATE_WRITING  1u
#define UE3_NOCCL_STATE_READY    2u
#define UE3_NOCCL_STATE_CONSUMED 3u

/* PM4 Type3 IT_NOP (opcode 0x10), count=2 (3 payload dwords, 16 bytes total). */
#define UE3_NOCCL_PM4_NOP_HDR   0xC0021000u
#define UE3_NOCCL_TOKEN_MAGIC   0x5545334Fu /* "UE3O" */

/* Guest address space bound (40-bit PS4 virtual address space). */
#define UE3_NOCCL_GUEST_MIN     0x10000ULL
#define UE3_NOCCL_GUEST_MAX     0x10000000000ULL

/* OrbisRHI live state offsets in ctx = *(tls_ptr - 8). */
#define UE3_NOCCL_CTX_DCB_OFF   0x209e8ULL

typedef struct Ue3NativeOcclBoxC {
    uint32_t origin_u32[3];
    uint32_t extent_u32[3];
} Ue3NativeOcclBoxC;

typedef struct Ue3NativeOcclBatchC {
    volatile uint32_t state;
    uint32_t seq;
    uint32_t num_queries;
    uint32_t num_boxes;
    uint32_t max_batched_prims;
    uint32_t _pad0;
    uint64_t query_host_addrs[UE3_NOCCL_MAX_QUERIES];
    Ue3NativeOcclBoxC boxes[UE3_NOCCL_MAX_BOXES];
} Ue3NativeOcclBatchC;

_Static_assert(sizeof(Ue3NativeOcclBoxC) == 24u, "Ue3NativeOcclBoxC size mismatch");

static Ue3NativeOcclBatchC g_occl_batches[UE3_NOCCL_RING_SLOTS];
static uint32_t g_next_slot_hint = 0u;
static uint32_t g_next_seq = 1u;

static uint64_t g_prod_batches_ok = 0ULL;
static uint64_t g_prod_queries_ok = 0ULL;
static uint64_t g_prod_boxes_ok = 0ULL;
static uint64_t g_prod_fb = 0ULL;
static uint32_t g_prod_fb_mask = 0u; /* bit0:bad_b bit1:nq bit2:nb bit3:mp bit4:arr bit5:ctx bit6:dcb bit7:qptr bit8:ring */

static inline int is_guest_ptr(uint64_t p)
{
    return p > UE3_NOCCL_GUEST_MIN && p < UE3_NOCCL_GUEST_MAX;
}

static inline int is_guest_ptr4(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 3ULL) == 0ULL);
}

static inline int is_guest_ptr8(uint64_t p)
{
    return is_guest_ptr(p) && ((p & 7ULL) == 0ULL);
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

static inline int check_dcb_has_space(uint64_t membase, uint64_t dcb, uint64_t need_bytes,
                                      uint64_t *out_cmd_ptr)
{
    if (!is_guest_ptr8(dcb) || !is_guest_ptr8(dcb + 0x10ULL)) {
        return 0;
    }
    uint64_t begin_ptr = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x00ULL);
    uint64_t end_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x08ULL);
    uint64_t cmd_ptr   = *(const volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL);
    if (!is_guest_ptr(begin_ptr) || !is_guest_ptr(end_ptr) || !is_guest_ptr4(cmd_ptr) ||
        cmd_ptr < begin_ptr || cmd_ptr > end_ptr || (end_ptr - cmd_ptr) < need_bytes) {
        return 0;
    }
    if (out_cmd_ptr != NULL) {
        *out_cmd_ptr = cmd_ptr;
    }
    return 1;
}

/*
 * Returns 1 if batch was captured and "UE3O" IT_NOP emitted (caller runs asm
 * refcount release + Empty(4) + setDbCountControl(dcb, 0, 0) and skips real).
 * Returns 0 to fall back cleanly to __real__fn_0x12285f0.
 */
int ue3_native_occl_on_12285f0(uint64_t membase, uint64_t tls_off,
                               uint64_t batcher, uint64_t *out_dcb)
{
    if (out_dcb != NULL) {
        *out_dcb = 0ULL;
    }
    if (membase == 0ULL || !is_guest_ptr8(batcher) ||
        !is_guest_ptr8(batcher + 0x28ULL)) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 0, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    int32_t num_queries = *(const volatile int32_t *)(uintptr_t)(membase + batcher + 0x08ULL);
    if (num_queries <= 0) {
        /* Nothing to flush; let real handle the immediate empty exit cleanly. */
        return 0;
    }

    uint64_t queries_data = *(const volatile uint64_t *)(uintptr_t)(membase + batcher + 0x00ULL);
    uint64_t prims_data   = *(const volatile uint64_t *)(uintptr_t)(membase + batcher + 0x10ULL);
    int32_t  num_boxes    = *(const volatile int32_t  *)(uintptr_t)(membase + batcher + 0x18ULL);
    int32_t  max_prims    = *(const volatile int32_t  *)(uintptr_t)(membase + batcher + 0x28ULL);

    /* CurrentBatchOcclusionQuery (+0x20) is normally the last query in BatchOcclusionQueries
     * whenever ArrayNum > 0; our asm cleanup clears it to nullptr unconditionally. */
    if (num_queries > (int32_t)UE3_NOCCL_MAX_QUERIES) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    if (num_boxes <= 0 || num_boxes > (int32_t)UE3_NOCCL_MAX_BOXES) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 2, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    if (max_prims <= 0 || max_prims > (int32_t)UE3_NOCCL_MAX_PER_BATCH) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 3, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    if (!is_guest_ptr8(queries_data) || !is_guest_ptr4(prims_data)) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 4, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t ctx = 0ULL;
    if (!read_ctx_ptr(membase, tls_off, &ctx) ||
        !is_guest_ptr8(ctx + UE3_NOCCL_CTX_DCB_OFF)) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 5, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }
    uint64_t dcb = *(const volatile uint64_t *)(uintptr_t)(membase + ctx + UE3_NOCCL_CTX_DCB_OFF);
    uint64_t cmd_ptr = 0ULL;
    /* Reserve 64 B margin so both IT_NOP "UE3O" (16 B) and setDbCountControl(0,0) fit. */
    if (!check_dcb_has_space(membase, dcb, 64ULL, &cmd_ptr)) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 6, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    /* Validate all query pointers before acquiring a ring slot. */
    const uint32_t nq = (uint32_t)num_queries;
    const uint32_t nb = (uint32_t)num_boxes;
    const volatile uint64_t *qptrs =
        (const volatile uint64_t *)(uintptr_t)(membase + queries_data);
    for (uint32_t i = 0u; i < nq; ++i) {
        uint64_t q = qptrs[i];
        if (!is_guest_ptr8(q) || !is_guest_ptr8(q + 0x110ULL)) {
            __atomic_fetch_or(&g_prod_fb_mask, 1u << 7, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
            return 0;
        }
    }

    uint32_t chosen = UE3_NOCCL_RING_SLOTS;
    uint32_t start = g_next_slot_hint & (UE3_NOCCL_RING_SLOTS - 1u);
    for (uint32_t i = 0u; i < UE3_NOCCL_RING_SLOTS; ++i) {
        uint32_t idx = (start + i) & (UE3_NOCCL_RING_SLOTS - 1u);
        uint32_t expected = UE3_NOCCL_STATE_FREE;
        if (__atomic_compare_exchange_n(&g_occl_batches[idx].state, &expected,
                                        UE3_NOCCL_STATE_WRITING, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            chosen = idx;
            break;
        }
    }
    if (chosen >= UE3_NOCCL_RING_SLOTS) {
        __atomic_fetch_or(&g_prod_fb_mask, 1u << 8, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_prod_fb, 1ULL, __ATOMIC_RELAXED);
        return 0;
    }

    Ue3NativeOcclBatchC *b = &g_occl_batches[chosen];
    uint32_t seq = g_next_seq++;
    if (seq == 0u) {
        seq = g_next_seq++;
    }
    b->seq = seq;
    b->num_queries = nq;
    b->num_boxes = nb;
    b->max_batched_prims = (uint32_t)max_prims;

    /* Copy host query result addresses (Query + 0x10) and zero 256 B without TSO stlr fences. */
    for (uint32_t i = 0u; i < nq; ++i) {
        uint64_t q = qptrs[i];
        uint64_t res_guest = q + 0x10ULL;
        b->query_host_addrs[i] = membase + res_guest;
        uint64_t *z = (uint64_t *)(uintptr_t)(membase + res_guest);
        for (uint32_t w = 0u; w < 32u; ++w) {
            z[w] = 0ULL;
        }
    }

    /* Copy FPrimitive[0..nb-1] (24 B/box) as raw uint32_t words (no FP/NEON). */
    const volatile uint32_t *psrc =
        (const volatile uint32_t *)(uintptr_t)(membase + prims_data);
    for (uint32_t i = 0u; i < nb; ++i) {
        const uint32_t base = i * 6u;
        b->boxes[i].origin_u32[0] = psrc[base + 0u];
        b->boxes[i].origin_u32[1] = psrc[base + 1u];
        b->boxes[i].origin_u32[2] = psrc[base + 2u];
        b->boxes[i].extent_u32[0] = psrc[base + 3u];
        b->boxes[i].extent_u32[1] = psrc[base + 4u];
        b->boxes[i].extent_u32[2] = psrc[base + 5u];
    }

    g_next_slot_hint = (chosen + 1u) & (UE3_NOCCL_RING_SLOTS - 1u);

    /* Publish batch before injecting the IT_NOP token so CP sees READY. */
    __atomic_store_n(&b->state, UE3_NOCCL_STATE_READY, __ATOMIC_RELEASE);

    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(membase + cmd_ptr);
    dst[0] = UE3_NOCCL_PM4_NOP_HDR;
    dst[1] = UE3_NOCCL_TOKEN_MAGIC;
    dst[2] = chosen;
    dst[3] = seq;
    *(volatile uint64_t *)(uintptr_t)(membase + dcb + 0x10ULL) = cmd_ptr + 16ULL;

    if (out_dcb != NULL) {
        *out_dcb = dcb;
    }

    __atomic_fetch_add(&g_prod_batches_ok, 1ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_prod_queries_ok, (uint64_t)nq, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g_prod_boxes_ok, (uint64_t)nb, __ATOMIC_RELAXED);
    return 1;
}

/* CP consumer interface (called from vk_rasterizer.cpp). */
const Ue3NativeOcclBatchC *ue3_native_occl_acquire_batch(uint32_t batch_id, uint32_t seq)
{
    if (batch_id >= UE3_NOCCL_RING_SLOTS) {
        return NULL;
    }
    Ue3NativeOcclBatchC *b = &g_occl_batches[batch_id];
    uint32_t expected = UE3_NOCCL_STATE_READY;
    if (!__atomic_compare_exchange_n(&b->state, &expected, UE3_NOCCL_STATE_CONSUMED, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        return NULL;
    }
    if (b->seq != seq) {
        __atomic_store_n(&b->state, UE3_NOCCL_STATE_READY, __ATOMIC_RELEASE);
        return NULL;
    }
    return b;
}

void ue3_native_occl_release_batch(uint32_t batch_id)
{
    if (batch_id >= UE3_NOCCL_RING_SLOTS) {
        return;
    }
    __atomic_store_n(&g_occl_batches[batch_id].state, UE3_NOCCL_STATE_FREE, __ATOMIC_RELEASE);
}

void ue3_native_occl_get_prod_stats(uint64_t *out_batches, uint64_t *out_queries,
                                    uint64_t *out_boxes, uint64_t *out_fb)
{
    if (out_batches != NULL) {
        *out_batches = __atomic_load_n(&g_prod_batches_ok, __ATOMIC_RELAXED);
    }
    if (out_queries != NULL) {
        *out_queries = __atomic_load_n(&g_prod_queries_ok, __ATOMIC_RELAXED);
    }
    if (out_boxes != NULL) {
        *out_boxes = __atomic_load_n(&g_prod_boxes_ok, __ATOMIC_RELAXED);
    }
    if (out_fb != NULL) {
        *out_fb = __atomic_load_n(&g_prod_fb, __ATOMIC_RELAXED);
    }
}

uint32_t ue3_native_occl_get_fb_mask(void)
{
    return __atomic_load_n(&g_prod_fb_mask, __ATOMIC_RELAXED);
}
