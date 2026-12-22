/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included once by lift_dispatch.c so no new link object is introduced. */
#include "lift_diag_main_cpu.h"

#if LIFT_DIAG_MAIN_CPU

#ifdef __SWITCH__
#include <switch.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LIFT_DIAG_HLE_TBL_CAP 512u
#define LIFT_DIAG_INDIRECT_TBL_CAP 512u
#define LIFT_DIAG_WAIT_TBL_CAP 128u
#define LIFT_DIAG_HLE_STACK_MAX 16u
#define LIFT_DIAG_TOP_K 16u
#define LIFT_DIAG_WAIT_TOP_K 32u

typedef struct {
    const char *name;
    uint64_t site;
    uint64_t calls;
    uint64_t ticks;
    uint8_t subsys;
    uint8_t used;
    int8_t subcat;
} LiftDiagHleEntry;

typedef struct {
    uint64_t block;
    uint64_t sampled_hits;
    uint8_t used;
} LiftDiagIndirectEntry;

typedef struct {
    uint64_t calls;
    uint64_t ticks;
} LiftDiagSubsysTotals;

typedef struct {
    uint64_t caller_pc;
    uint64_t timeout_us;
    uint64_t calls;
    uint64_t signaled;
    uint64_t timedout;
    uint64_t total_ticks;
    uint64_t max_ticks;
    uint8_t kind;
    uint8_t used;
} LiftDiagWaitEntry;

typedef struct {
    uint64_t window_start_ticks;
    uint64_t cpu_start_ticks;
    uint32_t seen_reset_seq;
    uint8_t initialized;
    uint8_t tramo_marked;
    uint8_t cpu_start_valid;
    uint8_t hle_depth;
    uint64_t hle_stack_children[LIFT_DIAG_HLE_STACK_MAX];

    LiftDiagSubsysTotals subsys[LIFT_DIAG_SUBSYS_COUNT];
    LiftDiagSubsysTotals subcat[LIFT_DIAG_SUBCAT_COUNT];
    uint64_t hle_total_calls;
    uint64_t hle_total_ticks;
    uint64_t hle_overflow_calls;
    uint64_t hle_overflow_ticks;

    uint64_t indirect_calls;
    uint64_t indirect_sampled_calls;
    uint64_t indirect_sampled_ticks;
    uint64_t indirect_overflow_hits;

    uint64_t wait_calls;
    uint64_t wait_total_ticks;
    uint64_t wait_overflow_calls;
    uint64_t wait_overflow_ticks;

    LiftDiagHleEntry hle_tbl[LIFT_DIAG_HLE_TBL_CAP];
    LiftDiagIndirectEntry indirect_tbl[LIFT_DIAG_INDIRECT_TBL_CAP];
    LiftDiagWaitEntry wait_tbl[LIFT_DIAG_WAIT_TBL_CAP];
} LiftDiagMainCpuState;

enum { LIFT_DIAG_THREAD_COUNT = 2 };
static LiftDiagMainCpuState g_diag_cpu[LIFT_DIAG_THREAD_COUNT];
#define g_diag_main_cpu (g_diag_cpu[0])
static uint32_t g_diag_reset_seq;
static uint64_t g_diag_mark_tick;
static uint64_t g_diag_mark_cpu_ticks[LIFT_DIAG_THREAD_COUNT];
static uint8_t g_diag_mark_cpu_valid[LIFT_DIAG_THREAD_COUNT];
static uint64_t g_diag_snap_cpu_ticks[LIFT_DIAG_THREAD_COUNT];
static uint8_t g_diag_snap_cpu_valid[LIFT_DIAG_THREAD_COUNT];
static int g_diag_one_frame_thread_lag_ini = -1;
static int g_diag_guest_lag_state; /* 0=unread, 1=valid, -1=unavailable */
static int g_diag_guest_lag_val;

static const char *const g_diag_wait_kind_names[LIFT_DIAG_WAIT_KIND_COUNT] = {
    "cond",
    "event_flag",
    "sema",
    "equeue"
};

static const char *const g_diag_subsys_names[LIFT_DIAG_SUBSYS_COUNT] = {
    "gnm_submit",
    "sync_threads",
    "memory",
    "audio_pad_fs",
    "rest"
};

static const char *const g_diag_subcat_names[LIFT_DIAG_SUBCAT_COUNT] = {
    "sync_ue3",
    "sync_gpu_flip",
    "gnm_submit",
    "sleep_yield"
};

#ifdef LIFT_DIAG_MAIN_CPU_TEST_CLOCK
extern uint64_t lift_diag_test_tick(void);
extern uint64_t lift_diag_test_freq(void);
extern uint64_t lift_diag_test_cpu_tick(int idx) __attribute__((weak));
#endif

extern int me1_current_slot(void) __attribute__((weak));
extern void lift_threads_get_os_handles(uint32_t *main_handle, uint32_t *slot21_handle) __attribute__((weak));
extern int lift_scene_read_guest(void *unused, uint64_t at, void *dst, size_t n) __attribute__((weak));
extern int lift_scene_anchors(void) __attribute__((weak));

/* Map current guest thread slot to diag index (0=main slot -1, 1=t21 slot 21, -1=other). */
static inline int lift_diag_thread_idx(void) {
    if (!me1_current_slot) return 0;
    int slot = me1_current_slot();
    if (slot == -1) return 0;
    if (slot == 21) return 1;
    return -1;
}

/* Query cumulative Horizon thread CPU ticks for diag index 0 (main) or 1 (t21). */
static int lift_diag_query_cpu_ticks(int idx, uint64_t *out) {
#ifdef LIFT_DIAG_MAIN_CPU_TEST_CLOCK
    if (lift_diag_test_cpu_tick) {
        *out = lift_diag_test_cpu_tick(idx);
        return 1;
    }
    (void)idx;
    *out = 0;
    return 0;
#elif defined(__SWITCH__)
    uint32_t handles[LIFT_DIAG_THREAD_COUNT] = {0u, 0u};
    if (lift_threads_get_os_handles) lift_threads_get_os_handles(&handles[0], &handles[1]);
    uint32_t h = (idx == 0 || idx == 1) ? handles[idx] : 0u;
    if (!h) {
        *out = 0;
        return 0;
    }
    u64 ticks = 0;
    if (R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, (Handle)h, TickCountInfo_Total))) {
        *out = ticks;
        return 1;
    }
    *out = 0;
    return 0;
#else
    (void)idx;
    *out = 0;
    return 0;
#endif
}

uint64_t lift_diag_main_cpu_now_tick(void) {
#ifdef LIFT_DIAG_MAIN_CPU_TEST_CLOCK
    return lift_diag_test_tick();
#elif defined(__SWITCH__)
    uint64_t v = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
#else
    struct timespec ts;
#ifdef CLOCK_MONOTONIC_RAW
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) == 0)
        return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    return 0;
#endif
}

