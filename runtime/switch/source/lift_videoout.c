#include "lift_async_present.h"
#ifndef LIFT_EXPERIMENT_ASYNC_EARLY_FLIP
#define LIFT_EXPERIMENT_ASYNC_EARLY_FLIP 0
#endif
#ifndef LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
#define LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED 0
#endif
#include "lift_overlap.h"
#include "lift_main_waits.h"
#include <pthread.h>
#include "lift_hle_route.h"
#include "lift_diag.h"
#include "lift_sync.h"
#include "lift_wait_profile.h"
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
#include "lift_videocore_invalidate.h"
#endif
static LiftMutex g_vo_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_VO);
/* libSceVideoOut for the lifted runtime (NRO and AArch64 host bench), outside runtime/bare.
 *
 * host_shim_hit (lift_dispatch.c) offers every HLE name to lift_videoout_dispatch() before
 * hle_dispatch(); what is not handled here keeps going to libc_shims / gnm_driver as before.
 * Model: one port (handle 1), synchronous flips (there is no GPU thread: the PM4 of a submit
 * has already been walked by gnm_driver when the CPU flips), vblank derived from the
 * monotonic clock at 59.94 Hz, and 16 flip labels (u64) that live in guest memory so the
 * WAIT_REG_MEM emitted by sceGnmInsertWaitFlipDone polls a real guest address.
 *
 * Label protocol (shadPS4): RegisterBuffers clears the label of each registered slot; the GPU
 * (EOP flip / WRITE_DATA in the DCB) may write 1 to lock the buffer it is about to show; every
 * flip clears the label of the previously shown buffer, so InsertWaitFlipDone(buf) - wait
 * until label[buf] == 0 - is released one flip later.
 *
 * Adapted from shadPS4 (GPL-2.0-or-later, decision #21):
 *   C:/src/shadPS4/src/core/libraries/videoout/video_out.cpp  (syscall contracts, errors, Mode)
 *   C:/src/shadPS4/src/core/libraries/videoout/driver.cpp     (RegisterBuffers, Flip, labels)
 *   C:/src/shadPS4/src/core/libraries/videoout/video_out.h, buffer.h, videoout_error.h (layouts)
 *   C:/src/shadPS4/src/core/libraries/gnmdriver/gnmdriver.cpp:1185 (sceGnmInsertWaitFlipDone)
 *
 * Still delegated: SetBufferAttribute (gnm_driver), SetFlipRate (libc_shims).  Flip and vblank
 * events and the equeues live in lift_equeue.c: every completed flip calls
 * lift_equeue_trigger_flip(), and vblank events read lift_videoout_vblank_count().
 * RegisterBuffers and SubmitFlip are also forwarded to gnm_driver afterwards so its observation
 * (frame hash, live feed, PM4 ring publication) is kept; gnm_driver's own attr read (a[1]) only
 * feeds its log and VRAM dump size, never our return value. */
#include <stdint.h>

#if defined(__SWITCH__) && defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
extern void lift_pc_sampler_set_wait_site(uint8_t site);
#endif
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef LIFT_VIDEOCORE
#include "lift_videocore_abi.h"
extern int lift_vc_active;
#endif

#ifdef LIFT_VIDEOOUT_TEST
extern uint8_t *guest;
/* Host-test seam: -1 keeps the cap rule. A test sets 0/1 to hold two presents
 * with different early decisions in flight at once (Register/Unregister drain,
 * so buf_count cannot change between two overlapping admissions). */
int lift_videoout_test_early_override = -1;
#define VO_GUEST_SIZE (64ull * 1024ull * 1024ull)
#else
#include "lift_guest_arena.h"
#define VO_GUEST_SIZE LIFT_GUEST_SIZE
#endif

extern uint64_t hle_dispatch(const char *name, const uint64_t *a);
extern int me1_gnm_dispatch(const char *name, const uint64_t *a, uint64_t *ret);
extern void lift_equeue_trigger_flip(int32_t handle, uint64_t flip_arg);
#include "lift_g3_trace.h"
#if OVERLAP_TRACE || ME1_G3_TRACE
extern void lift_equeue_trace_trigger_flip(int32_t handle, uint64_t flip_arg, uint64_t admit_ticks);
extern uint64_t lift_overlap_trace_begin(void);
extern uint64_t lift_overlap_trace_main_begin(void);
extern void lift_overlap_trace_pm4(uint64_t start, int label);
extern void lift_overlap_trace_vo_buffers(int count, int num);
extern void lift_overlap_trace_vo_submit(int64_t arg, int pending);
extern void lift_overlap_trace_flip_end(uint64_t start, int eop, int success);
#define VO_TRIGGER_FLIP(handle, arg, admit) lift_equeue_trace_trigger_flip(handle, arg, admit)
#else
#define VO_TRIGGER_FLIP(handle, arg, admit) lift_equeue_trigger_flip(handle, arg)
#endif
extern void me1_yield(void);
extern void lift_pm4_resume(void) __attribute__((weak));
extern void lift_render_flip(int32_t buffer_index, int64_t flip_arg) __attribute__((weak));   /* lift_render_job.c */
extern void lift_render_set_flip_addr(uint64_t addr) __attribute__((weak));
extern void lift_render_flip_at(int32_t index,int64_t arg,uint64_t addr) __attribute__((weak));
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP || LIFT_PRESENT_TRACE
/* T4098: lock-free publication watermark of the renderer queue. Weak: without the
 * backend (or on host tests) UINT64_MAX keeps the pre-T4098 "wait what is pending". */
extern uint64_t lift_vc_presentation_generation(void) __attribute__((weak));
#endif
#ifndef ME1_F3_OCCL_STALE
#define ME1_F3_OCCL_STALE 0
#endif
volatile uint32_t g_f3_occl_stale_active = 0;
#ifndef ME1_OCCL_NO_WAIT
#define ME1_OCCL_NO_WAIT 0
#endif
volatile uint32_t g_me1_occl_no_wait_active = 0;
#if ME1_OCCL_NO_WAIT
uint64_t g_me1_occl_no_wait_stats[5] = {0, 0, 0, 0, 0};
void lift_c2_take_occl_no_wait_stats(uint64_t *hit, uint64_t *vis, uint64_t *occl, uint64_t *no_hist, uint64_t *fb_q0) {
    if (hit)     *hit     = __atomic_exchange_n(&g_me1_occl_no_wait_stats[0], 0ull, __ATOMIC_RELAXED);
    if (vis)     *vis     = __atomic_exchange_n(&g_me1_occl_no_wait_stats[1], 0ull, __ATOMIC_RELAXED);
    if (occl)    *occl    = __atomic_exchange_n(&g_me1_occl_no_wait_stats[2], 0ull, __ATOMIC_RELAXED);
    if (no_hist) *no_hist = __atomic_exchange_n(&g_me1_occl_no_wait_stats[3], 0ull, __ATOMIC_RELAXED);
    if (fb_q0)   *fb_q0   = __atomic_exchange_n(&g_me1_occl_no_wait_stats[4], 0ull, __ATOMIC_RELAXED);
}
#define NW_USLEEP_SLOTS 32u
typedef struct {
    uint64_t rip;
    uint64_t calls;
    uint64_t ns;
} NwUsleepSlot;
static LiftMutex g_nw_usleep_lock = LIFT_MUTEX_INITIALIZER(LIFT_LOCK_VO);
static NwUsleepSlot g_nw_usleep_slots[NW_USLEEP_SLOTS];
void lift_c2_record_usleep_caller(uint64_t rip, uint64_t dt_ns) {
    lift_mutex_lock(&g_nw_usleep_lock);
    uint32_t free_idx = NW_USLEEP_SLOTS;
    for (uint32_t i = 0; i < NW_USLEEP_SLOTS; ++i) {
        if (g_nw_usleep_slots[i].rip == rip && g_nw_usleep_slots[i].calls > 0) {
            g_nw_usleep_slots[i].calls += 1;
            g_nw_usleep_slots[i].ns += dt_ns;
            lift_mutex_unlock(&g_nw_usleep_lock);
            return;
        }
        if (free_idx == NW_USLEEP_SLOTS && g_nw_usleep_slots[i].calls == 0) {
            free_idx = i;
        }
    }
    uint32_t idx = (free_idx < NW_USLEEP_SLOTS) ? free_idx : (NW_USLEEP_SLOTS - 1u);
    if (free_idx == NW_USLEEP_SLOTS) {
        g_nw_usleep_slots[idx].rip = ~0ull;
        g_nw_usleep_slots[idx].calls += 1;
        g_nw_usleep_slots[idx].ns += dt_ns;
    } else {
        g_nw_usleep_slots[idx].rip = rip;
        g_nw_usleep_slots[idx].calls = 1;
        g_nw_usleep_slots[idx].ns = dt_ns;
    }
    lift_mutex_unlock(&g_nw_usleep_lock);
}
void lift_c2_take_usleep_top(uint64_t *rips, uint64_t *calls, uint64_t *ns, uint32_t max_out, uint32_t *out_n) {
    NwUsleepSlot snap[NW_USLEEP_SLOTS];
    lift_mutex_lock(&g_nw_usleep_lock);
    memcpy(snap, g_nw_usleep_slots, sizeof(snap));
    memset(g_nw_usleep_slots, 0, sizeof(g_nw_usleep_slots));
    lift_mutex_unlock(&g_nw_usleep_lock);
    uint32_t n = 0;
    for (uint32_t i = 0; i < NW_USLEEP_SLOTS; ++i) {
        if (snap[i].calls > 0) {
            if (i != n) snap[n] = snap[i];
            ++n;
        }
    }
    for (uint32_t i = 0; i < n && i < max_out; ++i) {
        uint32_t best = i;
        for (uint32_t j = i + 1; j < n; ++j) {
            if (snap[j].ns > snap[best].ns) best = j;
        }
        if (best != i) {
            NwUsleepSlot tmp = snap[i];
            snap[i] = snap[best];
            snap[best] = tmp;
        }
        if (rips)  rips[i]  = snap[i].rip;
        if (calls) calls[i] = snap[i].calls;
        if (ns)    ns[i]    = snap[i].ns;
    }
    if (out_n) *out_n = (n < max_out) ? n : max_out;
}
#endif
#ifndef ME1_F3_OCCL_LATENCY1
#define ME1_F3_OCCL_LATENCY1 0
#endif
#ifndef ME1_F3_OCCL_DIAG_NO_EARLY_FLIP
#define ME1_F3_OCCL_DIAG_NO_EARLY_FLIP 0
#endif
volatile uint32_t g_f3_occl_latency1_active = 0;
volatile uint32_t g_f3_flip_gen = 0;
#if ME1_F3_OCCL_LATENCY1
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
extern F3OcclLatency1Stats g_f3_occl_stats;
extern void f3_occl_lat1_take_v2f_diag(uint32_t *out_calls, float *out_min, float *out_max,
                                       float *out_first, float *out_last, uint32_t *out_chg,
                                       uint32_t *out_same, float *out_rcx898, uint32_t *out_rcx_ok);
