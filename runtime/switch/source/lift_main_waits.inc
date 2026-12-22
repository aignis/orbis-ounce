/* Included exclusively from lift_async_present.c when LIFT_DIAG_OVERLAP is enabled.
 * Uses only fixed static/atomic storage (0 heap allocation) and cntpct_el0 on Switch. */
#include <pthread.h>
#include <string.h>
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include "lift_joint_capture.h"

__attribute__((weak)) extern int lift_threads_main_absolute(LiftMainAbsolute *out);

typedef uint64_t (*LiftMainWaitClockFn)(void);
typedef int (*LiftMainWaitIsMainFn)(void);

static struct {
    uint64_t kind_ticks[LIFT_MW_KIND_COUNT];
    uint64_t kind_counts[LIFT_MW_KIND_COUNT];
    uint64_t prev_kind_ticks[LIFT_MW_KIND_COUNT];
    uint64_t prev_kind_counts[LIFT_MW_KIND_COUNT];
    uint64_t prev_wall_ticks;
    uint64_t prev_cpu_ticks;
    uint32_t main_handle;
    int baseline_ready;
    pthread_t host_main_tid;
    int host_main_set;
    LiftMainWaitClockFn test_wall_fn;
    LiftMainWaitClockFn test_cpu_fn;
    uint64_t test_freq_hz;
    LiftMainWaitIsMainFn test_is_main_fn;
} g_main_waits;

static _Thread_local int g_main_waits_depth;

static uint64_t mw_now_ticks(void) {
    if (g_main_waits.test_wall_fn) return g_main_waits.test_wall_fn();
#ifdef __SWITCH__
    uint64_t c;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));
    return c;
#elif defined(__aarch64__)
    uint64_t c;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c));
    return c;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static uint64_t mw_freq_hz(void) {
    if (g_main_waits.test_freq_hz) return g_main_waits.test_freq_hz;
#ifdef __SWITCH__
    return armGetSystemTickFreq();
#elif defined(__aarch64__)
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? f : 1000000000ull;
#else
    return 1000000000ull;
#endif
}

static uint64_t mw_ticks_to_ns(uint64_t ticks, uint64_t freq) {
    if (!freq) return 0;
    return (ticks / freq) * 1000000000ull + ((ticks % freq) * 1000000000ull) / freq;
}

#ifdef __SWITCH__
static uint32_t mw_ensure_main_handle(void) {
    uint32_t h = __atomic_load_n(&g_main_waits.main_handle, __ATOMIC_ACQUIRE);
    if (h) return h;
    if (!lift_threads_main_absolute) return 0;
    LiftMainAbsolute abs;
    if (!lift_threads_main_absolute(&abs) || !abs.handle) return 0;
    h = (uint32_t)abs.handle;
    __atomic_store_n(&g_main_waits.main_handle, h, __ATOMIC_RELEASE);
    return h;
}
#endif

static int mw_is_main(void) {
    if (g_main_waits.test_is_main_fn) return g_main_waits.test_is_main_fn();
#ifdef __SWITCH__
    uint32_t h = mw_ensure_main_handle();
    if (!h) return 0;
    Thread *self = threadGetSelf();
    return self && (uint32_t)self->handle == h;
#else
    return __atomic_load_n(&g_main_waits.host_main_set, __ATOMIC_ACQUIRE) &&
           pthread_equal(pthread_self(), g_main_waits.host_main_tid);
#endif
}

static uint64_t mw_main_cpu_ticks(void) {
    if (g_main_waits.test_cpu_fn) return g_main_waits.test_cpu_fn();
#ifdef __SWITCH__
    uint32_t h = mw_ensure_main_handle();
    if (!h) return 0;
    u64 ticks = 0;
    Result rc = svcGetInfo(&ticks, InfoType_ThreadTickCount, (Handle)h, TickCountInfo_Total);
    return R_SUCCEEDED(rc) ? (uint64_t)ticks : 0;
#else
    if (!__atomic_load_n(&g_main_waits.host_main_set, __ATOMIC_ACQUIRE)) return 0;
    clockid_t cid;
    struct timespec ts;
    if (pthread_getcpuclockid(g_main_waits.host_main_tid, &cid) != 0 ||
        clock_gettime(cid, &ts) != 0) {
        return 0;
    }
    uint64_t f = mw_freq_hz();
    return (uint64_t)ts.tv_sec * f + ((uint64_t)ts.tv_nsec * f) / 1000000000ull;
#endif
}