uint64_t lift_diag_main_cpu_freq_hz(void) {
#ifdef LIFT_DIAG_MAIN_CPU_TEST_CLOCK
    return lift_diag_test_freq();
#elif defined(__SWITCH__)
    uint64_t v = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
#else
    return 1000000000ULL;
#endif
}

static uint64_t lift_diag_ticks_to_ns(uint64_t ticks, uint64_t freq) {
    if (!freq || !ticks) return 0;
    if (freq == 1000000000ULL) return ticks;
    uint64_t sec = ticks / freq;
    uint64_t rem = ticks % freq;
    if (freq <= 18000000000ULL)
        return sec * 1000000000ULL + (rem * 1000000000ULL) / freq;
    return (ticks / (freq / 1000000ULL)) * 1000ULL;
}

static uint64_t lift_diag_scale_u64(uint64_t num, uint64_t mul, uint64_t den) {
    if (!den || !num || !mul) return 0;
    uint64_t q = mul / den;
    uint64_t r = mul % den;
    return q * num + (r * num) / den;
}

static int lift_diag_starts_with(const char *s, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(s, prefix, n) == 0;
}

static int lift_diag_in_list(const char *s, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(s, list[i]) == 0) return 1;
    }
    return 0;
}

LiftDiagSubsys lift_diag_main_cpu_classify(const char *name) {
    static const char *const sync_exact[] = {
        "sched_yield", "usleep", "nanosleep", "sleep",
        "sceKernelUsleep", "sceKernelSleep", "sceKernelNanosleep"
    };
    static const char *const mem_exact[] = {
        "memcpy", "memmove", "memset", "memcmp", "bzero", "bcopy",
        "malloc", "free", "realloc", "calloc", "memalign",
        "aligned_alloc", "posix_memalign", "malloc_usable_size", "reallocf",
        "_Znwm", "_Znam", "_ZdlPv", "_ZdaPv",
        "mmap", "munmap", "mprotect",
        "sceKernelMunmap", "sceKernelMprotect",
        "sceKernelAllocateDirectMemory", "sceKernelReleaseDirectMemory",
        "sceKernelMapDirectMemory", "sceKernelMapFlexibleMemory",
        "sceKernelReleaseFlexibleMemory", "sceKernelVirtualQuery",
        "sceKernelQueryMemoryProtection", "sceKernelReserveVirtualRange",
        "sceKernelAvailableDirectMemorySize", "sceKernelAvailableFlexibleMemorySize",
        "sceKernelCheckedReleaseDirectMemory"
    };
    static const char *const fs_exact[] = {
        "sceKernelOpen", "sceKernelClose", "sceKernelRead", "sceKernelPread",
        "sceKernelWrite", "sceKernelPwrite", "sceKernelLseek",
        "sceKernelFstat", "sceKernelStat", "sceKernelOpenDir",
        "sceKernelGetdents", "sceKernelMkdir", "sceKernelRmdir",
        "sceKernelUnlink", "sceKernelRename", "sceKernelFsync",
        "sceKernelChmod", "sceKernelSync", "sceKernelCheckReachability",
        "open", "close", "read", "pread", "write", "pwrite", "lseek",
        "stat", "fstat", "fopen", "fclose", "fread", "fwrite",
        "fseek", "ftell", "fflush", "opendir", "readdir", "closedir"
    };
    if (!name || !*name) return LIFT_DIAG_SUBSYS_REST;

    if (lift_diag_starts_with(name, "sceGnm") ||
        lift_diag_starts_with(name, "sceVideoOut"))
        return LIFT_DIAG_SUBSYS_GNM_SUBMIT;

    if (lift_diag_starts_with(name, "scePthread") ||
        lift_diag_starts_with(name, "pthread_") ||
        lift_diag_in_list(name, sync_exact, sizeof(sync_exact) / sizeof(sync_exact[0])))
        return LIFT_DIAG_SUBSYS_SYNC_THREADS;

    if (lift_diag_starts_with(name, "sceKernel")) {
        if (strstr(name, "Sema") || strstr(name, "EventFlag") ||
            strstr(name, "Equeue") || strstr(name, "UserEvent") ||
            strstr(name, "TimerEvent") || strstr(name, "Barrier") ||
            strstr(name, "Mutex") || strstr(name, "Cond") ||
            strstr(name, "Rwlock") || strstr(name, "Wait"))
            return LIFT_DIAG_SUBSYS_SYNC_THREADS;
        if (lift_diag_starts_with(name, "sceKernelMap") ||
            lift_diag_starts_with(name, "sceKernelUnmap"))
            return LIFT_DIAG_SUBSYS_MEMORY;
    }

    if (lift_diag_starts_with(name, "sceLibcMspace") ||
        lift_diag_starts_with(name, "__memcpy") ||
        lift_diag_starts_with(name, "__memset") ||
        lift_diag_starts_with(name, "__memmove") ||
        lift_diag_in_list(name, mem_exact, sizeof(mem_exact) / sizeof(mem_exact[0])))
        return LIFT_DIAG_SUBSYS_MEMORY;

    if (lift_diag_starts_with(name, "sceAudio") ||
        lift_diag_starts_with(name, "sceAjm") ||
        lift_diag_starts_with(name, "scePad") ||
        lift_diag_starts_with(name, "sceIme") ||
        lift_diag_starts_with(name, "sceMouse") ||
        lift_diag_starts_with(name, "sceKeyboard") ||
        lift_diag_starts_with(name, "sceFios") ||
        lift_diag_starts_with(name, "sceSaveData") ||
        lift_diag_in_list(name, fs_exact, sizeof(fs_exact) / sizeof(fs_exact[0])))
        return LIFT_DIAG_SUBSYS_AUDIO_PAD_FS;

    return LIFT_DIAG_SUBSYS_REST;
}

/* Break down sync/submit/sleep HLEs into Fase 2 diagnostic subcategories. */
static int lift_diag_classify_subcat(const char *name, LiftDiagSubsys subsys) {
    static const char *const sleep_exact[] = {
        "sched_yield", "pthread_yield", "scePthreadYield",
        "usleep", "nanosleep", "sleep",
        "sceKernelUsleep", "sceKernelSleep", "sceKernelNanosleep"
    };
    static const char *const gpu_flip_exact[] = {
        "sceGnmSubmitDone", "sceGnmAreSubmitsAllowed", "sceGnmFlushGarlic"
    };
    if (name && *name) {
        if (lift_diag_in_list(name, sleep_exact, sizeof(sleep_exact) / sizeof(sleep_exact[0])))
            return LIFT_DIAG_SUBCAT_SLEEP_YIELD;
        if (lift_diag_starts_with(name, "sceVideoOut") ||
            lift_diag_in_list(name, gpu_flip_exact, sizeof(gpu_flip_exact) / sizeof(gpu_flip_exact[0])) ||
            strstr(name, "WaitVblank") || strstr(name, "WaitFlip") ||
            strstr(name, "FlipStatus") || strstr(name, "SubmitDone"))
            return LIFT_DIAG_SUBCAT_SYNC_GPU_FLIP;
    }
    if (subsys == LIFT_DIAG_SUBSYS_GNM_SUBMIT) return LIFT_DIAG_SUBCAT_GNM_SUBMIT;
    if (subsys == LIFT_DIAG_SUBSYS_SYNC_THREADS) return LIFT_DIAG_SUBCAT_SYNC_UE3;
    return -1;
}