extern void lift_session_log_line(const char *line);
static void f3_occl_log_telemetry_every_60(void) {
    if (__atomic_load_n(&g_f3_occl_latency1_active, __ATOMIC_RELAXED) == 0) {
        return;
    }
    static uint32_t s_f3_occl_telem_flips = 0;
    uint32_t n = __atomic_fetch_add(&s_f3_occl_telem_flips, 1u, __ATOMIC_RELAXED) + 1u;
    if ((n % 60u) != 0u) {
        return;
    }
    uint32_t v2f_n = 0, s0_chg = 0, s0_same = 0, rcx_ok = 0;
    float s0_min = 0.0f, s0_max = 0.0f, s0_first = 0.0f, s0_last = 0.0f, rcx898 = 0.0f;
    f3_occl_lat1_take_v2f_diag(&v2f_n, &s0_min, &s0_max, &s0_first, &s0_last,
                               &s0_chg, &s0_same, &rcx898, &rcx_ok);
    char line[960];
    snprintf(line, sizeof(line),
             "f3_occl_lat1: calls=%u ready_hit=%u ready_zero=%u not_ready=%u forced=%u retained_wrap=%u retained_inline=%u swept=%u in_flight=%u max_in_flight=%u exit_flag=%u exit_bwait0=%u exit_ready_fast=%u exit_caller=%u exit_hist=%u cur_cached=%u cur_bit63=%u delegate_real=%u enter_total=%u enter_e7aa72=%u enter_1468400=%u fn1231250=%u fn1237d2d=%u fn1494da4=%u fn13f580_1495167=%u ret_occl=%u real_ret0=%u real_ret1_px0=%u real_ret1_px_pos=%u neg_wrap=%u pos_small=%u v2f_n=%u s0_min=%.6f s0_max=%.6f s0_first=%.6f s0_last=%.6f s0_chg=%u s0_same=%u rcx898=%.6f rcx_ok=%u",
             __atomic_load_n(&g_f3_occl_stats.calls, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.ready_hit, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.ready_zero, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.not_ready, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.forced, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.retained_wrap, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.retained_inline, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.swept, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.in_flight, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.max_in_flight, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.exit_flag, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.exit_bwait0, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.exit_ready_fast, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.exit_caller, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.exit_hist, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.cur_cached, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.cur_bit63, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.delegate_real, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.enter_total, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.enter_ret_e7aa72, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.enter_1468400, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.fn1231250_total, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.fn1231250_ret_1237d2d, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.fn1231250_ret_1494da4, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.fn13f580_ret_1495167, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.ret_occl, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.real_ret0, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.real_ret1_px0, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.real_ret1_px_pos, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.neg_wrap, __ATOMIC_RELAXED),
             __atomic_load_n(&g_f3_occl_stats.pos_small, __ATOMIC_RELAXED),
             v2f_n, s0_min, s0_max, s0_first, s0_last, s0_chg, s0_same, rcx898, rcx_ok);
    fprintf(stderr, "%s\n", line);
    lift_session_log_line(line);
}
#endif
#ifndef ME1_ORBIS_RHI_POC
#define ME1_ORBIS_RHI_POC 0
#endif
#if ME1_ORBIS_RHI_POC
extern void orbis_rhi_poc_on_flip(void);
#endif
#ifndef ME1_ORBIS_RHI_B0_TRACE
#define ME1_ORBIS_RHI_B0_TRACE 0
#endif
#if ME1_ORBIS_RHI_B0_TRACE
extern void orbis_rhi_b0_on_flip(void);
#endif
#if (LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED) || ME1_F3_OCCL_DIAG_NO_EARLY_FLIP
extern int lift_tanda_is_normandy_bench_ready(void);
#endif
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
static int g_early_flip_latched;
#endif
#ifndef LIFT_EARLYFLIP_VO_ON_CP_DONE
#define LIFT_EARLYFLIP_VO_ON_CP_DONE 0
#endif
#ifndef LIFT_EARLYFLIP_C2
#define LIFT_EARLYFLIP_C2 0
#endif
#if LIFT_EARLYFLIP_C2
extern uint64_t lift_vc_enqueue_present_fifo(uint32_t buffer_index, uint64_t wait_generation) __attribute__((weak));
extern void lift_vc_c2_wait_present_tick(void) __attribute__((weak));
static int g_c2_early_flip_active;
static uint64_t g_c2_wait_a_ns;
static uint64_t g_c2_wait_a_max_ns;
static uint64_t g_c2_tr_labels;
static uint64_t g_c2_vo_inflight_max;
static uint64_t g_c2_flip_notify_ns;
static uint64_t g_c2_flip_to_submit_ns;
static uint64_t g_c2_flip_to_submit_cnt;
int lift_c2_early_flip_active(void) {
    return __atomic_load_n(&g_c2_early_flip_active, __ATOMIC_ACQUIRE);
}
void lift_c2_note_translator_label(void) {
    __atomic_fetch_add(&g_c2_tr_labels, 1u, __ATOMIC_RELAXED);
}
static uint64_t vo_now_ns(void);
void lift_c2_note_first_submit(void) {
    uint64_t t0 = __atomic_load_n(&g_c2_flip_notify_ns, __ATOMIC_ACQUIRE);
    if (t0 && __atomic_compare_exchange_n(&g_c2_flip_notify_ns, &t0, 0ull, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        uint64_t now = vo_now_ns();
        if (now >= t0) {
            __atomic_fetch_add(&g_c2_flip_to_submit_ns, now - t0, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_c2_flip_to_submit_cnt, 1u, __ATOMIC_RELAXED);
        }
    }
}
void lift_c2_take_stats(uint64_t *wait_a_ns, uint64_t *wait_a_max_ns, uint64_t *tr_labels,
                        uint64_t *vo_inflight_max, uint64_t *flip_submit_ns, uint64_t *flip_submit_cnt) {
    if (wait_a_ns) *wait_a_ns = __atomic_exchange_n(&g_c2_wait_a_ns, 0ull, __ATOMIC_RELAXED);
    if (wait_a_max_ns) *wait_a_max_ns = __atomic_exchange_n(&g_c2_wait_a_max_ns, 0ull, __ATOMIC_RELAXED);
    if (tr_labels) *tr_labels = __atomic_exchange_n(&g_c2_tr_labels, 0ull, __ATOMIC_RELAXED);
    if (vo_inflight_max) *vo_inflight_max = __atomic_exchange_n(&g_c2_vo_inflight_max, 0ull, __ATOMIC_RELAXED);
    if (flip_submit_ns) *flip_submit_ns = __atomic_exchange_n(&g_c2_flip_to_submit_ns, 0ull, __ATOMIC_RELAXED);
    if (flip_submit_cnt) *flip_submit_cnt = __atomic_exchange_n(&g_c2_flip_to_submit_cnt, 0ull, __ATOMIC_RELAXED);
}
extern void lift_session_log_line(const char *line) __attribute__((weak));
static uint32_t g_c2_t21_wait = 0;
static uint64_t g_c2_vo_labels_guest = 0;
static int32_t g_c2_vo_buf_count = 0;
static int32_t g_c2_vo_async_inflight = 0;
static uint32_t g_c2_vo_async_mask = 0;
/* Time the flipping guest thread spends in each wait: 1 previous flip, 2 GPU tick of the previous
 * present, 3 equeue, 4 early slice hand-off, 5 submit, 6 polling sleep (the engine's wait for
 * occlusion queries). Other threads also wait on equeues; only the thread that flips is counted. */
#define C2_T21_SITES 7u
static uint64_t g_c2_t21_ns[C2_T21_SITES];
static _Thread_local int c2_is_flip_thread;
static _Thread_local uint32_t c2_wait_site;
static _Thread_local uint64_t c2_wait_t0;
void lift_c2_set_t21_wait(uint32_t state) {
    if (!c2_is_flip_thread) return;
    const uint64_t now = vo_now_ns();
    if (c2_wait_site && c2_wait_site < C2_T21_SITES && now > c2_wait_t0)
        __atomic_fetch_add(&g_c2_t21_ns[c2_wait_site], now - c2_wait_t0, __ATOMIC_RELAXED);
    c2_wait_site = state;
    c2_wait_t0 = now;
    __atomic_store_n(&g_c2_t21_wait, state, __ATOMIC_RELEASE);
}
void lift_c2_take_t21_waits(uint64_t *out, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i)
        out[i] = i < C2_T21_SITES ? __atomic_exchange_n(&g_c2_t21_ns[i], 0ull, __ATOMIC_RELAXED) : 0ull;
}
#if ME1_OCCL_NO_WAIT
int lift_c2_is_flip_thread(void) {
    return c2_is_flip_thread;
}
#endif
uint32_t lift_c2_get_t21_wait(void) {
    return __atomic_load_n(&g_c2_t21_wait, __ATOMIC_ACQUIRE);
}
/* The engine gives each frame 10 ms in total to wait for occlusion answers (GetRenderQueryResult and
 * its inline copy read these two doubles). Past that it draws everything it asked about. Overlapped
 * frames answer later, so one slow frame runs out of time, draws ~70 % more, answers later still and
 * stays there (p446: 39.5 <-> 59 ms with the same view). The real answer always arrives; let it wait. */
#define C2_OCCL_LIMIT_STOCK 0.01
#define C2_OCCL_LIMIT_OVERLAP 0.1
static void c2_raise_occlusion_limit(void) {
    static const uint64_t at[2] = {0x1d5ca10u, 0x1d5c8b8u};
    unsigned raised = 0;
    for (unsigned i = 0; i < 2u; ++i) {
        double v;
        memcpy(&v, guest + at[i], sizeof v);
        if (v != C2_OCCL_LIMIT_STOCK) continue;
        v = C2_OCCL_LIMIT_OVERLAP;
        memcpy(guest + at[i], &v, sizeof v);
        ++raised;
    }
    char line[96];
    snprintf(line, sizeof(line), "C2_OCCL_LIMIT raised=%u/2 from_ms=10 to_ms=100", raised);
    if (lift_session_log_line) lift_session_log_line(line);
}
static void vo_c2_log_fail(const char *where, int32_t index, int64_t err) {
    char line[192];
    snprintf(line, sizeof(line), "C2_PRESENT_FAIL where=%s index=%d err=0x%llx",
             where, (int)index, (unsigned long long)(uint64_t)err);
    fprintf(stderr, "%s\n", line);
    if (lift_session_log_line) lift_session_log_line(line);
}
#endif

/* T4052: present/async checkpoints. OFF by default: the macro expands to nothing,
 * so the flip path pays no terminal I/O; diagnostic variants rebuild with
 * -DLIFT_PRESENT_TRACE=1 to leave the last reached checkpoint in terminal.log. */