void lift_main_waits_enter(LiftMainWaitsScope *scope, unsigned kind) {
    if (!scope) return;
    if (kind >= LIFT_MW_KIND_COUNT || !mw_is_main() || g_main_waits_depth > 0) {
        scope->active = 0;
        return;
    }
    g_main_waits_depth = 1;
    scope->kind = kind;
    scope->t0 = mw_now_ticks();
    scope->c0 = mw_main_cpu_ticks();
    scope->active = 1;
}

void lift_main_waits_leave(LiftMainWaitsScope *scope) {
    if (!scope || !scope->active) return;
    uint64_t t1 = mw_now_ticks();
    uint64_t c1 = mw_main_cpu_ticks();
    g_main_waits_depth = 0;
    scope->active = 0;
    uint64_t dt = t1 >= scope->t0 ? (t1 - scope->t0) : 0;
    uint64_t dc = c1 >= scope->c0 ? (c1 - scope->c0) : 0;
    uint64_t blocked = dt > dc ? (dt - dc) : 0;
    unsigned k = scope->kind;
    if (k < LIFT_MW_KIND_COUNT) {
        __atomic_fetch_add(&g_main_waits.kind_ticks[k], blocked, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_main_waits.kind_counts[k], 1ull, __ATOMIC_RELAXED);
    }
}

static int mw_read_sample_pair(uint64_t *wall_out, uint64_t *cpu_out, uint64_t *freq_out) {
    if (g_main_waits.test_wall_fn && g_main_waits.test_cpu_fn) {
        *cpu_out = g_main_waits.test_cpu_fn();
        *wall_out = g_main_waits.test_wall_fn();
        *freq_out = g_main_waits.test_freq_hz ? g_main_waits.test_freq_hz : 1000000000ull;
        return 1;
    }
#ifdef __SWITCH__
    if (!lift_threads_main_absolute) return 0;
    LiftMainAbsolute abs;
    if (!lift_threads_main_absolute(&abs) || !abs.handle || !abs.frequency) return 0;
    uint64_t wall = mw_now_ticks();
    __atomic_store_n(&g_main_waits.main_handle, (uint32_t)abs.handle, __ATOMIC_RELEASE);
    *wall_out = wall;
    *cpu_out = abs.ticks;
    *freq_out = abs.frequency;
    return 1;
#else
    if (!__atomic_load_n(&g_main_waits.host_main_set, __ATOMIC_ACQUIRE)) return 0;
    *cpu_out = mw_main_cpu_ticks();
    *wall_out = mw_now_ticks();
    *freq_out = mw_freq_hz();
    return *freq_out != 0;
#endif
}

void lift_main_waits_set_main(void) {
    g_main_waits.host_main_tid = pthread_self();
    __atomic_store_n(&g_main_waits.host_main_set, 1, __ATOMIC_RELEASE);
}

void lift_main_waits_init_baseline(void) {
    uint64_t wall = 0, cpu = 0, freq = 0;
    if (!mw_read_sample_pair(&wall, &cpu, &freq)) return;
    g_main_waits.prev_wall_ticks = wall;
    g_main_waits.prev_cpu_ticks = cpu;
    for (unsigned k = 0; k < LIFT_MW_KIND_COUNT; k++) {
        g_main_waits.prev_kind_ticks[k] = __atomic_load_n(&g_main_waits.kind_ticks[k], __ATOMIC_RELAXED);
        g_main_waits.prev_kind_counts[k] = __atomic_load_n(&g_main_waits.kind_counts[k], __ATOMIC_RELAXED);
    }
    g_main_waits.baseline_ready = 1;
}