static void lift_diag_clear_state_locked(LiftDiagMainCpuState *st, uint64_t start_tick,
                                         uint64_t cpu_start, uint8_t cpu_valid,
                                         uint32_t seq, uint8_t tramo) {
    memset(st, 0, sizeof(*st));
    st->window_start_ticks = start_tick;
    st->cpu_start_ticks = cpu_start;
    st->cpu_start_valid = cpu_valid;
    st->seen_reset_seq = seq;
    st->initialized = 1;
    st->tramo_marked = tramo;
}

void lift_diag_main_cpu_session_reset(void) {
    uint64_t now = lift_diag_main_cpu_now_tick();
    uint32_t seq = __atomic_load_n(&g_diag_reset_seq, __ATOMIC_ACQUIRE);
    __atomic_store_n(&g_diag_guest_lag_state, 0, __ATOMIC_RELAXED);
    for (int i = 0; i < LIFT_DIAG_THREAD_COUNT; i++) {
        uint64_t c0 = 0;
        uint8_t valid = (uint8_t)lift_diag_query_cpu_ticks(i, &c0);
        __atomic_store_n(&g_diag_snap_cpu_valid[i], 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&g_diag_snap_cpu_ticks[i], 0u, __ATOMIC_RELAXED);
        lift_diag_clear_state_locked(&g_diag_cpu[i], now, c0, valid, seq, 0);
    }
}

void lift_diag_main_cpu_mark_tramo(unsigned tramo) {
    if (tramo != 1u) return;
    __atomic_store_n(&g_diag_mark_tick, lift_diag_main_cpu_now_tick(), __ATOMIC_RELAXED);
    for (int i = 0; i < LIFT_DIAG_THREAD_COUNT; i++) {
        uint64_t c0 = 0;
        uint8_t valid = (uint8_t)lift_diag_query_cpu_ticks(i, &c0);
        __atomic_store_n(&g_diag_mark_cpu_ticks[i], c0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_diag_mark_cpu_valid[i], valid, __ATOMIC_RELAXED);
        __atomic_store_n(&g_diag_snap_cpu_valid[i], 0u, __ATOMIC_RELAXED);
    }
    __atomic_add_fetch(&g_diag_reset_seq, 1u, __ATOMIC_RELEASE);
}
#if LIFT_DIAG_MEMCPY_HIST
uint32_t lift_diag_main_cpu_reset_seq(void) {
    return __atomic_load_n(&g_diag_reset_seq, __ATOMIC_RELAXED);
}
#endif

/* Snapshot OS CPU ticks before guest thread handles are torn down at exit. */
void lift_diag_main_cpu_snapshot_cpu(void) {
    for (int i = 0; i < LIFT_DIAG_THREAD_COUNT; i++) {
        uint64_t c1 = 0;
        if (lift_diag_query_cpu_ticks(i, &c1)) {
            __atomic_store_n(&g_diag_snap_cpu_ticks[i], c1, __ATOMIC_RELAXED);
            __atomic_store_n(&g_diag_snap_cpu_valid[i], 1u, __ATOMIC_RELEASE);
        }
    }
}

static inline void lift_diag_apply_pending_reset(LiftDiagMainCpuState *st, int idx) {
    uint32_t target = __atomic_load_n(&g_diag_reset_seq, __ATOMIC_ACQUIRE);
    if (__builtin_expect(!st->initialized || st->seen_reset_seq != target, 0)) {
        uint8_t marked = (target != 0u) ? 1u : 0u;
        uint64_t t0 = marked ? __atomic_load_n(&g_diag_mark_tick, __ATOMIC_RELAXED)
                             : lift_diag_main_cpu_now_tick();
        if (!t0) t0 = lift_diag_main_cpu_now_tick();
        uint64_t c0 = 0;
        uint8_t cvalid = 0;
        if (marked) {
            cvalid = __atomic_load_n(&g_diag_mark_cpu_valid[idx], __ATOMIC_RELAXED);
            c0 = cvalid ? __atomic_load_n(&g_diag_mark_cpu_ticks[idx], __ATOMIC_RELAXED) : 0u;
        }
        if (!cvalid) cvalid = (uint8_t)lift_diag_query_cpu_ticks(idx, &c0);
        lift_diag_clear_state_locked(st, t0, c0, cvalid, target, marked);
    }
}

static uint32_t lift_diag_hash_u64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return (uint32_t)x;
}

static void lift_diag_record_hle_internal(LiftDiagMainCpuState *st, uint64_t site, const char *name,
                                          LiftDiagSubsys subsys, uint64_t excl_ticks) {
    unsigned sidx = ((unsigned)subsys < LIFT_DIAG_SUBSYS_COUNT)
                        ? (unsigned)subsys
                        : (unsigned)LIFT_DIAG_SUBSYS_REST;
    st->subsys[sidx].calls++;
    st->subsys[sidx].ticks += excl_ticks;
    st->hle_total_calls++;
    st->hle_total_ticks += excl_ticks;

    int has_name = (name && *name) ? 1 : 0;
    const char *label = has_name ? name : "unknown_hle";
    uint32_t mask = LIFT_DIAG_HLE_TBL_CAP - 1u;
    uint32_t idx = (has_name ? lift_diag_hash_u64((uint64_t)(uintptr_t)label)
                             : lift_diag_hash_u64(site)) & mask;

    for (uint32_t probe = 0; probe < LIFT_DIAG_HLE_TBL_CAP; probe++) {
        LiftDiagHleEntry *e = &st->hle_tbl[(idx + probe) & mask];
        if (!e->used) {
            int subcat = lift_diag_classify_subcat(name, (LiftDiagSubsys)sidx);
            e->used = 1;
            e->name = label;
            e->site = site;
            e->subsys = (uint8_t)sidx;
            e->subcat = (int8_t)subcat;
            e->calls = 1;
            e->ticks = excl_ticks;
            if (subcat >= 0 && subcat < LIFT_DIAG_SUBCAT_COUNT) {
                st->subcat[subcat].calls++;
                st->subcat[subcat].ticks += excl_ticks;
            }
            return;
        }
        if ((e->name == label) && (has_name || e->site == site)) {
            int subcat = (int)e->subcat;
            if (subcat >= 0 && subcat < LIFT_DIAG_SUBCAT_COUNT) {
                st->subcat[subcat].calls++;
                st->subcat[subcat].ticks += excl_ticks;
            }
            e->calls++;
            e->ticks += excl_ticks;
            return;
        }
    }
    int subcat = lift_diag_classify_subcat(name, (LiftDiagSubsys)sidx);
    if (subcat >= 0 && subcat < LIFT_DIAG_SUBCAT_COUNT) {
        st->subcat[subcat].calls++;
        st->subcat[subcat].ticks += excl_ticks;
    }
    st->hle_overflow_calls++;
    st->hle_overflow_ticks += excl_ticks;
}