#ifndef LIFT_PRESENT_TRACE
#define LIFT_PRESENT_TRACE 0
#endif
#if LIFT_PRESENT_TRACE
extern void lift_terminal_values(const char*,uint64_t,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern int me1_current_slot(void) __attribute__((weak));
extern uint64_t lift_async_present_wait_generation(void) __attribute__((weak));
#define PRESENT_TRACE(name,a,b,c,d) do{ if(lift_terminal_values)lift_terminal_values((name),(uint64_t)(a),(uint64_t)(b),(uint64_t)(c),(uint64_t)(d)); }while(0)
static inline uint32_t present_slot_value(void){int s=me1_current_slot?me1_current_slot():-1;return s<0?UINT32_MAX:(uint32_t)s;}
#define PRESENT_SLOT() present_slot_value()
static uint64_t present_frame_seq;
uint64_t lift_present_frame(void){return __atomic_load_n(&present_frame_seq,__ATOMIC_RELAXED);}
static inline void present_frame_advance(void){__atomic_add_fetch(&present_frame_seq,1,__ATOMIC_RELAXED);}
static _Thread_local unsigned g_vo_flip_call_op;
static inline uint64_t vo_trace_pair(uint32_t hi,uint32_t lo){return ((uint64_t)hi<<32)|(uint64_t)lo;}
#define VO_REG_FAIL(err) do { uint64_t _ve = (err); PRESENT_TRACE("present_vo_register_err", vo_trace_pair(PRESENT_SLOT(), (uint32_t)(int32_t)RDI), vo_trace_pair((uint32_t)start, (uint32_t)num), vo_trace_pair((uint32_t)vo.buf_count, (uint32_t)vo.async_inflight), vo_trace_pair(LIFT_OP_sceVideoOutRegisterBuffers, (uint32_t)_ve)); return _ve; } while (0)
#define VO_UNREG_FAIL(gval, err) do { uint64_t _ve = (err); PRESENT_TRACE("present_vo_unregister_err", vo_trace_pair(PRESENT_SLOT(), (uint32_t)(int32_t)RDI), vo_trace_pair((uint32_t)(gval), 0u), vo_trace_pair((uint32_t)vo.buf_count, (uint32_t)vo.async_inflight), vo_trace_pair(LIFT_OP_sceVideoOutUnregisterBuffers, (uint32_t)_ve)); return _ve; } while (0)
#define VO_FLIP_FAIL(err) do { uint64_t _ve = (err); PRESENT_TRACE("present_vo_flip_err", vo_trace_pair(PRESENT_SLOT(), (uint32_t)handle), vo_trace_pair((uint32_t)index, (uint32_t)vo.buf_count), vo_trace_pair(g_vo_flip_call_op, (uint32_t)vo.async_inflight), vo_trace_pair((uint32_t)eop, (uint32_t)_ve)); return _ve; } while (0)
#define VO_GNM_SKIP(h, val) do { uint64_t _vr = (val); PRESENT_TRACE("present_vo_flip_skip", vo_trace_pair(PRESENT_SLOT(), (uint32_t)(h)), vo_trace_pair(UINT32_MAX, (uint32_t)vo.buf_count), vo_trace_pair(g_vo_flip_call_op, (uint32_t)vo.async_inflight), _vr); return _vr; } while (0)
#else
#define PRESENT_TRACE(name,a,b,c,d) ((void)0)
#define PRESENT_SLOT() (-1)
static inline void present_frame_advance(void){}
#define VO_REG_FAIL(err) return (err)
#define VO_UNREG_FAIL(gval, err) return (err)
#define VO_FLIP_FAIL(err) return (err)
#define VO_GNM_SKIP(h, val) return (val)
#endif

/* shim_args layout (trampoline.S): a[0..7] = RAX RBX RCX RDX RSI RDI RBP RSP, a[10]/a[11] = R8/R9 */
#define RDI (a[5])
#define RSI (a[4])
#define RDX (a[3])
#define RCX (a[2])
#define R8  (a[10])
#define R9  (a[11])

#define VO_OK 0u
#define VO_E_INVALID_VALUE        0x80290001u
#define VO_E_INVALID_ADDRESS      0x80290002u
#define VO_E_INVALID_PITCH        0x80290004u
#define VO_E_INVALID_TILING_MODE  0x80290007u
#define VO_E_INVALID_ASPECT_RATIO 0x80290008u
#define VO_E_RESOURCE_BUSY        0x80290009u
#define VO_E_INVALID_INDEX        0x8029000Au
#define VO_E_INVALID_HANDLE       0x8029000Bu
#define VO_E_NO_EMPTY_SLOT        0x8029000Fu
#define VO_E_SLOT_OCCUPIED        0x80290010u
#define VO_E_ENOMEM               0x8029100Cu

#define VO_BUFFERS 16
#define VO_GROUPS 4
#define VO_ATTR_SIZE 40u                 /* BufferAttribute: 8 x u32 + u64 (buffer.h) */
#define VO_VBLANK_NS 16683350ull         /* 59.94 Hz */
#define VO_WIDTH 1920
#define VO_HEIGHT 1080

static struct {
    int open;
    uint64_t labels;                     /* guest address of u64 labels[16] */
    int32_t slot_group[VO_BUFFERS];
    uint64_t slot_addr[VO_BUFFERS];
    uint8_t group_used[VO_GROUPS];
    uint8_t group_attr[VO_GROUPS][VO_ATTR_SIZE];
    int32_t prev_index;
    int32_t buf_count;
    int32_t async_inflight;
    uint32_t async_inflight_mask;
    int32_t async_early_notify;
    int32_t flip_rate;
    uint64_t t0_ns;
    /* FlipStatus */
    uint64_t flip_count, flip_process_time, flip_tsc, submit_tsc;
    int64_t flip_arg;
    int32_t gc_queue_num, flip_pending_num, current_buffer;
} vo;

static uint64_t vo_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static uint64_t vo_tsc(void) {
#if defined(LIFT_VIDEOOUT_TEST)
    extern uint64_t lift_videoout_test_tsc(void);
    return lift_videoout_test_tsc();
#elif defined(__aarch64__)
    uint64_t c;
#ifdef ME1_HOST_BENCH
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c));  /* qemu-user traps CNTPCT_EL0 */
#else
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));  /* same counter as sceKernelReadTsc; CNTVCT kills the NRO */
#endif
    return c;
#else
    return vo_now_ns();
#endif
}
uint64_t lift_videoout_tsc(void) { return vo_tsc(); }
static uint64_t vo_vblank_count(void) {
    return vo.open ? (vo_now_ns() - vo.t0_ns) / VO_VBLANK_NS : 0;
}

static int gok(uint64_t p, uint64_t n) { return p && p < VO_GUEST_SIZE && n <= VO_GUEST_SIZE - p; }
#if LIFT_EARLYFLIP_C2
void lift_c2_vo_diag_snapshot(int32_t *inflight, uint32_t *mask, int32_t *buf_count,
                              uint64_t *labels_out, int max_labels) {
    if (inflight) *inflight = __atomic_load_n(&g_c2_vo_async_inflight, __ATOMIC_ACQUIRE);
    if (mask) *mask = __atomic_load_n(&g_c2_vo_async_mask, __ATOMIC_ACQUIRE);
    int32_t bc = __atomic_load_n(&g_c2_vo_buf_count, __ATOMIC_ACQUIRE);
    if (buf_count) *buf_count = bc;
    uint64_t lguest = __atomic_load_n(&g_c2_vo_labels_guest, __ATOMIC_ACQUIRE);
    if (labels_out && max_labels > 0) {
        int n = (bc > 0 && bc < max_labels) ? bc : (bc >= max_labels ? max_labels : 0);
        for (int i = 0; i < max_labels; i++) labels_out[i] = 0;
        if (lguest && gok(lguest, 8u * (unsigned)VO_BUFFERS)) {
            for (int i = 0; i < n; i++) {
                labels_out[i] = __atomic_load_n((uint64_t *)(void *)(guest + lguest + 8u * (unsigned)i), __ATOMIC_ACQUIRE);
            }
        }
    }
}
#endif
static void put32(uint64_t p, uint32_t v) { memcpy(guest + p, &v, 4); }
static void put64(uint64_t p, uint64_t v) { memcpy(guest + p, &v, 8); }
static uint32_t get32(uint64_t p) { uint32_t v; memcpy(&v, guest + p, 4); return v; }
static uint64_t get64(uint64_t p) { uint64_t v; memcpy(&v, guest + p, 8); return v; }
static void label_set(int i, uint64_t v) { if (vo.labels) { __atomic_store_n((uint64_t *)(void *)(guest+vo.labels+8u*(unsigned)i),v,__ATOMIC_RELEASE);lift_overlap_event(OV_LABEL,((uint64_t)(unsigned)i<<32)|v);G3(LABEL, i, v, (uintptr_t)(guest+vo.labels+8u*(unsigned)i), 0, 0); } }

static int port_ok(uint64_t handle) { return vo.open && (int32_t)handle == 1; }
int lift_videoout_port_ok(int32_t handle) {
 lift_mutex_lock(&g_vo_lock); int ok=port_ok((uint64_t)(uint32_t)handle);
 lift_mutex_unlock(&g_vo_lock); return ok;
}
uint64_t lift_videoout_vblank_count(void) {
 lift_mutex_lock(&g_vo_lock); uint64_t count=vo_vblank_count();
 lift_mutex_unlock(&g_vo_lock); return count;
}
int lift_videoout_label_pending(uint64_t addr) {
    if (!lift_mutex_try_lock(&g_vo_lock)) {
        lift_overlap_dependency(OV_VO_BEGIN);
        LiftMainWaitsScope mw = {0};
        lift_main_waits_enter(&mw, LIFT_MW_VO);
        lift_mutex_lock(&g_vo_lock);
        lift_main_waits_leave(&mw);
        lift_overlap_event(OV_VO_END, 0);
    }
    int pending=0;
    if(vo.open && vo.labels && addr>=vo.labels && addr<vo.labels+8u*VO_BUFFERS && ((addr-vo.labels)&7u)==0){
        int idx=(int)((addr-vo.labels)/8u);
        if(idx==vo.prev_index || (lift_async_present_enabled() && (vo.async_inflight_mask & (1u<<(unsigned)idx)))){
            pending=__atomic_load_n((uint64_t *)(void *)(guest+addr),__ATOMIC_ACQUIRE) != 0;
        }
    }
    lift_mutex_unlock(&g_vo_lock);if(pending)lift_overlap_label_dependency(addr);return pending;
}

static void reset_port(void) {
    uint64_t labels = vo.labels;
    memset(&vo, 0, sizeof vo);
    vo.labels = labels;                  /* the guest block is reused on the next Open */
    for (int i = 0; i < VO_BUFFERS; i++) vo.slot_group[i] = -1;
    vo.prev_index = -1;
    vo.current_buffer = -1;
    vo.flip_arg = -1;
    if (labels) for(int i=0;i<VO_BUFFERS;i++) label_set(i,0);
}

static void vo_recount_buffers(void) {
    int32_t count = 0;
    for (int i = 0; i < VO_BUFFERS; i++) if (vo.slot_group[i] != -1) count++;
    __atomic_store_n(&vo.buf_count, count, __ATOMIC_RELEASE);
#if LIFT_EARLYFLIP_C2
    __atomic_store_n(&g_c2_vo_buf_count, count, __ATOMIC_RELEASE);
#endif
}

int lift_videoout_buf_count(void) {
    return __atomic_load_n(&vo.buf_count, __ATOMIC_ACQUIRE);
}

/* sceVideoOutOpen(userId, busType, index, param) -> handle */
static uint64_t vo_open(const uint64_t *a) {
    if ((int32_t)RSI != 0 || (int32_t)RDX != 0) return VO_E_INVALID_VALUE;   /* main bus, index 0 */
    if (vo.open) return VO_E_RESOURCE_BUSY;
    if (!vo.labels) {
        uint64_t m[38] = {0};
        m[5] = 8u * VO_BUFFERS;                                             /* malloc(128) */
        extern int lift_heap_dispatch(const char *, const uint64_t *, uint64_t *) __attribute__((weak));
        uint64_t p;
        /* one heap only: with lift_heap.c linked, bare's malloc must not hand out the same region */
        if (!(lift_heap_dispatch && lift_heap_dispatch("malloc", m, &p))) p = hle_dispatch("malloc", m);
        if (!gok(p, 8u * VO_BUFFERS)) return VO_E_ENOMEM;
        vo.labels = p;
    }
#if LIFT_EARLYFLIP_C2
    __atomic_store_n(&g_c2_vo_labels_guest, vo.labels, __ATOMIC_RELEASE);
#endif
    reset_port();
    vo.open = 1;
    vo.t0_ns = vo_now_ns();
    LIFT_DIAG_PRINTF("[vo2] Open handle=1 labels=0x%llx\n", (unsigned long long)vo.labels);
    return 1;
}