int lift_main_waits_sample(LiftMainWaitsSample *out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    uint64_t wall = 0, cpu = 0, freq = 0;
    if (!mw_read_sample_pair(&wall, &cpu, &freq)) return 0;

    uint64_t cur_ticks[LIFT_MW_KIND_COUNT];
    uint64_t cur_counts[LIFT_MW_KIND_COUNT];
    for (unsigned k = 0; k < LIFT_MW_KIND_COUNT; k++) {
        cur_ticks[k] = __atomic_load_n(&g_main_waits.kind_ticks[k], __ATOMIC_RELAXED);
        cur_counts[k] = __atomic_load_n(&g_main_waits.kind_counts[k], __ATOMIC_RELAXED);
    }

    if (!g_main_waits.baseline_ready) {
        g_main_waits.prev_wall_ticks = wall;
        g_main_waits.prev_cpu_ticks = cpu;
        for (unsigned k = 0; k < LIFT_MW_KIND_COUNT; k++) {
            g_main_waits.prev_kind_ticks[k] = cur_ticks[k];
            g_main_waits.prev_kind_counts[k] = cur_counts[k];
        }
        g_main_waits.baseline_ready = 1;
        return 0;
    }

    uint64_t wall_d = wall >= g_main_waits.prev_wall_ticks ? (wall - g_main_waits.prev_wall_ticks) : 0;
    uint64_t cpu_d = cpu >= g_main_waits.prev_cpu_ticks ? (cpu - g_main_waits.prev_cpu_ticks) : 0;
    g_main_waits.prev_wall_ticks = wall;
    g_main_waits.prev_cpu_ticks = cpu;

    uint64_t total_wait_d = 0;
    for (unsigned k = 0; k < LIFT_MW_KIND_COUNT; k++) {
        uint64_t kd = cur_ticks[k] >= g_main_waits.prev_kind_ticks[k] ? (cur_ticks[k] - g_main_waits.prev_kind_ticks[k]) : 0;
        uint64_t cd = cur_counts[k] >= g_main_waits.prev_kind_counts[k] ? (cur_counts[k] - g_main_waits.prev_kind_counts[k]) : 0;
        g_main_waits.prev_kind_ticks[k] = cur_ticks[k];
        g_main_waits.prev_kind_counts[k] = cur_counts[k];
        total_wait_d += kd;
        out->kind_ns[k] = mw_ticks_to_ns(kd, freq);
        out->kind_count[k] = cd;
    }

    uint64_t desched_d = 0, skew_d = 0;
    if (cpu_d <= wall_d) {
        uint64_t avail = wall_d - cpu_d;
        if (total_wait_d <= avail) desched_d = avail - total_wait_d;
        else skew_d = total_wait_d - avail;
    } else {
        skew_d = (cpu_d - wall_d) + total_wait_d;
    }

    out->valid = 1;
    out->wall_ns = mw_ticks_to_ns(wall_d, freq);
    out->cpu_ns = mw_ticks_to_ns(cpu_d, freq);
    out->total_wait_ns = mw_ticks_to_ns(total_wait_d, freq);
    out->desched_ns = mw_ticks_to_ns(desched_d, freq);
    out->skew_ns = mw_ticks_to_ns(skew_d, freq);
    return 1;
}

void lift_main_waits_reset_for_test(void) {
    memset(&g_main_waits, 0, sizeof(g_main_waits));
    g_main_waits_depth = 0;
}

void lift_main_waits_set_test_clocks(uint64_t (*wall_ticks_fn)(void),
                                     uint64_t (*cpu_ticks_fn)(void),
                                     uint64_t freq_hz,
                                     int (*is_main_fn)(void)) {
    g_main_waits.test_wall_fn = wall_ticks_fn;
    g_main_waits.test_cpu_fn = cpu_ticks_fn;
    g_main_waits.test_freq_hz = freq_hz;
    g_main_waits.test_is_main_fn = is_main_fn;
}