void lift_diag_main_cpu_hle_enter(LiftDiagHleFrame *frame) {
    if (!frame) return;
    frame->active = 0;
    int tidx = lift_diag_thread_idx();
    if (tidx < 0) return;
    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);

    uint8_t depth = st->hle_depth;
    if (depth < LIFT_DIAG_HLE_STACK_MAX) {
        st->hle_stack_children[depth] = 0;
        frame->depth_idx = depth;
        st->hle_depth = (uint8_t)(depth + 1u);
    } else {
        frame->depth_idx = LIFT_DIAG_HLE_STACK_MAX;
    }
    frame->reset_seq = st->seen_reset_seq;
    frame->child_ticks = 0;
    frame->active = 1;
    frame->t0 = lift_diag_main_cpu_now_tick();
}

void lift_diag_main_cpu_hle_leave(const LiftDiagHleFrame *frame, uint64_t site,
                                  const char *name, LiftDiagSubsys subsys) {
    if (!frame || !frame->active) return;
    int tidx = lift_diag_thread_idx();
    if (tidx < 0) return;
    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);

    if (frame->reset_seq != st->seen_reset_seq) return;

    uint64_t t1 = lift_diag_main_cpu_now_tick();
    uint64_t gross = (t1 >= frame->t0) ? (t1 - frame->t0) : 0;
    uint64_t children = 0;

    if (frame->depth_idx < LIFT_DIAG_HLE_STACK_MAX && st->hle_depth > 0) {
        st->hle_depth--;
        children = st->hle_stack_children[frame->depth_idx];
        if (st->hle_depth > 0 && st->hle_depth <= LIFT_DIAG_HLE_STACK_MAX) {
            st->hle_stack_children[st->hle_depth - 1u] += gross;
        }
    }

    uint64_t excl = (gross > children) ? (gross - children) : 0;
    lift_diag_record_hle_internal(st, site, name, subsys, excl);
}

static void lift_diag_record_fast_resolved(uint64_t site, const char *name,
                                           LiftDiagSubsys subsys,
                                           uint64_t t0, uint64_t t1) {
    int tidx = lift_diag_thread_idx();
    if (tidx < 0) return;
    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);
    if (t0 < st->window_start_ticks) return;
    uint64_t dt = (t1 >= t0) ? (t1 - t0) : 0;
    if (st->hle_depth > 0 && st->hle_depth <= LIFT_DIAG_HLE_STACK_MAX) {
        st->hle_stack_children[st->hle_depth - 1u] += dt;
    }
    lift_diag_record_hle_internal(st, site, name, subsys, dt);
}

int lift_diag_main_cpu_indirect_begin(uint64_t block, uint64_t *t0_out) {
    (void)block;
    int tidx = lift_diag_thread_idx();
    if (tidx < 0) return 0;
    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);
    uint64_t call_idx = st->indirect_calls++;
    if ((call_idx & LIFT_DIAG_INDIRECT_SAMPLE_MASK) == 0u) {
        if (t0_out) *t0_out = lift_diag_main_cpu_now_tick();
        return 1;
    }
    return 0;
}

void lift_diag_main_cpu_indirect_end(uint64_t block, uint64_t t0) {
    int tidx = lift_diag_thread_idx();
    if (tidx < 0) return;
    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);
    if (t0 < st->window_start_ticks) return;
    uint64_t t1 = lift_diag_main_cpu_now_tick();
    uint64_t dt = (t1 >= t0) ? (t1 - t0) : 0;
    st->indirect_sampled_calls++;
    st->indirect_sampled_ticks += dt;

    uint32_t mask = LIFT_DIAG_INDIRECT_TBL_CAP - 1u;
    uint32_t idx = lift_diag_hash_u64(block) & mask;
    for (uint32_t probe = 0; probe < LIFT_DIAG_INDIRECT_TBL_CAP; probe++) {
        LiftDiagIndirectEntry *e = &st->indirect_tbl[(idx + probe) & mask];
        if (!e->used) {
            e->used = 1;
            e->block = block;
            e->sampled_hits = 1;
            return;
        }
        if (e->block == block) {
            e->sampled_hits++;
            return;
        }
    }
    st->indirect_overflow_hits++;
}

void lift_diag_main_cpu_set_one_frame_thread_lag_ini(int val) {
    if (val != 0 && val != 1) val = -1;
    __atomic_store_n(&g_diag_one_frame_thread_lag_ini, val, __ATOMIC_RELEASE);
}

void lift_diag_main_cpu_wait_record(uint64_t caller_pc, uint64_t timeout_us,
                                    LiftDiagWaitKind kind, int signaled,
                                    int timedout, uint64_t ticks) {
    if ((unsigned)kind >= LIFT_DIAG_WAIT_KIND_COUNT) return;
    int tidx = lift_diag_thread_idx();
    if (tidx < 0) return;

    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);

    st->wait_calls++;
    st->wait_total_ticks += ticks;

    uint64_t h = lift_diag_hash_u64(caller_pc ^ (timeout_us * 0x9e3779b97f4a7c15ULL) ^ ((uint64_t)kind << 56));
    uint32_t mask = LIFT_DIAG_WAIT_TBL_CAP - 1u;
    uint32_t idx = (uint32_t)h & mask;
    uint64_t sig_inc = signaled ? 1u : 0u;
    uint64_t tmo_inc = timedout ? 1u : 0u;
    for (uint32_t probe = 0; probe < LIFT_DIAG_WAIT_TBL_CAP; probe++) {
        LiftDiagWaitEntry *e = &st->wait_tbl[(idx + probe) & mask];
        if (!e->used) {
            e->used = 1;
            e->kind = (uint8_t)kind;
            e->caller_pc = caller_pc;
            e->timeout_us = timeout_us;
            e->calls = 1;
            e->signaled = sig_inc;
            e->timedout = tmo_inc;
            e->total_ticks = ticks;
            e->max_ticks = ticks;
            return;
        }
        if (e->caller_pc == caller_pc && e->timeout_us == timeout_us && e->kind == (uint8_t)kind) {
            e->calls++;
            e->signaled += sig_inc;
            e->timedout += tmo_inc;
            e->total_ticks += ticks;
            if (ticks > e->max_ticks) e->max_ticks = ticks;
            return;
        }
    }
    st->wait_overflow_calls++;
    st->wait_overflow_ticks += ticks;
}

typedef struct {
    int fd;
    char buf[1024];
    size_t pos;
    int err;
} LiftDiagWriter;

static void lift_diag_writer_flush(LiftDiagWriter *w) {
    if (w->err || !w->pos) return;
    size_t off = 0;
    while (off < w->pos) {
        ssize_t n = write(w->fd, w->buf + off, w->pos - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            w->err = errno ? errno : EIO;
            return;
        }
        off += (size_t)n;
    }
    w->pos = 0;
}