/* sceVideoOutRegisterBuffers(handle, startIndex, addresses, bufferNum, attribute) -> group */
static uint64_t vo_register(const uint64_t *a) {
    uint64_t addrs = RDX, attr = R8;
    int32_t start = (int32_t)RSI, num = (int32_t)RCX;
    if (!addrs || !attr) VO_REG_FAIL(VO_E_INVALID_ADDRESS);
    if (!port_ok(RDI)) VO_REG_FAIL(VO_E_INVALID_HANDLE);
    int g = 0;
    while (g < VO_GROUPS && vo.group_used[g]) g++;
    if (g >= VO_GROUPS) VO_REG_FAIL(VO_E_NO_EMPTY_SLOT);
    if (start < 0 || num < 0 || start + num > VO_BUFFERS) VO_REG_FAIL(VO_E_INVALID_VALUE);
    if (!gok(attr, VO_ATTR_SIZE) || (num && !gok(addrs, 8ull * (unsigned)num))) VO_REG_FAIL(VO_E_INVALID_ADDRESS);
    for (int i = start; i < start + num; i++) if (vo.slot_group[i] != -1) VO_REG_FAIL(VO_E_SLOT_OCCUPIED);
    /* attr: pixel_format, tiling_mode, aspect_ratio, width, height, pitch, option, reserved0, reserved1 */
    uint32_t tiling = get32(attr + 4), aspect = get32(attr + 8), width = get32(attr + 12);
    uint32_t pitch = get32(attr + 20), res0 = get32(attr + 28);
    uint64_t res1 = get64(attr + 32);
    if (res0 || res1) VO_REG_FAIL(VO_E_INVALID_VALUE);
    if (aspect) VO_REG_FAIL(VO_E_INVALID_ASPECT_RATIO);
    if (width > pitch) VO_REG_FAIL(VO_E_INVALID_PITCH);
    if (tiling > 1) VO_REG_FAIL(VO_E_INVALID_TILING_MODE);
    memcpy(vo.group_attr[g], guest + attr, VO_ATTR_SIZE);
    vo.group_used[g] = 1;
    for (int i = 0; i < num; i++) {
        vo.slot_group[start + i] = g;
        vo.slot_addr[start + i] = get64(addrs + 8u * (unsigned)i);
        label_set(start + i, 0);        /* registering resets the flip label */
    }
    vo_recount_buffers();
#if OVERLAP_TRACE
    lift_overlap_trace_vo_buffers(vo.buf_count, num);
#endif
    for (int i = 0; i < num; i++) {
        LIFT_DIAG_PRINTF("[vo2] RegisterBuffers slot=%d addr=0x%llx group=%d %ux%u pitch=%u buf_count=%d\n", start + i,
               (unsigned long long)vo.slot_addr[start + i], g, width, get32(attr + 16), pitch, vo.buf_count);
    }
#if LIFT_PRESENT_TRACE
    PRESENT_TRACE("present_vo_register",
                  vo_trace_pair(PRESENT_SLOT(), (uint32_t)(int32_t)RDI),
                  vo_trace_pair((uint32_t)start, (uint32_t)num),
                  vo_trace_pair((uint32_t)vo.buf_count, (uint32_t)vo.async_inflight),
                  vo_trace_pair(LIFT_OP_sceVideoOutRegisterBuffers, (uint32_t)g));
#endif
#ifdef LIFT_VIDEOCORE
    if (__atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE)) {
        LiftVcBufferAttr vc_attr = {get32(attr), tiling, width, get32(attr + 16), pitch};
        uint64_t addresses[VO_BUFFERS];
        memcpy(addresses,&vo.slot_addr[start],(size_t)num*sizeof(addresses[0]));
        int32_t buf_count = vo.buf_count;
        lift_mutex_unlock(&g_vo_lock);
        lift_sync_assert_unlocked();
#ifdef LIFT_PROFILE_ME2
        {
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            if (me2_rlog_line) {
                char vbuf[224];
                snprintf(vbuf, sizeof vbuf, "ME2_VC_REG_ENTER start=%d num=%d fmt=0x%x tiling=%u %ux%u pitch=%u addr0=0x%llx",
                         start, num, vc_attr.pixel_format, tiling,
                         width, vc_attr.height, pitch,
                         (unsigned long long)(num > 0 ? addresses[0] : 0));
                me2_rlog_line(vbuf);
            }
        }
#endif
        int rc=lift_vc_register_buffers((uint32_t)start,(uint32_t)num,addresses,&vc_attr);
#ifdef LIFT_PROFILE_ME2
        {
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            if (me2_rlog_line) {
                char vbuf[160];
                snprintf(vbuf, sizeof vbuf, "ME2_VC_REG_EXIT start=%d num=%d buf_count=%d rc=%d",
                         start, num, buf_count, rc);
                me2_rlog_line(vbuf);
            }
        }
#endif
        fprintf(stderr,"LIFT_VC_REGISTER start=%d count=%d buf_count=%d rc=%d\n",start,num,buf_count,rc);
        lift_mutex_lock(&g_vo_lock);
    }
#endif
    return (uint64_t)g;
}

/* sceVideoOutUnregisterBuffers(handle, attributeIndex) */
static uint64_t vo_unregister(const uint64_t *a) {
    if (!port_ok(RDI)) VO_UNREG_FAIL((int32_t)RSI, VO_E_INVALID_HANDLE);
    int32_t g = (int32_t)RSI;
    if (g < 0 || g >= VO_GROUPS || !vo.group_used[g]) VO_UNREG_FAIL(g, VO_E_INVALID_VALUE);
    vo.group_used[g] = 0;
#if LIFT_PRESENT_TRACE
    uint32_t unreg_mask = 0;
    for (int i = 0; i < VO_BUFFERS; i++) if (vo.slot_group[i] == g) {
        vo.slot_group[i] = -1;
        unreg_mask |= (1u << (unsigned)i);
    }
#else
    for (int i = 0; i < VO_BUFFERS; i++) if (vo.slot_group[i] == g) vo.slot_group[i] = -1;
#endif
    vo_recount_buffers();
#if LIFT_PRESENT_TRACE
    PRESENT_TRACE("present_vo_unregister",
                  vo_trace_pair(PRESENT_SLOT(), (uint32_t)(int32_t)RDI),
                  vo_trace_pair((uint32_t)g, unreg_mask),
                  vo_trace_pair((uint32_t)vo.buf_count, (uint32_t)vo.async_inflight),
                  vo_trace_pair(LIFT_OP_sceVideoOutUnregisterBuffers, (uint32_t)VO_OK));
#endif
    return VO_OK;
}

/* sceVideoOutSubmitChangeBufferAttribute(handle, attributeIndex, attribute) */
static uint64_t vo_change_attr(const uint64_t *a) {
    if (!port_ok(RDI)) return VO_E_INVALID_HANDLE;
    int32_t g = (int32_t)RSI;
    uint64_t attr = RDX;
    if (g < 0 || g >= VO_GROUPS || !vo.group_used[g] || !gok(attr, VO_ATTR_SIZE)) return VO_E_INVALID_VALUE;
    memcpy(vo.group_attr[g], guest + attr, VO_ATTR_SIZE);
#ifdef LIFT_VIDEOCORE
    if (__atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE)) {
        LiftVcBufferAttr vc_attr = {get32(attr), get32(attr+4), get32(attr+12), get32(attr+16), get32(attr+20)};
        uint32_t indices[VO_BUFFERS],count=0;
        uint64_t addresses[VO_BUFFERS];
        for (int i=0;i<VO_BUFFERS;i++) if (vo.slot_group[i]==g) {
            indices[count]=(uint32_t)i; addresses[count++]=vo.slot_addr[i];
        }
        lift_mutex_unlock(&g_vo_lock);
        lift_sync_assert_unlocked();
        for (uint32_t i=0;i<count;i++) {
            int rc=lift_vc_register_buffers(indices[i],1,&addresses[i],&vc_attr);
            fprintf(stderr,"LIFT_VC_REGISTER start=%u count=1 rc=%d\n",indices[i],rc);
        }
        lift_mutex_lock(&g_vo_lock);
    }
#endif
    return VO_OK;
}

static LiftCond g_vo_async_cv;
static int g_vo_async_cv_init;
static int async_failed;
static void async_cp_done(const LiftAsyncPresent *p,int rc) {
 uint64_t frame=0;
 lift_mutex_lock(&g_vo_lock);
 /* T4091: the early decision belongs to the request, not to the port. With more
  * than one present in flight the completion of request A must not read the flag
  * another request B overwrote at admission. vo.async_early_notify stays as
  * telemetry (last admitted request) and is no longer read for control flow.
  * Compiled only with the experiment on so the OFF object is unchanged. */
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP
 const int early=p->early_notify;
#else
 const int early=vo.async_early_notify;
#endif
 const int complete_flip=!early || LIFT_EARLYFLIP_VO_ON_CP_DONE;
#if LIFT_PRESENT_TRACE
 frame=vo.flip_count+complete_flip;
#endif
 (void)frame;
 if(complete_flip){
  if(vo.flip_pending_num>0)vo.flip_pending_num--;
  if(vo.gc_queue_num>0)vo.gc_queue_num--;
 }
 if(rc){async_failed=rc;
#if LIFT_EARLYFLIP_C2
  vo_c2_log_fail("async_cp_done", p ? p->index : -1, (int64_t)rc);
#endif
 }
 else {
  if(complete_flip){
   vo.submit_tsc=p->submit_tsc;vo.flip_count++;present_frame_advance();
   vo.flip_process_time=vo_now_ns()/1000u;vo.flip_tsc=vo_tsc();
   vo.flip_arg=p->arg;vo.current_buffer=p->index;
  }
  if(vo.prev_index!=-1 && !(vo.async_inflight_mask & (1u<<(unsigned)vo.prev_index)))label_set(vo.prev_index,0);
  if(p->index!=-1)label_set(p->index,0);
  vo.prev_index=p->index;
 }
#if LIFT_EARLYFLIP_VO_ON_CP_DONE
 if(early)lift_cond_broadcast(lift_cond_ensure(&g_vo_async_cv,&g_vo_async_cv_init));
#endif
 lift_mutex_unlock(&g_vo_lock);
 PRESENT_TRACE("present_async_cp_done",p->slot,frame,p->index,(uint32_t)(int32_t)rc);
 if(!rc && complete_flip){
  PRESENT_TRACE("present_flip_trigger_enter",p->slot,frame,p->handle,p->index);
  VO_TRIGGER_FLIP(p->handle, (uint64_t)p->arg, p->submit_tsc);
  PRESENT_TRACE("present_flip_trigger_leave",p->slot,frame,p->handle,p->index);
 }
}
static void async_finish(const LiftAsyncPresent *p,int rc) {
#if LIFT_PRESENT_TRACE
 const uint64_t wait_gen=lift_async_present_wait_generation?lift_async_present_wait_generation():UINT64_MAX;
 const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
#endif
 lift_mutex_lock(&g_vo_lock);
 if(vo.async_inflight>0)vo.async_inflight--;
 if(p->index>=0 && p->index<VO_BUFFERS)vo.async_inflight_mask&=~(1u<<(unsigned)p->index);
#if LIFT_EARLYFLIP_C2
 __atomic_store_n(&g_c2_vo_async_inflight, vo.async_inflight, __ATOMIC_RELEASE);
 __atomic_store_n(&g_c2_vo_async_mask, vo.async_inflight_mask, __ATOMIC_RELEASE);
#endif
 if(rc){async_failed=rc;
#if LIFT_EARLYFLIP_C2
  vo_c2_log_fail("async_finish", p ? p->index : -1, (int64_t)rc);
#endif
 }
 lift_cond_broadcast(lift_cond_ensure(&g_vo_async_cv,&g_vo_async_cv_init));
 lift_mutex_unlock(&g_vo_lock);
 PRESENT_TRACE("present_async_finish",p->slot,(uint32_t)(int32_t)rc,wait_gen,vc_gen);
}
static int vo_async_present_enabled(void) {
#ifdef ME1_PC_NULL_RENDERER
    return 0;
#else
    return lift_async_present_enabled();
#endif
}