static void lift_diag_writer_put(LiftDiagWriter *w, const char *s, size_t len) {
    if (w->err) return;
    while (len > 0) {
        size_t space = sizeof(w->buf) - w->pos;
        if (space == 0) {
            lift_diag_writer_flush(w);
            if (w->err) return;
            space = sizeof(w->buf);
        }
        size_t chunk = (len < space) ? len : space;
        memcpy(w->buf + w->pos, s, chunk);
        w->pos += chunk;
        s += chunk;
        len -= chunk;
    }
}

#define lift_diag_writer_lit(w, s) lift_diag_writer_put((w), (s), sizeof(s) - 1u)

static void lift_diag_writer_fmt(LiftDiagWriter *w, const char *fmt, ...) {
    char tmp[384];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1u;
    lift_diag_writer_put(w, tmp, len);
}

static void lift_diag_writer_json_str(LiftDiagWriter *w, const char *s) {
    lift_diag_writer_put(w, "\"", 1);
    if (s) {
        for (; *s; s++) {
            unsigned char c = (unsigned char)*s;
            if (c == '"' || c == '\\') {
                char esc[2] = {'\\', (char)c};
                lift_diag_writer_put(w, esc, 2);
            } else if (c < 0x20u) {
                char esc[7];
                snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
                lift_diag_writer_put(w, esc, 6);
            } else {
                lift_diag_writer_put(w, (const char *)&c, 1);
            }
        }
    }
    lift_diag_writer_put(w, "\"", 1);
}

static void lift_diag_select_top_hle(const LiftDiagMainCpuState *st, uint32_t *out_idx,
                                     uint32_t *out_count, int by_ticks) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < LIFT_DIAG_HLE_TBL_CAP; i++) {
        if (!st->hle_tbl[i].used) continue;
        uint64_t c = st->hle_tbl[i].calls;
        uint64_t t = st->hle_tbl[i].ticks;
        uint32_t pos = n;
        for (uint32_t j = 0; j < n; j++) {
            const LiftDiagHleEntry *cur = &st->hle_tbl[out_idx[j]];
            int better = by_ticks
                ? (t > cur->ticks || (t == cur->ticks && c > cur->calls))
                : (c > cur->calls || (c == cur->calls && t > cur->ticks));
            if (better) {
                pos = j;
                break;
            }
        }
        if (pos < LIFT_DIAG_TOP_K) {
            uint32_t limit = (n < LIFT_DIAG_TOP_K) ? n : (LIFT_DIAG_TOP_K - 1u);
            for (uint32_t j = limit; j > pos; j--) out_idx[j] = out_idx[j - 1u];
            out_idx[pos] = i;
            if (n < LIFT_DIAG_TOP_K) n++;
        }
    }
    *out_count = n;
}

static void lift_diag_write_top_hle(const LiftDiagMainCpuState *st, LiftDiagWriter *w,
                                    const uint32_t *idx, uint32_t n, uint64_t freq) {
    for (uint32_t i = 0; i < n; i++) {
        const LiftDiagHleEntry *e = &st->hle_tbl[idx[i]];
        uint64_t ens = lift_diag_ticks_to_ns(e->ticks, freq);
        lift_diag_writer_lit(w, "    {\"name\": ");
        lift_diag_writer_json_str(w, e->name);
        lift_diag_writer_fmt(w,
            ", \"subsys\": \"%s\", \"calls\": %llu, \"ticks\": %llu, \"ns\": %llu}%s\n",
            g_diag_subsys_names[e->subsys],
            (unsigned long long)e->calls,
            (unsigned long long)e->ticks,
            (unsigned long long)ens,
            (i + 1u < n) ? "," : "");
    }
}

static void lift_diag_select_top_indirect(const LiftDiagMainCpuState *st, uint32_t *out_idx,
                                          uint32_t *out_count) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < LIFT_DIAG_INDIRECT_TBL_CAP; i++) {
        if (!st->indirect_tbl[i].used) continue;
        uint64_t h = st->indirect_tbl[i].sampled_hits;
        uint32_t pos = n;
        for (uint32_t j = 0; j < n; j++) {
            if (h > st->indirect_tbl[out_idx[j]].sampled_hits) {
                pos = j;
                break;
            }
        }
        if (pos < LIFT_DIAG_TOP_K) {
            uint32_t limit = (n < LIFT_DIAG_TOP_K) ? n : (LIFT_DIAG_TOP_K - 1u);
            for (uint32_t j = limit; j > pos; j--) out_idx[j] = out_idx[j - 1u];
            out_idx[pos] = i;
            if (n < LIFT_DIAG_TOP_K) n++;
        }
    }
    *out_count = n;
}

static void lift_diag_select_top_waits(const LiftDiagMainCpuState *st, uint32_t *out_idx,
                                       uint32_t *out_count) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < LIFT_DIAG_WAIT_TBL_CAP; i++) {
        if (!st->wait_tbl[i].used) continue;
        uint64_t tt = st->wait_tbl[i].total_ticks;
        uint64_t cc = st->wait_tbl[i].calls;
        uint32_t pos = n;
        for (uint32_t j = 0; j < n; j++) {
            const LiftDiagWaitEntry *cur = &st->wait_tbl[out_idx[j]];
            if (tt > cur->total_ticks || (tt == cur->total_ticks && cc > cur->calls)) {
                pos = j;
                break;
            }
        }
        if (pos < LIFT_DIAG_WAIT_TOP_K) {
            uint32_t limit = (n < LIFT_DIAG_WAIT_TOP_K) ? n : (LIFT_DIAG_WAIT_TOP_K - 1u);
            for (uint32_t j = limit; j > pos; j--) out_idx[j] = out_idx[j - 1u];
            out_idx[pos] = i;
            if (n < LIFT_DIAG_WAIT_TOP_K) n++;
        }
    }
    *out_count = n;
}

#if LIFT_DIAG_MEMCPY_HIST
static const char *const g_diag_memcpy_bucket_names[LIFT_DIAG_MEMCPY_BUCKET_COUNT] = {
    "<=16", "<=64", "<=256", "<=1024", "<=4096", ">4096"
};

static void lift_diag_select_top_memcpy_callers(const LiftDiagMemcpyHist *mh,
                                                uint32_t *out_idx,
                                                uint32_t *out_count) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < LIFT_DIAG_MEMCPY_CALLER_CAP; i++) {
        const LiftDiagMemcpyCaller *e = &mh->callers[i];
        if (e->calls == 0) continue;
        uint32_t pos = n;
        for (uint32_t j = 0; j < n; j++) {
            const LiftDiagMemcpyCaller *cur = &mh->callers[out_idx[j]];
            int better = (e->calls > cur->calls) ||
                         (e->calls == cur->calls && e->bytes > cur->bytes) ||
                         (e->calls == cur->calls && e->bytes == cur->bytes &&
                          e->caller_pc < cur->caller_pc);
            if (better) {
                pos = j;
                break;
            }
        }
        if (pos < LIFT_DIAG_MEMCPY_TOP_K) {
            uint32_t limit = (n < LIFT_DIAG_MEMCPY_TOP_K) ? n : (LIFT_DIAG_MEMCPY_TOP_K - 1u);
            for (uint32_t j = limit; j > pos; j--) out_idx[j] = out_idx[j - 1u];
            out_idx[pos] = i;
            if (n < LIFT_DIAG_MEMCPY_TOP_K) n++;
        }
    }
    *out_count = n;
}

static void lift_diag_write_memcpy_hist(LiftDiagWriter *w, int tidx, uint64_t freq) {
    uint32_t expected_seq = lift_diag_main_cpu_reset_seq();
    LiftDiagMemcpyHist mh;
    memset(&mh, 0, sizeof(mh));
    int present = lift_diag_memcpy_hist_snapshot(tidx, expected_seq, &mh);
    uint64_t copy_ns = lift_diag_ticks_to_ns(mh.copy_ticks, freq);
    uint64_t inval_ns = lift_diag_ticks_to_ns(mh.inval_ticks, freq);
    uint64_t est_copy_ticks = (mh.sampled_calls > 0)
        ? lift_diag_scale_u64(mh.copy_ticks, mh.total_calls, mh.sampled_calls) : 0;
    uint64_t est_copy_ns = lift_diag_ticks_to_ns(est_copy_ticks, freq);
    uint64_t est_inval_ticks = (mh.sampled_calls > 0)
        ? lift_diag_scale_u64(mh.inval_ticks, mh.total_calls, mh.sampled_calls) : 0;
    uint64_t est_inval_ns = lift_diag_ticks_to_ns(est_inval_ticks, freq);

    lift_diag_writer_fmt(w,
        "  \"memcpy_hist\": {\n"
        "    \"present\": %s,\n"
        "    \"sample_stride\": %u,\n"
        "    \"total_calls\": %llu,\n"
        "    \"total_bytes\": %llu,\n"
        "    \"total_gpu_arena_calls\": %llu,\n"
        "    \"sampled_calls\": %llu,\n",
        present ? "true" : "false",
        (unsigned)(LIFT_DIAG_MEMCPY_SAMPLE_MASK + 1u),
        (unsigned long long)mh.total_calls,
        (unsigned long long)mh.total_bytes,
        (unsigned long long)mh.total_gpu_arena_calls,
        (unsigned long long)mh.sampled_calls);
    lift_diag_writer_fmt(w,
        "    \"copy_ticks\": %llu, \"copy_ns\": %llu, \"copy_ms\": %.3f,\n"
        "    \"est_copy_ticks\": %llu, \"est_copy_ns\": %llu, \"est_copy_ms\": %.3f,\n",
        (unsigned long long)mh.copy_ticks,
        (unsigned long long)copy_ns,
        (double)copy_ns / 1000000.0,
        (unsigned long long)est_copy_ticks,
        (unsigned long long)est_copy_ns,
        (double)est_copy_ns / 1000000.0);
    lift_diag_writer_fmt(w,
        "    \"inval_ticks\": %llu, \"inval_ns\": %llu, \"inval_ms\": %.3f,\n"
        "    \"est_inval_ticks\": %llu, \"est_inval_ns\": %llu, \"est_inval_ms\": %.3f,\n"
        "    \"caller_overflow_calls\": %llu,\n"
        "    \"caller_overflow_bytes\": %llu,\n"
        "    \"buckets\": [\n",
        (unsigned long long)mh.inval_ticks,
        (unsigned long long)inval_ns,
        (double)inval_ns / 1000000.0,
        (unsigned long long)est_inval_ticks,
        (unsigned long long)est_inval_ns,
        (double)est_inval_ns / 1000000.0,
        (unsigned long long)mh.caller_overflow_calls,
        (unsigned long long)mh.caller_overflow_bytes);

    for (uint32_t i = 0; i < LIFT_DIAG_MEMCPY_BUCKET_COUNT; i++) {
        lift_diag_writer_fmt(w,
            "      {\"range\": \"%s\", \"calls\": %llu, \"bytes\": %llu, \"gpu_arena_calls\": %llu}%s\n",
            g_diag_memcpy_bucket_names[i],
            (unsigned long long)mh.buckets[i].calls,
            (unsigned long long)mh.buckets[i].bytes,
            (unsigned long long)mh.buckets[i].gpu_arena_calls,
            (i + 1u < LIFT_DIAG_MEMCPY_BUCKET_COUNT) ? "," : "");
    }
    lift_diag_writer_lit(w, "    ],\n    \"top_callers\": [\n");

    uint32_t top_callers[LIFT_DIAG_MEMCPY_TOP_K];
    uint32_t top_callers_n = 0;
    lift_diag_select_top_memcpy_callers(&mh, top_callers, &top_callers_n);
    for (uint32_t i = 0; i < top_callers_n; i++) {
        const LiftDiagMemcpyCaller *c = &mh.callers[top_callers[i]];
        lift_diag_writer_fmt(w,
            "      {\"caller_pc\": \"0x%llx\", \"calls\": %llu, \"bytes\": %llu, \"gpu_arena_calls\": %llu}%s\n",
            (unsigned long long)c->caller_pc,
            (unsigned long long)c->calls,
            (unsigned long long)c->bytes,
            (unsigned long long)c->gpu_arena_calls,
            (i + 1u < top_callers_n) ? "," : "");
    }
    lift_diag_writer_lit(w, "    ]\n  }\n");
}
#endif