/* Synchronous flip (driver.cpp SubmitFlip + Flip): status, then release the previous label. */
#if ME1_G3_TRACE
static _Thread_local uint64_t g3_vo_ticket;
#endif
static uint64_t vo_flip(int32_t handle, int32_t index, int64_t arg, int eop) {
    if (!port_ok((uint64_t)(uint32_t)handle)) {
#if LIFT_EARLYFLIP_C2
        vo_c2_log_fail("vo_flip_handle", index, VO_E_INVALID_HANDLE);
#endif
        VO_FLIP_FAIL(VO_E_INVALID_HANDLE);
    }
    if (index < -1 || index >= VO_BUFFERS) {
#if LIFT_EARLYFLIP_C2
        vo_c2_log_fail("vo_flip_range", index, VO_E_INVALID_INDEX);
#endif
        VO_FLIP_FAIL(VO_E_INVALID_INDEX);
    }
    if (index != -1 && vo.slot_group[index] < 0) {
#if LIFT_EARLYFLIP_C2
        vo_c2_log_fail("vo_flip_group", index, VO_E_INVALID_INDEX);
#endif
        VO_FLIP_FAIL(VO_E_INVALID_INDEX);
    }
#if ME1_G3_TRACE
    const uint64_t trace_ticket = g3_vo_ticket;
    g3_vo_ticket = 0;
#endif
    lift_overlap_event(OV_REQUEST,(uint64_t)(int64_t)index);
    if(vo_async_present_enabled()) {
        if(lift_vc_is_cp_thread()) {
#if LIFT_EARLYFLIP_C2
            vo_c2_log_fail("vo_flip_cp_thread", index, VO_E_INVALID_VALUE);
#endif
            VO_FLIP_FAIL(VO_E_INVALID_VALUE);
        }
        if(async_failed) {
#if LIFT_EARLYFLIP_C2
            vo_c2_log_fail("vo_flip_async_failed_entry", index, (int64_t)async_failed);
#endif
            VO_FLIP_FAIL(VO_E_INVALID_VALUE);
        }
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
        const int deferred_ready = !g_early_flip_latched &&
            lift_tanda_is_normandy_bench_ready();
        const int c2_was_latched = g_early_flip_latched;
#else
        const int deferred_ready = 0;
        const int c2_was_latched = 1;
#endif
#if LIFT_EARLYFLIP_C2
        const uint64_t c2_wait_a_t0 = c2_was_latched ? vo_now_ns() : 0;
        c2_is_flip_thread = 1;
#else
        (void)c2_was_latched;
#endif
        int32_t cap=vo.buf_count>1?(vo.buf_count>VO_BUFFERS?VO_BUFFERS:vo.buf_count):1;
        int waited=0;LiftMainWaitsScope mw={0};
        while(vo.async_inflight>=cap || (index>=0 && (vo.async_inflight_mask & (1u<<(unsigned)index))) ||
#if LIFT_EARLYFLIP_C2
              (c2_was_latched && vo.async_inflight>0) ||
#endif
#if LIFT_EARLYFLIP_VO_ON_CP_DONE
              /* The CP slot frees before the present worker releases its buffer. */
              (LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && vo.flip_pending_num>0 &&
#if LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
               g_early_flip_latched &&
#endif
               cap>=2) ||
#endif
              (deferred_ready && vo.async_inflight>0)) {
            if(!waited){waited=1;lift_overlap_dependency(OV_DRAIN_BEGIN);lift_main_waits_enter(&mw,LIFT_MW_VO);}
#if OVERLAP_TRACE
            const int label_busy = index >= 0 && (vo.async_inflight_mask & (1u << (unsigned)index));
            const uint64_t label_start = label_busy ? lift_overlap_trace_main_begin() : 0;
#endif
            LiftCond *cond=lift_cond_ensure(&g_vo_async_cv,&g_vo_async_cv_init);
#if defined(__SWITCH__) && defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
            lift_pc_sampler_set_wait_site(2u);
#endif
#if ME1_G3_TRACE
            const uint64_t wait = G3(VO_WAIT, arg, index, handle, vo.async_inflight_mask, 0);
#endif
#if LIFT_EARLYFLIP_C2
            lift_c2_set_t21_wait(1u);
#endif
            const int wait_rc = lift_cond_wait_ns(cond,&g_vo_lock,UINT64_MAX);
#if LIFT_EARLYFLIP_C2
            lift_c2_set_t21_wait(0u);
#endif
            G3(VO_WAKE, wait, arg, index, vo.async_inflight_mask, wait_rc);
            (void)wait_rc;
#if defined(__SWITCH__) && defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
            lift_pc_sampler_set_wait_site(0u);
#endif
#if OVERLAP_TRACE
            lift_overlap_trace_pm4(label_start, 1);
#endif
            if(!port_ok((uint64_t)(uint32_t)handle)){if(waited){lift_main_waits_leave(&mw);lift_overlap_event(OV_DRAIN_END,0);}
#if LIFT_EARLYFLIP_C2
                vo_c2_log_fail("vo_flip_wait_handle", index, VO_E_INVALID_HANDLE);
#endif
                VO_FLIP_FAIL(VO_E_INVALID_HANDLE);}
            if(index!=-1 && vo.slot_group[index]<0){if(waited){lift_main_waits_leave(&mw);lift_overlap_event(OV_DRAIN_END,0);}
#if LIFT_EARLYFLIP_C2
                vo_c2_log_fail("vo_flip_wait_group", index, VO_E_INVALID_INDEX);
#endif
                VO_FLIP_FAIL(VO_E_INVALID_INDEX);}
            if(async_failed){if(waited){lift_main_waits_leave(&mw);lift_overlap_event(OV_DRAIN_END,0);}
#if LIFT_EARLYFLIP_C2
                vo_c2_log_fail("vo_flip_wait_async", index, (int64_t)async_failed);
#endif
                VO_FLIP_FAIL(VO_E_INVALID_VALUE);}
            cap=vo.buf_count>1?(vo.buf_count>VO_BUFFERS?VO_BUFFERS:vo.buf_count):1;
        }
        if(waited){lift_main_waits_leave(&mw);lift_overlap_event(OV_DRAIN_END,0);}
#if LIFT_EARLYFLIP_C2
        if (c2_was_latched && lift_vc_c2_wait_present_tick) {
            lift_mutex_unlock(&g_vo_lock);
            lift_sync_assert_unlocked();
            lift_c2_set_t21_wait(2u);
            lift_vc_c2_wait_present_tick();
            lift_c2_set_t21_wait(0u);
            lift_mutex_lock(&g_vo_lock);
            if (!port_ok((uint64_t)(uint32_t)handle)) { vo_c2_log_fail("vo_flip_tick_handle", index, VO_E_INVALID_HANDLE); VO_FLIP_FAIL(VO_E_INVALID_HANDLE); }
            if (index != -1 && vo.slot_group[index] < 0) { vo_c2_log_fail("vo_flip_tick_group", index, VO_E_INVALID_INDEX); VO_FLIP_FAIL(VO_E_INVALID_INDEX); }
            if (async_failed) { vo_c2_log_fail("vo_flip_tick_async", index, (int64_t)async_failed); VO_FLIP_FAIL(VO_E_INVALID_VALUE); }
        }
        if (c2_was_latched) {
            const uint64_t dt = vo_now_ns() - c2_wait_a_t0;
            __atomic_fetch_add(&g_c2_wait_a_ns, dt, __ATOMIC_RELAXED);
            uint64_t cur_max = __atomic_load_n(&g_c2_wait_a_max_ns, __ATOMIC_RELAXED);
            while (dt > cur_max && !__atomic_compare_exchange_n(&g_c2_wait_a_max_ns, &cur_max, dt, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
        }
#endif
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
        if (deferred_ready) {
            g_early_flip_latched = 1;
#if LIFT_EARLYFLIP_C2
            if (!lift_c2_early_flip_active()) c2_raise_occlusion_limit();
            __atomic_store_n(&g_c2_early_flip_active, 1, __ATOMIC_RELEASE);
#endif
#if ME1_F3_OCCL_STALE
            __atomic_store_n(&g_f3_occl_stale_active, 1u, __ATOMIC_RELEASE);
#endif
#if ME1_OCCL_NO_WAIT
            __atomic_store_n(&g_me1_occl_no_wait_active, 1u, __ATOMIC_RELEASE);
#endif
#if ME1_F3_OCCL_LATENCY1
            __atomic_store_n(&g_f3_occl_latency1_active, 1u, __ATOMIC_RELEASE);
#endif
        }
        const int early_allowed = g_early_flip_latched;
#else
#if ME1_F3_OCCL_LATENCY1 && ME1_F3_OCCL_DIAG_NO_EARLY_FLIP
        if (__atomic_load_n(&g_f3_occl_latency1_active, __ATOMIC_RELAXED) == 0) {
            __atomic_store_n(&g_f3_occl_latency1_active, 1u, __ATOMIC_RELEASE);
        }
#endif
        const int early_allowed = 1;
#endif
#ifdef LIFT_VIDEOOUT_TEST
        const int early=!ME1_F3_OCCL_DIAG_NO_EARLY_FLIP && LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && early_allowed &&
                        (lift_videoout_test_early_override >= 0 ? lift_videoout_test_early_override : cap>=2);
#else
        const int early=!ME1_F3_OCCL_DIAG_NO_EARLY_FLIP && LIFT_EXPERIMENT_ASYNC_EARLY_FLIP && early_allowed && cap>=2;
#endif
        LiftAsyncPresent p={handle,index,arg,index>=0?vo.slot_addr[index]:0,vo_tsc(),
#if LIFT_PRESENT_TRACE
                            PRESENT_SLOT()
#endif
                           };
        vo.async_inflight++;
#if LIFT_EARLYFLIP_C2
        {
            const uint64_t inf = (uint64_t)vo.async_inflight;
            uint64_t cur_max = __atomic_load_n(&g_c2_vo_inflight_max, __ATOMIC_RELAXED);
            while (inf > cur_max && !__atomic_compare_exchange_n(&g_c2_vo_inflight_max, &cur_max, inf, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
        }
#endif
        vo.async_early_notify=early;   /* telemetry only: last admit; never read for control flow */
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP
        p.early_notify=early;          /* T4091: this request completes with its own decision */
#endif
        if(index>=0){vo.async_inflight_mask|=(1u<<(unsigned)index);label_set(index,1);}
#if LIFT_EARLYFLIP_C2
        __atomic_store_n(&g_c2_vo_async_inflight, vo.async_inflight, __ATOMIC_RELEASE);
        __atomic_store_n(&g_c2_vo_async_mask, vo.async_inflight_mask, __ATOMIC_RELEASE);
#endif
        vo.flip_pending_num++;vo.gc_queue_num++;
#if ME1_F3_OCCL_LATENCY1
        __atomic_fetch_add(&g_f3_flip_gen, 1u, __ATOMIC_RELEASE);
#endif
#if LIFT_PRESENT_TRACE
        const int32_t inflight_snap = vo.async_inflight;
        const int32_t buf_count_snap = vo.buf_count;
#endif
        G3(PUB, p.submit_tsc, arg, handle, trace_ticket, index);
        lift_mutex_unlock(&g_vo_lock);lift_sync_assert_unlocked();
#if ME1_F3_OCCL_LATENCY1
        f3_occl_log_telemetry_every_60();
#endif
#if ME1_ORBIS_RHI_POC
        orbis_rhi_poc_on_flip();
#endif
#if ME1_ORBIS_RHI_B0_TRACE
        orbis_rhi_b0_on_flip();
#endif
#ifdef __SWITCH__
        { extern void lift_overlay_present(uint64_t); lift_overlay_present(vo_now_ns()); }
#endif
        if(lift_pm4_resume)lift_pm4_resume();
#if LIFT_EXPERIMENT_ASYNC_EARLY_FLIP
        /* T4098: freeze the publication watermark at admission, before the guest
         * can enqueue the work the early flip is meant to overlap. New batches get
         * a higher generation, so the worker waits exactly what was submitted
         * before this flip and nothing later (PS4 SubmitFlip semantics). */
        const uint64_t wait_generation = early && lift_vc_presentation_generation
                                       ? lift_vc_presentation_generation() : UINT64_MAX;
#if LIFT_PRESENT_TRACE
        {
            const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
            PRESENT_TRACE("present_vo_admit",p.slot,(uint64_t)(int64_t)index,wait_generation,vc_gen);
            PRESENT_TRACE("present_vo_admit_ctx",
                          vo_trace_pair(p.slot,(uint32_t)handle),
                          vo_trace_pair((uint32_t)index,(uint32_t)buf_count_snap),
                          vo_trace_pair(g_vo_flip_call_op,(uint32_t)inflight_snap),
                          vo_trace_pair((uint32_t)early,(uint32_t)eop));
        }
#endif
        G3(PUB_WATERMARK, p.submit_tsc, wait_generation, 0, 0, 0);
#if LIFT_EARLYFLIP_C2
        if (wait_generation != UINT64_MAX && lift_vc_enqueue_present_fifo) {
            (void)lift_vc_enqueue_present_fifo((uint32_t)index, wait_generation);
        }
#endif
        int rc=lift_async_present_submit_ex_gen(&p,wait_generation,async_cp_done,async_finish);
#else
        G3(PUB_WATERMARK, p.submit_tsc, UINT64_MAX, 0, 0, 0);
#if LIFT_PRESENT_TRACE
        {
            const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
            PRESENT_TRACE("present_vo_admit",p.slot,(uint64_t)(int64_t)index,UINT64_MAX,vc_gen);
            PRESENT_TRACE("present_vo_admit_ctx",
                          vo_trace_pair(p.slot,(uint32_t)handle),
                          vo_trace_pair((uint32_t)index,(uint32_t)buf_count_snap),
                          vo_trace_pair(g_vo_flip_call_op,(uint32_t)inflight_snap),
                          vo_trace_pair((uint32_t)early,(uint32_t)eop));
        }
#endif
        int rc=lift_async_present_submit_ex(&p,async_cp_done,async_finish);
#endif
        lift_mutex_lock(&g_vo_lock);
        if(rc){
            if(vo.async_inflight>0)vo.async_inflight--;
            if(index>=0){vo.async_inflight_mask&=~(1u<<(unsigned)index);label_set(index,0);}
#if LIFT_EARLYFLIP_C2
            __atomic_store_n(&g_c2_vo_async_inflight, vo.async_inflight, __ATOMIC_RELEASE);
            __atomic_store_n(&g_c2_vo_async_mask, vo.async_inflight_mask, __ATOMIC_RELEASE);
#endif
            if(vo.flip_pending_num>0)vo.flip_pending_num--;
            if(vo.gc_queue_num>0)vo.gc_queue_num--;
#if LIFT_EARLYFLIP_VO_ON_CP_DONE
            lift_cond_broadcast(lift_cond_ensure(&g_vo_async_cv,&g_vo_async_cv_init));
#endif
#if LIFT_EARLYFLIP_C2
            vo_c2_log_fail("vo_flip_submit_rc", index, (int64_t)rc);
#endif
            VO_FLIP_FAIL(VO_E_INVALID_VALUE);
        }
#if !LIFT_EARLYFLIP_VO_ON_CP_DONE
        if(early){
            if(vo.flip_pending_num>0)vo.flip_pending_num--;
            if(vo.gc_queue_num>0)vo.gc_queue_num--;
            if(!async_failed){
                vo.submit_tsc=p.submit_tsc;vo.flip_count++;present_frame_advance();
                vo.flip_process_time=vo_now_ns()/1000u;vo.flip_tsc=vo_tsc();
                vo.flip_arg=arg;vo.current_buffer=index;
#if LIFT_PRESENT_TRACE
                uint64_t opt_frame=vo.flip_count;
#endif
                lift_mutex_unlock(&g_vo_lock);lift_sync_assert_unlocked();
#if ME1_F3_OCCL_LATENCY1
        f3_occl_log_telemetry_every_60();
#endif
                PRESENT_TRACE("present_flip_trigger_enter",PRESENT_SLOT(),opt_frame,handle,index);
                VO_TRIGGER_FLIP(handle, (uint64_t)arg, p.submit_tsc);
#if LIFT_EARLYFLIP_C2
                __atomic_store_n(&g_c2_flip_notify_ns, vo_now_ns(), __ATOMIC_RELEASE);
#endif
                PRESENT_TRACE("present_flip_trigger_leave",PRESENT_SLOT(),opt_frame,handle,index);
                lift_mutex_lock(&g_vo_lock);
            }
        }
#endif
#if LIFT_EARLYFLIP_C2
        if (async_failed) vo_c2_log_fail("vo_flip_async_failed_exit", index, (int64_t)async_failed);
#endif
        return async_failed?VO_E_INVALID_VALUE:VO_OK;
    }
    vo.submit_tsc = vo_tsc();
    G3(PUB, vo.submit_tsc, arg, handle, trace_ticket, index);
#if OVERLAP_TRACE || ME1_G3_TRACE
    const uint64_t admit_ticks = vo.submit_tsc;
#endif
    vo.flip_count++;present_frame_advance();
#ifdef LIFT_WG_ENABLED
    uint64_t wg_flip_seq=vo.flip_count;
    lift_wg_flip(wg_flip_seq,index,0);
#endif
    vo.flip_process_time = vo_now_ns() / 1000u;
    vo.flip_tsc = vo_tsc();
    vo.flip_arg = arg;
    vo.current_buffer = index;
    vo.flip_pending_num = 0;             /* submitted and completed in the same call */
    vo.gc_queue_num = 0;
    if (vo.prev_index != -1) label_set(vo.prev_index, 0);   /* driver.cpp Flip: always, even same index */
    if (index != -1) label_set(index, 1);
    vo.prev_index = index;
    uint64_t frame_addr=index >= 0 && index < VO_BUFFERS ? vo.slot_addr[index] : 0;
#if LIFT_PRESENT_TRACE
    const uint32_t sync_slot = PRESENT_SLOT();
    const uint64_t sync_seq = vo.flip_count;
    const int32_t sync_buf_count = vo.buf_count;
    const int32_t sync_inflight = vo.async_inflight;
    const unsigned sync_op = g_vo_flip_call_op;
#endif
    lift_mutex_unlock(&g_vo_lock);
    lift_sync_assert_unlocked();
#if ME1_ORBIS_RHI_POC
    orbis_rhi_poc_on_flip();
#endif
#if ME1_ORBIS_RHI_B0_TRACE
    orbis_rhi_b0_on_flip();
#endif
#if LIFT_PRESENT_TRACE
    PRESENT_TRACE("present_vo_sync_flip_enter",
                  vo_trace_pair(sync_slot, (uint32_t)handle),
                  vo_trace_pair((uint32_t)index, (uint32_t)sync_buf_count),
                  vo_trace_pair(sync_op, (uint32_t)sync_inflight),
                  sync_seq);
#endif
#ifdef __SWITCH__
    { extern void lift_overlay_present(uint64_t); lift_overlay_present(vo_now_ns()); }
#endif
    if (lift_pm4_resume) lift_pm4_resume();
    if (lift_render_flip_at) lift_render_flip_at(index,arg,frame_addr);
    else {
        if (lift_render_set_flip_addr) lift_render_set_flip_addr(frame_addr);
        if (lift_render_flip) lift_render_flip(index,arg);
    }   /* render job: pm4 streams since the last flip */
#if defined(ME1_PC_NULL_RENDERER)
    if (index != -1) {
        lift_mutex_lock(&g_vo_lock);
        label_set(index, 0);
        lift_mutex_unlock(&g_vo_lock);
    }
#elif defined(LIFT_VIDEOCORE)
    /* #491: the #440 sink completes the present synchronously before returning;
     * vo.labels is read under the VO lock (released again before equeue). */
    if (index != -1 && __atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE)) {
        lift_mutex_lock(&g_vo_lock); label_set(index, 0); lift_mutex_unlock(&g_vo_lock);
    }
#endif
    VO_TRIGGER_FLIP(handle, (uint64_t)arg, admit_ticks);   /* driver.cpp Flip: flip events of the port */
#if LIFT_PRESENT_TRACE
    PRESENT_TRACE("present_vo_sync_flip_leave",
                  vo_trace_pair(sync_slot, (uint32_t)handle),
                  vo_trace_pair((uint32_t)index, (uint32_t)sync_buf_count),
                  vo_trace_pair(sync_op, (uint32_t)sync_inflight),
                  sync_seq);
#endif
    lift_mutex_lock(&g_vo_lock);
    (void)eop;
#ifdef LIFT_WG_ENABLED
    lift_wg_flip(wg_flip_seq,index,1);
#endif
    return VO_OK;
}

/* sceVideoOutGetFlipStatus(handle, FlipStatus *) - 64-byte layout of video_out.h */
static uint64_t vo_flip_status(const uint64_t *a) {
    uint64_t p = RSI;
    if (!p) return VO_E_INVALID_ADDRESS;
    if (!port_ok(RDI)) return VO_E_INVALID_HANDLE;
    if (!gok(p, 64)) return VO_E_INVALID_ADDRESS;
    put64(p + 0, vo.flip_count);
    put64(p + 8, vo.flip_process_time);
    put64(p + 16, vo.flip_tsc);
    put64(p + 24, (uint64_t)vo.flip_arg);
    put64(p + 32, vo.submit_tsc);
    put64(p + 40, 0);
    put32(p + 48, (uint32_t)vo.gc_queue_num);
    put32(p + 52, (uint32_t)vo.flip_pending_num);
    put32(p + 56, (uint32_t)vo.current_buffer);
    put32(p + 60, 0);
    return VO_OK;
}

/* sceVideoOutGetVblankStatus(handle, SceVideoOutVblankStatus *) - 40 bytes */
static uint64_t vo_vblank_status(const uint64_t *a) {
    uint64_t p = RSI;
    if (!p) return VO_E_INVALID_ADDRESS;
    if (!port_ok(RDI)) return VO_E_INVALID_HANDLE;
    if (!gok(p, 40)) return VO_E_INVALID_ADDRESS;
    put64(p + 0, vo_vblank_count());
    put64(p + 8, vo_now_ns() / 1000u);
    put64(p + 16, vo_tsc());
    put64(p + 24, 0);
    put64(p + 32, 0);
    return VO_OK;
}

/* sceVideoOutWaitVblank(handle): returns at the next 59.94 Hz boundary, yielding meanwhile. */
static uint64_t vo_wait_vblank(const uint64_t *a) {
    if (!port_ok(RDI)) return VO_E_INVALID_HANDLE;
    uint64_t target = (vo_vblank_count() + 1) * VO_VBLANK_NS + vo.t0_ns;
    lift_mutex_unlock(&g_vo_lock);
    lift_sync_assert_unlocked();
    if (vo_now_ns() < target) {
        lift_overlap_dependency(OV_VO_BEGIN);
        LiftMainWaitsScope mw = {0};
        lift_main_waits_enter(&mw, LIFT_MW_VO);
        uint64_t wt=lift_wait_enter(LIFT_WAIT_VBLANK);
        extern int lift_leaving(void) __attribute__((weak));
        while (vo_now_ns() < target && !(lift_leaving && lift_leaving())) me1_yield();
        lift_wait_leave(LIFT_WAIT_VBLANK,wt);
        lift_main_waits_leave(&mw);
        lift_overlap_event(OV_VO_END, 0);
    }
    lift_mutex_lock(&g_vo_lock);
    return VO_OK;
}

/* sceVideoOutGetResolutionStatus(handle, SceVideoOutResolutionStatus *) */
static uint64_t vo_resolution(const uint64_t *a) {
    uint64_t p = RSI;
    if (!port_ok(RDI)) return VO_E_INVALID_HANDLE;
    if (!gok(p, 44)) return VO_E_INVALID_ADDRESS;
    put32(p + 0, VO_WIDTH); put32(p + 4, VO_HEIGHT);           /* full */
    put32(p + 8, VO_WIDTH); put32(p + 12, VO_HEIGHT);          /* pane */
    put64(p + 16, 3);                                         /* SCE_VIDEO_OUT_REFRESH_RATE_59_94HZ */
    float inch = 50.0f; memcpy(guest + p + 24, &inch, 4);
    memset(guest + p + 28, 0, 16);                            /* flags, reserved */
    return VO_OK;
}

/* sceGnmInsertWaitFlipDone(cmdbuf, size, videoOutHandle, displayBufferIndex): WAIT_REG_MEM
 * (mem, ==, ref 0) on labels[buf]; PM4 type-3 header 0xC0053C00 = WAIT_REG_MEM, 5 dwords. */
static int gnm_wait_flip_done(const uint64_t *a, uint64_t *ret) {
    uint64_t c = RDI;
    uint32_t size = (uint32_t)RSI, buf = (uint32_t)RCX;
    if (!port_ok(RDX) || !vo.labels) { *ret = (uint64_t)-1; return 1; }
    if (size != 7 || !gok(c, 28) || buf >= VO_BUFFERS) { *ret = (uint64_t)-1; return 1; }
    uint64_t addr = (vo.labels + 8ull * buf) & ~3ull;
    put32(c + 0, 0xC0053C00u);
    put32(c + 4, 0x13u);                 /* memory space, function "equal" */
    put32(c + 8, (uint32_t)addr);
    put32(c + 12, (uint32_t)(addr >> 32));
    put32(c + 16, 0);                    /* reference */
    put32(c + 20, 0xffffffffu);          /* mask */
    put32(c + 24, 10);                   /* poll interval */
    *ret = 0;
    return 1;
}

static int vo_gnm_unlocked(const char *name,const uint64_t *a,uint64_t *ret) {
 lift_mutex_unlock(&g_vo_lock); lift_sync_assert_unlocked();
 int handled=me1_gnm_dispatch(name,a,ret);
 lift_mutex_lock(&g_vo_lock); return handled;
}

static int seq(const char *n, const char *s) { return strcmp(n, s) == 0; }

/* sceGnmSubmitAndFlipCommandBuffers(count, dcbs, dcb_sizes, ccbs, ccb_sizes, vo_handle,
 * buffer_index, flip_mode, flip_arg) and the ForWorkload variant (workload first, so every
 * argument shifts by one). The first six arguments are registers; the rest are on the guest
 * stack above the return address (a[7] = RSP). Like shadPS4 the command buffers are submitted
 * first and the flip (SubmitFlip: event, labels) follows; a failed submit skips the flip. */
static uint64_t gnm_submit_and_flip(const char *name, const uint64_t *a, int workload) {
    uint64_t r = 0;
#if ME1_G3_TRACE
    const uint64_t submit_ticket = lift_g3_ticket;
    lift_g3_ticket = 0;
#endif
    if (!vo_gnm_unlocked(name, a, &r)) VO_GNM_SKIP(workload ? UINT32_MAX : (uint32_t)R9, VO_E_INVALID_VALUE);
    if ((int64_t)r != 0) VO_GNM_SKIP(workload ? UINT32_MAX : (uint32_t)R9, r);                       /* enqueue failed: no flip */
    const uint64_t sp = a[7];
    const uint64_t nstack = workload ? 4 : 3;            /* handle?, index, mode, arg */
    if (sp == 0 || !gok(sp + 8, 8 * nstack)) VO_GNM_SKIP(workload ? UINT32_MAX : (uint32_t)R9, VO_E_INVALID_ADDRESS);
    const uint32_t handle = workload ? (uint32_t)get64(sp + 8) : (uint32_t)R9;
    const uint64_t k = workload ? 1 : 0;                 /* index of buffer_index among the stack slots */
    const int32_t index = (int32_t)get64(sp + 8 + 8 * k);
    /* flip_mode (slot k+1) is accepted and ignored: every flip completes immediately */
    const int64_t arg = (int64_t)get64(sp + 8 + 8 * (k + 2));
#if ME1_G3_TRACE
    g3_vo_ticket = submit_ticket;
#endif
    const uint64_t result = vo_flip((int32_t)handle, index, arg, 0);
#if ME1_G3_TRACE
    g3_vo_ticket = 0;
#endif
    return result;
}

/* Returns 1 if `name` was handled (*ret = RAX). a[] as in hle_dispatch. */
static int videoout_dispatch_locked(const char *name, const uint64_t *a, uint64_t *ret,unsigned operation) {
    if (name[0] != 's' || name[1] != 'c' || name[2] != 'e') return 0;
    if ((operation==LIFT_OP_sceGnmInsertWaitFlipDone)) return gnm_wait_flip_done(a, ret);
    if ((operation==LIFT_OP_sceGnmSubmitAndFlipCommandBuffers)) {
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
        lift_vc_invalidate_tls_flush_safe();
#endif
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = operation;
#endif
        LiftMainWaitsScope mw={0}; lift_main_waits_enter(&mw,LIFT_MW_VO); uint64_t wt=lift_wait_enter(LIFT_WAIT_SUBMIT_FLIP); *ret = gnm_submit_and_flip(name, a, 0); lift_wait_leave(LIFT_WAIT_SUBMIT_FLIP,wt); lift_main_waits_leave(&mw);
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = 0;
#endif
        return 1;
    }
    if ((operation==LIFT_OP_sceGnmSubmitAndFlipCommandBuffersForWorkload)) {
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
        lift_vc_invalidate_tls_flush_safe();
#endif
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = operation;
#endif
        LiftMainWaitsScope mw={0}; lift_main_waits_enter(&mw,LIFT_MW_VO); uint64_t wt=lift_wait_enter(LIFT_WAIT_SUBMIT_FLIP); *ret = gnm_submit_and_flip(name, a, 1); lift_wait_leave(LIFT_WAIT_SUBMIT_FLIP,wt); lift_main_waits_leave(&mw);
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = 0;
#endif
        return 1;
    }
    if (strncmp(name, "sceVideoOut", 11) != 0) return 0;
    const char *n = name + 11;
    uint64_t r, ignored;
    if ((operation==LIFT_OP_sceVideoOutOpen)) r = vo_open(a);
    else if ((operation==LIFT_OP_sceVideoOutClose)) {
        if (port_ok(RDI)) {
#if LIFT_PRESENT_TRACE
            const int32_t old_buf_count = vo.buf_count;
            const int32_t inflight_snap = vo.async_inflight;
#endif
            reset_port();
#if LIFT_PRESENT_TRACE
            PRESENT_TRACE("present_vo_close",
                          vo_trace_pair(PRESENT_SLOT(), (uint32_t)(int32_t)RDI),
                          vo_trace_pair((uint32_t)old_buf_count, (uint32_t)vo.buf_count),
                          vo_trace_pair(LIFT_OP_sceVideoOutClose, (uint32_t)inflight_snap),
                          0);
#endif
        }
        r = VO_OK;
    }
    else if ((operation==LIFT_OP_sceVideoOutRegisterBuffers)) {
        r = vo_register(a);
#ifdef LIFT_PROFILE_ME2
        {
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            if (me2_rlog_line) me2_rlog_line("ME2_VO_REG_POST_MUTEX");
        }
#endif
        if (r < VO_GROUPS) (void)vo_gnm_unlocked(name, a, &ignored);   /* keep the observer */
#ifdef LIFT_PROFILE_ME2
        {
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            if (me2_rlog_line) me2_rlog_line("ME2_VO_REG_DONE");
        }
#endif
    }
    else if ((operation==LIFT_OP_sceVideoOutUnregisterBuffers)) r = vo_unregister(a);
    else if ((operation==LIFT_OP_sceVideoOutSubmitChangeBufferAttribute)) r = vo_change_attr(a);
    else if ((operation==LIFT_OP_sceVideoOutGetBufferLabelAddress)) {
        if (!RSI || !gok(RSI, 8)) r = VO_E_INVALID_ADDRESS;
        else if (!port_ok(RDI)) r = VO_E_INVALID_HANDLE;
        else { put64(RSI, vo.labels); r = 16; }
    }
    else if ((operation==LIFT_OP_sceVideoOutSubmitFlip)) {
        /* (handle, bufferIndex, flipMode, flipArg) */
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
        lift_vc_invalidate_tls_flush_safe();
#endif
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = operation;
#endif
        LiftMainWaitsScope mw={0}; lift_main_waits_enter(&mw,LIFT_MW_VO);
        uint64_t wt=lift_wait_enter(LIFT_WAIT_SUBMIT_FLIP);
        r = vo_flip((int32_t)RDI, (int32_t)RSI, (int64_t)RCX, 0);
        lift_wait_leave(LIFT_WAIT_SUBMIT_FLIP,wt);
        lift_main_waits_leave(&mw);
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = 0;
#endif
#if OVERLAP_TRACE
        if (r == VO_OK) lift_overlap_trace_vo_submit((int64_t)RCX, vo.flip_pending_num);
#endif
        if (r == VO_OK) (void)vo_gnm_unlocked(name, a, &ignored);      /* hash, live feed, flip event */
#ifdef LIFT_PROFILE_ME2
        {
            static unsigned me2_flip_cnt;
            unsigned fc = __atomic_add_fetch(&me2_flip_cnt, 1u, __ATOMIC_RELAXED);
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            if (me2_rlog_line && (fc <= 10u || (fc % 30u) == 0u)) {
                char fbuf[128];
                snprintf(fbuf, sizeof fbuf, "ME2_VO_FLIP n=%u rc=0x%llx", fc, (unsigned long long)r);
                me2_rlog_line(fbuf);
            }
        }
#endif
    }
    else if ((operation==LIFT_OP_sceVideoOutSubmitEopFlip)) {
        /* (handle, buf_id, mode, flip_arg, void **unk) */
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
        lift_vc_invalidate_tls_flush_safe();
#endif
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = operation;
#endif
        LiftMainWaitsScope mw={0}; lift_main_waits_enter(&mw,LIFT_MW_VO);
        r = vo_flip((int32_t)RDI, (int32_t)RSI, (int64_t)RCX, 1);
        lift_main_waits_leave(&mw);
#if LIFT_PRESENT_TRACE
        g_vo_flip_call_op = 0;
#endif
    }
    else if ((operation==LIFT_OP_sceVideoOutGetFlipStatus)) r = vo_flip_status(a);
    else if ((operation==LIFT_OP_sceVideoOutIsFlipPending)) r = port_ok(RDI) ? (uint64_t)(uint32_t)vo.flip_pending_num : VO_E_INVALID_HANDLE;
    else if ((operation==LIFT_OP_sceVideoOutGetVblankStatus)) r = vo_vblank_status(a);
    else if ((operation==LIFT_OP_sceVideoOutWaitVblank)) r = vo_wait_vblank(a);
    else if ((operation==LIFT_OP_sceVideoOutGetResolutionStatus)) r = vo_resolution(a);
    else if ((operation==LIFT_OP_sceVideoOutConfigureOutputMode_)) {
        /* (handle, reserved, const Mode *, options, size_mode, size_options) */
        if (!port_ok(RDI)) r = VO_E_INVALID_HANDLE;
        else if ((uint32_t)RSI != 0) r = VO_E_INVALID_VALUE;
        else r = VO_OK;
    }
    else if ((operation==LIFT_OP_sceVideoOutModeSetAny_)) {
        /* (Mode *mode, u32 size): all fields "any" (0xff), then mode->size = size */
        uint32_t size = (uint32_t)RSI;
        if (gok(RDI, size) && size >= 4) { memset(guest + RDI, 0xff, size); put32(RDI, size); }
        r = VO_OK;
    }
    else if ((operation==LIFT_OP_sceVideoOutGetDeviceCapabilityInfo_)) {
        if (gok(RSI, 8)) put64(RSI, 0);   /* no HDR */
        r = VO_OK;
    }
    else return 0;
    *ret = r;
    return 1;
}

unsigned lift_videoout_resolve(const char *name) {
 if(!name)return 0;
 if(!strcmp(name,"sceGnmInsertWaitFlipDone"))return LIFT_OP_sceGnmInsertWaitFlipDone;
 if(!strcmp(name,"sceGnmSubmitAndFlipCommandBuffers"))return LIFT_OP_sceGnmSubmitAndFlipCommandBuffers;
 if(!strcmp(name,"sceGnmSubmitAndFlipCommandBuffersForWorkload"))return LIFT_OP_sceGnmSubmitAndFlipCommandBuffersForWorkload;
 if(!strcmp(name,"sceVideoOutClose"))return LIFT_OP_sceVideoOutClose;
 if(!strcmp(name,"sceVideoOutConfigureOutputMode_"))return LIFT_OP_sceVideoOutConfigureOutputMode_;
 if(!strcmp(name,"sceVideoOutGetBufferLabelAddress"))return LIFT_OP_sceVideoOutGetBufferLabelAddress;
 if(!strcmp(name,"sceVideoOutGetDeviceCapabilityInfo_"))return LIFT_OP_sceVideoOutGetDeviceCapabilityInfo_;
 if(!strcmp(name,"sceVideoOutGetFlipStatus"))return LIFT_OP_sceVideoOutGetFlipStatus;
 if(!strcmp(name,"sceVideoOutGetResolutionStatus"))return LIFT_OP_sceVideoOutGetResolutionStatus;
 if(!strcmp(name,"sceVideoOutGetVblankStatus"))return LIFT_OP_sceVideoOutGetVblankStatus;
 if(!strcmp(name,"sceVideoOutIsFlipPending"))return LIFT_OP_sceVideoOutIsFlipPending;
 if(!strcmp(name,"sceVideoOutModeSetAny_"))return LIFT_OP_sceVideoOutModeSetAny_;
 if(!strcmp(name,"sceVideoOutOpen"))return LIFT_OP_sceVideoOutOpen;
 if(!strcmp(name,"sceVideoOutRegisterBuffers"))return LIFT_OP_sceVideoOutRegisterBuffers;
 if(!strcmp(name,"sceVideoOutSubmitChangeBufferAttribute"))return LIFT_OP_sceVideoOutSubmitChangeBufferAttribute;
 if(!strcmp(name,"sceVideoOutSubmitEopFlip"))return LIFT_OP_sceVideoOutSubmitEopFlip;
 if(!strcmp(name,"sceVideoOutSubmitFlip"))return LIFT_OP_sceVideoOutSubmitFlip;
 if(!strcmp(name,"sceVideoOutUnregisterBuffers"))return LIFT_OP_sceVideoOutUnregisterBuffers;
 if(!strcmp(name,"sceVideoOutWaitVblank"))return LIFT_OP_sceVideoOutWaitVblank;
 return 0;
}
int lift_videoout_dispatch(const char *name,const uint64_t *a,uint64_t *ret) {return lift_videoout_dispatch_op(lift_videoout_resolve(name),name,a,ret);}
static int vo_is_nonblocking_query(unsigned operation) {
 return operation==LIFT_OP_sceGnmInsertWaitFlipDone ||
        operation==LIFT_OP_sceVideoOutGetFlipStatus ||
        operation==LIFT_OP_sceVideoOutIsFlipPending ||
        operation==LIFT_OP_sceVideoOutGetVblankStatus ||
        operation==LIFT_OP_sceVideoOutGetResolutionStatus ||
        operation==LIFT_OP_sceVideoOutGetBufferLabelAddress ||
        operation==LIFT_OP_sceVideoOutConfigureOutputMode_ ||
        operation==LIFT_OP_sceVideoOutModeSetAny_ ||
        operation==LIFT_OP_sceVideoOutGetDeviceCapabilityInfo_;
}
int lift_videoout_dispatch_op(unsigned operation,const char *name,const uint64_t *a,uint64_t *ret) {
 if(!operation)return 0;
#if OVERLAP_TRACE
 const int eop = operation == LIFT_OP_sceVideoOutSubmitEopFlip;
 const int measured_flip = eop || operation == LIFT_OP_sceVideoOutSubmitFlip ||
                           operation == LIFT_OP_sceGnmSubmitAndFlipCommandBuffers ||
                           operation == LIFT_OP_sceGnmSubmitAndFlipCommandBuffersForWorkload;
 const uint64_t trace_start = measured_flip ? lift_overlap_trace_begin() : 0;
#endif
 const int diag_flip=operation==LIFT_OP_sceVideoOutSubmitFlip || operation==LIFT_OP_sceVideoOutSubmitEopFlip || operation==LIFT_OP_sceGnmSubmitAndFlipCommandBuffers || operation==LIFT_OP_sceGnmSubmitAndFlipCommandBuffersForWorkload;
 if(diag_flip)lift_overlap_admit(operation);
 /* Only the principal may admit the experiment. CP callback returns an error
    before taking the gate; it cannot wait for itself through close/backpressure. */
 static pthread_mutex_t admission=PTHREAD_MUTEX_INITIALIZER;
 const int experiment=vo_async_present_enabled();
 const int drain_op=operation==LIFT_OP_sceVideoOutOpen || operation==LIFT_OP_sceVideoOutClose || operation==LIFT_OP_sceVideoOutRegisterBuffers || operation==LIFT_OP_sceVideoOutUnregisterBuffers || operation==LIFT_OP_sceVideoOutSubmitChangeBufferAttribute;
 const int serialize=drain_op || (experiment && diag_flip);
 if(serialize && lift_vc_is_cp_thread()){
#if LIFT_PRESENT_TRACE
  if(diag_flip){
   const int32_t cp_handle=(operation==LIFT_OP_sceVideoOutSubmitFlip||operation==LIFT_OP_sceVideoOutSubmitEopFlip)?(int32_t)RDI:(operation==LIFT_OP_sceGnmSubmitAndFlipCommandBuffers?(int32_t)R9:-1);
   const int32_t cp_index=(operation==LIFT_OP_sceVideoOutSubmitFlip||operation==LIFT_OP_sceVideoOutSubmitEopFlip)?(int32_t)RSI:-1;
   PRESENT_TRACE("present_vo_flip_cp_reject",
                 vo_trace_pair(PRESENT_SLOT(),(uint32_t)cp_handle),
                 vo_trace_pair((uint32_t)cp_index,(uint32_t)__atomic_load_n(&vo.buf_count,__ATOMIC_RELAXED)),
                 vo_trace_pair(operation,(uint32_t)__atomic_load_n(&vo.async_inflight,__ATOMIC_RELAXED)),
                 (uint64_t)VO_E_INVALID_VALUE);
  }
#endif
  *ret=VO_E_INVALID_VALUE;if(diag_flip)lift_overlap_return(*ret);return 1;
 }
 if(serialize){
  if(pthread_mutex_trylock(&admission)!=0){
   lift_overlap_dependency(OV_GATE_BEGIN);
   LiftMainWaitsScope adm_mw={0};lift_main_waits_enter(&adm_mw,LIFT_MW_VO);
   pthread_mutex_lock(&admission);
   lift_main_waits_leave(&adm_mw);lift_overlap_event(OV_GATE_END,0);
  }
  if(drain_op)lift_async_present_drain_all();
 }
 const int query=vo_is_nonblocking_query(operation);
 if(!lift_mutex_try_lock(&g_vo_lock)){
  if(!query)lift_overlap_dependency(OV_VO_BEGIN);
  LiftMainWaitsScope vo_mw={0};lift_main_waits_enter(&vo_mw,LIFT_MW_VO);
  lift_mutex_lock(&g_vo_lock);
  lift_main_waits_leave(&vo_mw);
  if(!query)lift_overlap_event(OV_VO_END,0);
 }
 int handled=videoout_dispatch_locked(name,a,ret,operation);
 lift_mutex_unlock(&g_vo_lock);
 if(serialize)pthread_mutex_unlock(&admission);
 if(diag_flip)lift_overlap_return(*ret);
#if OVERLAP_TRACE
 lift_overlap_trace_flip_end(trace_start, eop, handled && *ret == VO_OK);
#endif
 return handled;
}

#if LIFT_PRESENT_TRACE
/* T4097: read-only snapshot for the async-present watchdog thread (lift_async_present.c).
 * No lock and no GPU call on purpose: a stopped CP may hold g_vo_lock forever and the
 * line still has to say whether the process is alive. Racy by design, diagnostic only. */
void lift_videoout_present_trace(uint64_t *flips,uint64_t *pending,uint64_t *inflight,uint64_t *mask)
{
 *flips=__atomic_load_n(&vo.flip_count,__ATOMIC_RELAXED);
 *pending=(uint64_t)(uint32_t)__atomic_load_n(&vo.flip_pending_num,__ATOMIC_RELAXED);
 *inflight=(uint64_t)(uint32_t)__atomic_load_n(&vo.async_inflight,__ATOMIC_RELAXED);
 *mask=(uint64_t)__atomic_load_n(&vo.async_inflight_mask,__ATOMIC_RELAXED);
}
#endif