static int lift_diag_cpu_dump_idx(int tidx, const char *json_path, void (*log_fn)(const char *)) {
    if (!json_path || !*json_path || tidx < 0 || tidx >= LIFT_DIAG_THREAD_COUNT) return 0;
    LiftDiagMainCpuState *st = &g_diag_cpu[tidx];
    lift_diag_apply_pending_reset(st, tidx);

    uint64_t end_tick = lift_diag_main_cpu_now_tick();
    uint64_t freq = lift_diag_main_cpu_freq_hz();
    uint64_t start_tick = st->initialized ? st->window_start_ticks : end_tick;
    uint64_t window_ticks = (end_tick >= start_tick) ? (end_tick - start_tick) : 0;
    uint64_t window_ns = lift_diag_ticks_to_ns(window_ticks, freq);

    uint64_t cpu_end = 0;
    uint8_t cpu_end_valid = __atomic_load_n(&g_diag_snap_cpu_valid[tidx], __ATOMIC_ACQUIRE);
    if (cpu_end_valid) {
        cpu_end = __atomic_load_n(&g_diag_snap_cpu_ticks[tidx], __ATOMIC_RELAXED);
    } else {
        cpu_end_valid = (uint8_t)lift_diag_query_cpu_ticks(tidx, &cpu_end);
    }
    uint64_t cpu_ticks = (st->cpu_start_valid && cpu_end_valid && cpu_end >= st->cpu_start_ticks)
                             ? (cpu_end - st->cpu_start_ticks) : 0;
    uint64_t cpu_ns = lift_diag_ticks_to_ns(cpu_ticks, freq);

    uint64_t hle_ticks = st->hle_total_ticks;
    uint64_t hle_ns = lift_diag_ticks_to_ns(hle_ticks, freq);

    uint64_t ind_calls = st->indirect_calls;
    uint64_t ind_scalls = st->indirect_sampled_calls;
    uint64_t ind_sticks = st->indirect_sampled_ticks;
    uint64_t ind_est_ticks = lift_diag_scale_u64(ind_sticks, ind_calls, ind_scalls);
    uint64_t ind_est_ns = lift_diag_ticks_to_ns(ind_est_ticks, freq);

    uint64_t non_guest = hle_ticks + ind_est_ticks;
    uint64_t guest_ticks = (window_ticks > non_guest) ? (window_ticks - non_guest) : 0;
    uint64_t guest_ns = lift_diag_ticks_to_ns(guest_ticks, freq);

    int slot = (tidx == 0) ? -1 : 21;
    const char *tag = (tidx == 0) ? "MAIN" : "T21";

    int fd = open(json_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;

    LiftDiagWriter w;
    w.fd = fd;
    w.pos = 0;
    w.err = 0;

    int lag_ini = __atomic_load_n(&g_diag_one_frame_thread_lag_ini, __ATOMIC_ACQUIRE);
    if (tidx == 0 && __atomic_load_n(&g_diag_guest_lag_state, __ATOMIC_ACQUIRE) == 0) {
        uint32_t raw_lag = 0;
        int ok = lift_scene_read_guest && (!lift_scene_anchors || lift_scene_anchors()) &&
                 lift_scene_read_guest(NULL, 0x276fe08ull, &raw_lag, sizeof(raw_lag));
        if (ok) {
            __atomic_store_n(&g_diag_guest_lag_val, raw_lag ? 1 : 0, __ATOMIC_RELAXED);
            __atomic_store_n(&g_diag_guest_lag_state, 1, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&g_diag_guest_lag_state, -1, __ATOMIC_RELEASE);
        }
    }
    int guest_lag_state = __atomic_load_n(&g_diag_guest_lag_state, __ATOMIC_ACQUIRE);
    int guest_lag_val = __atomic_load_n(&g_diag_guest_lag_val, __ATOMIC_RELAXED);

    lift_diag_writer_fmt(&w,
        "{\n"
        "  \"schema\": 2,\n"
        "  \"slot\": %d,\n"
        "  \"tramo\": %u,\n"
        "  \"one_frame_thread_lag_ini\": %d,\n",
        slot,
        (unsigned)st->tramo_marked,
        lag_ini);
    if (guest_lag_state == 1) {
        lift_diag_writer_fmt(&w, "  \"one_frame_thread_lag_guest\": %d,\n", guest_lag_val);
    } else {
        lift_diag_writer_lit(&w, "  \"one_frame_thread_lag_guest\": null,\n");
    }
    lift_diag_writer_fmt(&w,
        "  \"cntfrq_hz\": %llu,\n"
        "  \"window_ticks\": %llu,\n"
        "  \"window_ns\": %llu,\n"
        "  \"window_ms\": %.3f,\n"
        "  \"cpu_ticks\": %llu,\n"
        "  \"cpu_ns\": %llu,\n"
        "  \"cpu_ms\": %.3f,\n"
        "  \"hle_total_calls\": %llu,\n"
        "  \"hle_total_ticks\": %llu,\n"
        "  \"hle_total_ns\": %llu,\n"
        "  \"hle_total_ms\": %.3f,\n"
        "  \"subsystems\": {\n",
        (unsigned long long)freq,
        (unsigned long long)window_ticks,
        (unsigned long long)window_ns,
        (double)window_ns / 1000000.0,
        (unsigned long long)cpu_ticks,
        (unsigned long long)cpu_ns,
        (double)cpu_ns / 1000000.0,
        (unsigned long long)st->hle_total_calls,
        (unsigned long long)hle_ticks,
        (unsigned long long)hle_ns,
        (double)hle_ns / 1000000.0);

    for (unsigned i = 0; i < LIFT_DIAG_SUBSYS_COUNT; i++) {
        uint64_t st_ticks = st->subsys[i].ticks;
        uint64_t sns = lift_diag_ticks_to_ns(st_ticks, freq);
        lift_diag_writer_fmt(&w,
            "    \"%s\": {\"calls\": %llu, \"ticks\": %llu, \"ns\": %llu, \"ms\": %.3f}%s\n",
            g_diag_subsys_names[i],
            (unsigned long long)st->subsys[i].calls,
            (unsigned long long)st_ticks,
            (unsigned long long)sns,
            (double)sns / 1000000.0,
            (i + 1u < LIFT_DIAG_SUBSYS_COUNT) ? "," : "");
    }

    lift_diag_writer_lit(&w, "  },\n  \"subcategories\": {\n");
    for (unsigned i = 0; i < LIFT_DIAG_SUBCAT_COUNT; i++) {
        uint64_t sc_ticks = st->subcat[i].ticks;
        uint64_t sc_ns = lift_diag_ticks_to_ns(sc_ticks, freq);
        lift_diag_writer_fmt(&w,
            "    \"%s\": {\"calls\": %llu, \"ticks\": %llu, \"ns\": %llu, \"ms\": %.3f}%s\n",
            g_diag_subcat_names[i],
            (unsigned long long)st->subcat[i].calls,
            (unsigned long long)sc_ticks,
            (unsigned long long)sc_ns,
            (double)sc_ns / 1000000.0,
            (i + 1u < LIFT_DIAG_SUBCAT_COUNT) ? "," : "");
    }

    lift_diag_writer_fmt(&w,
        "  },\n"
        "  \"indirect\": {\n"
        "    \"calls\": %llu,\n"
        "    \"sample_stride\": %u,\n"
        "    \"sampled_calls\": %llu,\n"
        "    \"sampled_ticks\": %llu,\n"
        "    \"est_ticks\": %llu,\n"
        "    \"est_ns\": %llu,\n"
        "    \"est_ms\": %.3f\n"
        "  },\n"
        "  \"guest_residual\": {\n"
        "    \"ticks\": %llu,\n"
        "    \"ns\": %llu,\n"
        "    \"ms\": %.3f\n"
        "  },\n"
        "  \"top_hle\": [\n",
        (unsigned long long)ind_calls,
        (unsigned)(LIFT_DIAG_INDIRECT_SAMPLE_MASK + 1u),
        (unsigned long long)ind_scalls,
        (unsigned long long)ind_sticks,
        (unsigned long long)ind_est_ticks,
        (unsigned long long)ind_est_ns,
        (double)ind_est_ns / 1000000.0,
        (unsigned long long)guest_ticks,
        (unsigned long long)guest_ns,
        (double)guest_ns / 1000000.0);

    uint32_t top_hle[LIFT_DIAG_TOP_K];
    uint32_t top_hle_n = 0;
    lift_diag_select_top_hle(st, top_hle, &top_hle_n, 0);
    lift_diag_write_top_hle(st, &w, top_hle, top_hle_n, freq);

    lift_diag_writer_lit(&w, "  ],\n  \"top_hle_by_ticks\": [\n");
    uint32_t top_hle_ticks[LIFT_DIAG_TOP_K];
    uint32_t top_hle_ticks_n = 0;
    lift_diag_select_top_hle(st, top_hle_ticks, &top_hle_ticks_n, 1);
    lift_diag_write_top_hle(st, &w, top_hle_ticks, top_hle_ticks_n, freq);

    lift_diag_writer_lit(&w, "  ],\n  \"top_indirect\": [\n");

    uint32_t top_ind[LIFT_DIAG_TOP_K];
    uint32_t top_ind_n = 0;
    lift_diag_select_top_indirect(st, top_ind, &top_ind_n);
    for (uint32_t i = 0; i < top_ind_n; i++) {
        const LiftDiagIndirectEntry *e = &st->indirect_tbl[top_ind[i]];
        uint64_t est_hits = lift_diag_scale_u64(e->sampled_hits, ind_calls, ind_scalls);
        lift_diag_writer_fmt(&w,
            "    {\"block\": \"0x%llx\", \"sampled_hits\": %llu, \"est_calls\": %llu}%s\n",
            (unsigned long long)e->block,
            (unsigned long long)e->sampled_hits,
            (unsigned long long)est_hits,
            (i + 1u < top_ind_n) ? "," : "");
    }

    uint64_t wait_total_ns = lift_diag_ticks_to_ns(st->wait_total_ticks, freq);
    lift_diag_writer_fmt(&w,
        "  ],\n"
        "  \"wait_summary\": {\"calls\": %llu, \"ticks\": %llu, \"ns\": %llu, \"ms\": %.3f, "
        "\"overflow_calls\": %llu, \"overflow_ticks\": %llu},\n"
        "  \"top_waits\": [\n",
        (unsigned long long)st->wait_calls,
        (unsigned long long)st->wait_total_ticks,
        (unsigned long long)wait_total_ns,
        (double)wait_total_ns / 1000000.0,
        (unsigned long long)st->wait_overflow_calls,
        (unsigned long long)st->wait_overflow_ticks);

    uint32_t top_waits[LIFT_DIAG_WAIT_TOP_K];
    uint32_t top_waits_n = 0;
    lift_diag_select_top_waits(st, top_waits, &top_waits_n);
    for (uint32_t i = 0; i < top_waits_n; i++) {
        const LiftDiagWaitEntry *e = &st->wait_tbl[top_waits[i]];
        uint64_t w_total_ns = lift_diag_ticks_to_ns(e->total_ticks, freq);
        uint64_t w_max_ns = lift_diag_ticks_to_ns(e->max_ticks, freq);
        lift_diag_writer_fmt(&w,
            "    {\"caller_pc\": \"0x%llx\", \"kind\": \"%s\", \"timeout_us\": ",
            (unsigned long long)e->caller_pc,
            g_diag_wait_kind_names[e->kind]);
        if (e->timeout_us == UINT64_MAX) {
            lift_diag_writer_lit(&w, "null");
        } else {
            lift_diag_writer_fmt(&w, "%llu", (unsigned long long)e->timeout_us);
        }
        lift_diag_writer_fmt(&w,
            ", \"calls\": %llu, \"signaled\": %llu, \"timedout\": %llu, "
            "\"total_ticks\": %llu, \"total_ns\": %llu, \"total_ms\": %.3f, "
            "\"max_ticks\": %llu, \"max_ns\": %llu, \"max_ms\": %.3f}%s\n",
            (unsigned long long)e->calls,
            (unsigned long long)e->signaled,
            (unsigned long long)e->timedout,
            (unsigned long long)e->total_ticks,
            (unsigned long long)w_total_ns,
            (double)w_total_ns / 1000000.0,
            (unsigned long long)e->max_ticks,
            (unsigned long long)w_max_ns,
            (double)w_max_ns / 1000000.0,
            (i + 1u < top_waits_n) ? "," : "");
    }

#if LIFT_DIAG_MEMCPY_HIST
    lift_diag_writer_lit(&w, "  ],\n");
    lift_diag_write_memcpy_hist(&w, tidx, freq);
    lift_diag_writer_lit(&w, "}\n");
#else
    lift_diag_writer_lit(&w, "  ]\n}\n");
#endif
    lift_diag_writer_flush(&w);
    if (!w.err) (void)fsync(fd);
    close(fd);

    if (!w.err && log_fn) {
        char line[384];
        snprintf(line, sizeof(line),
            "DIAG_%s_CPU tramo=%u win_ms=%.2f cpu_ms=%.2f hle_ms=%.2f ind_ms=%.2f guest_ms=%.2f "
            "gnm_ms=%.2f sync_ms=%.2f mem_ms=%.2f io_ms=%.2f rest_ms=%.2f "
            "sync_ue3_ms=%.2f sync_gpu_flip_ms=%.2f gnm_submit_ms=%.2f sleep_yield_ms=%.2f ind_calls=%llu",
            tag,
            (unsigned)st->tramo_marked,
            (double)window_ns / 1000000.0,
            (double)cpu_ns / 1000000.0,
            (double)hle_ns / 1000000.0,
            (double)ind_est_ns / 1000000.0,
            (double)guest_ns / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subsys[LIFT_DIAG_SUBSYS_GNM_SUBMIT].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subsys[LIFT_DIAG_SUBSYS_SYNC_THREADS].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subsys[LIFT_DIAG_SUBSYS_MEMORY].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subsys[LIFT_DIAG_SUBSYS_AUDIO_PAD_FS].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subsys[LIFT_DIAG_SUBSYS_REST].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subcat[LIFT_DIAG_SUBCAT_SYNC_UE3].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subcat[LIFT_DIAG_SUBCAT_SYNC_GPU_FLIP].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subcat[LIFT_DIAG_SUBCAT_GNM_SUBMIT].ticks, freq) / 1000000.0,
            (double)lift_diag_ticks_to_ns(st->subcat[LIFT_DIAG_SUBCAT_SLEEP_YIELD].ticks, freq) / 1000000.0,
            (unsigned long long)ind_calls);
        log_fn(line);
    }

    return w.err ? -1 : 0;
}

int lift_diag_main_cpu_dump(const char *json_path, void (*log_fn)(const char *)) {
    return lift_diag_cpu_dump_idx(0, json_path, log_fn);
}

int lift_diag_t21_cpu_dump(const char *json_path, void (*log_fn)(const char *)) {
    return lift_diag_cpu_dump_idx(1, json_path, log_fn);
}

#endif /* LIFT_DIAG_MAIN_CPU */
