#include "lift_capture_exit.h"
#include "capture.h"
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "lift_session.h"
#include "lift_diag_main_cpu.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if OVERLAP_TRACE || (defined(ME1_TELEM_RAM) && ME1_TELEM_RAM)
#include <time.h>
#endif
#if defined(ME1_TELEM_RAM) && ME1_TELEM_RAM
#include <pthread.h>
#endif
#include <unistd.h>
#include <sys/stat.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

static char session_path[512], session_extra_path[512], session_build[33], session_run[33];
static int session_active, session_log_fd = -1;
static char session_dir[384], reserved_partial_path[512];
static int emergency_fd=-1, fatal_fd=-1, partial_fd=-1;
static int telemetry_fd = -1, telemetry_errno;
static uint64_t telemetry_seq, telemetry_tick;
static unsigned error_reports, writer_busy;
static unsigned session_ending;
/* Per-session budget; reserve 64 KiB for the final batch. Markers are separate. */
enum { AUDIO_LIMIT = 1024 * 1024, AUDIO_FINAL_RESERVE = 64 * 1024 };
static unsigned long audio_bytes;
enum { PROFILE_LIMIT = 256 * 1024, PROFILE_FINAL_RESERVE = 16 * 1024 };
static unsigned long profile_bytes;
static unsigned profile_lock, sample_lock;
static uint64_t marked_until;
static unsigned long marked_bytes;
static int marked_done;
/* Independent 1 MiB SAMPLER reserve, inaccessible to general PROFILE. */
void lift_profile_mark(uint64_t tick);

static int profile_truncated, profile_io_error, profile_final;
static lift_profile_source profile_source;
static void *profile_context;
static void lock(unsigned *p) { while (__atomic_exchange_n(p, 1, __ATOMIC_ACQUIRE)) {} }
static void unlock(unsigned *p) { __atomic_store_n(p, 0, __ATOMIC_RELEASE); }
#ifdef ME1_TRAMPOLINE_TOP_DIAG
enum { TRAMP_PLT_OVERFLOW = 2048, TRAMP_PLT_TOP = 25 };
uint32_t g_tramp_diag_on;
uint64_t g_tramp_plt_hits[TRAMP_PLT_OVERFLOW + 1];
uint64_t g_tramp_hit_leaf, g_tramp_miss_size, g_tramp_miss_t351;
uint64_t g_tramp_miss_overlap, g_tramp_miss_bounds, g_tramp_fallback_1657;
static uint64_t tramp_run_start_ms, tramp_window_start_ms;
static int tramp_window_closed;

static unsigned long long tramp_hits(const uint64_t *counter) {
    return __atomic_load_n(counter, __ATOMIC_RELAXED);
}

static void tramp_window_dump(uint64_t elapsed, int complete) {
    char line[320];
    snprintf(line, sizeof line,
             "TRAMP_MEMCPY start_ms=%llu end_ms=%llu complete=%d hit_leaf=%llu miss_size=%llu miss_t351=%llu miss_overlap=%llu miss_bounds=%llu fallback_1657=%llu plt_overflow=%llu",
             (unsigned long long)tramp_window_start_ms, (unsigned long long)elapsed, complete,
             tramp_hits(&g_tramp_hit_leaf), tramp_hits(&g_tramp_miss_size),
             tramp_hits(&g_tramp_miss_t351), tramp_hits(&g_tramp_miss_overlap),
             tramp_hits(&g_tramp_miss_bounds), tramp_hits(&g_tramp_fallback_1657),
             tramp_hits(&g_tramp_plt_hits[TRAMP_PLT_OVERFLOW]));
    lift_session_log_line(line);

    struct { unsigned idx; unsigned long long hits; } top[TRAMP_PLT_TOP] = {0};
    for (unsigned idx = 0; idx < TRAMP_PLT_OVERFLOW; ++idx) {
        unsigned long long hits = tramp_hits(&g_tramp_plt_hits[idx]);
        if (hits <= top[TRAMP_PLT_TOP - 1].hits) continue;
        unsigned rank = TRAMP_PLT_TOP - 1;
        while (rank && hits > top[rank - 1].hits) {
            top[rank] = top[rank - 1];
            --rank;
        }
        top[rank].idx = idx;
        top[rank].hits = hits;
    }
    for (unsigned rank = 0; rank < TRAMP_PLT_TOP && top[rank].hits; ++rank) {
        snprintf(line, sizeof line, "TRAMP_PLT rank=%u plt_idx=%u hits=%llu",
                 rank + 1, top[rank].idx, top[rank].hits);
        lift_session_log_line(line);
    }
}

static void tramp_window_update(int final) {
    lock(&sample_lock);
    if (tramp_run_start_ms && !tramp_window_closed) {
        uint64_t now = armTicksToNs(armGetSystemTick()) / 1000000ull;
        uint64_t elapsed = now - tramp_run_start_ms;
        if (final || elapsed >= 138000) {
            tramp_window_closed = 1;
            __atomic_store_n(&g_tramp_diag_on, 0, __ATOMIC_RELAXED);
            if (tramp_window_start_ms)
                tramp_window_dump(elapsed, elapsed >= 138000);
        } else if (marked_until && elapsed >= 90000 && !tramp_window_start_ms) {
            tramp_window_start_ms = elapsed;
            __atomic_store_n(&g_tramp_diag_on, 1, __ATOMIC_RELAXED);
        }
    }
    unlock(&sample_lock);
}
#endif
#ifdef ME1_CP_UPSTREAM_DIAG
#include <stdbool.h>
#include "lift_vc_profile.h"

/* Keep the IDs in sync with the enums in the four instrumented renderer TUs. */
static const struct {
    const char *name;
    unsigned block;
    bool count_only;
} cp_upstream_metrics[] = {
    {"fetch_assign", 0}, {"fetch_new", 0}, {"fetch_cached", 0}, {"fetch_permutation", 0},
    {"hash_initial", 1}, {"hash_reduced", 1}, {"hash_mip", 1},
    {"region_invalidate", 1}, {"region_find", 1}, {"region_range", 1},
    {"bindings_clear", 1}, {"bindings_append", 1},
    {"sync_clean", 2}, {"sync_upload", 2}, {"htile", 2, true}, {"no_img", 2, true},
    {"copy", 2, true},
    {"cp_get_params", 0},
    {"draw_prep_state", 1}, {"draw_bind_pipe", 1},
    {"bt_validate_tsharp", 1}, {"bt_l1_hit", 1}, {"bt_second_pass", 1},
};
enum { CP_UPSTREAM_EMPTY = sizeof cp_upstream_metrics / sizeof cp_upstream_metrics[0] };
typedef struct { uint64_t calls, ticks; } CpUpstreamCounter;
static CpUpstreamCounter cp_upstream_counters[CP_UPSTREAM_EMPTY + 1];
static bool cp_upstream_on, cp_upstream_closed;
static uint64_t cp_upstream_run_ms, cp_upstream_start_ms, cp_upstream_start_pubs;
static bool cp_upstream_pubs_valid;

bool lift_cp_upstream_diag_active(void) {
    return __atomic_load_n(&cp_upstream_on, __ATOMIC_RELAXED);
}

void lift_cp_upstream_diag_add(unsigned id, uint64_t ticks) {
    if (id > CP_UPSTREAM_EMPTY || !lift_cp_upstream_diag_active()) return;
    __atomic_fetch_add(&cp_upstream_counters[id].ticks, ticks, __ATOMIC_RELAXED);
    __atomic_fetch_add(&cp_upstream_counters[id].calls, 1, __ATOMIC_RELAXED);
}

static void cp_upstream_log_metric(const char *scope, const char *name, const char *block,
                                  CpUpstreamCounter counter, uint64_t pubs) {
    char line[256];
    uint64_t ns = armTicksToNs(counter.ticks);
    snprintf(line, sizeof line,
             "CP_UPSTREAM_DIAG scope=%s id=%s block=%s calls=%llu ns_total=%llu ns/pub=%.3f pubs=%llu",
             scope, name, block, (unsigned long long)counter.calls, (unsigned long long)ns,
             pubs ? (double)ns / pubs : 0.0, (unsigned long long)pubs);
    lift_session_log_line(line);
}

static void cp_upstream_dump(uint64_t elapsed) {
    static const char *const blocks[] = {"5112", "5219", "sync_buf_img"};
    CpUpstreamCounter totals[sizeof blocks / sizeof blocks[0]] = {0};
    LiftVcProfile profile;
    uint64_t pubs = cp_upstream_pubs_valid && lift_vc_profile_snapshot(&profile) &&
                    profile.frames >= cp_upstream_start_pubs
                    ? profile.frames - cp_upstream_start_pubs : 0;
    char line[160];
    snprintf(line, sizeof line, "CP_UPSTREAM_DIAG start_ms=%llu end_ms=%llu complete=%d pubs=%llu",
             (unsigned long long)cp_upstream_start_ms, (unsigned long long)elapsed,
             elapsed >= 138000, (unsigned long long)pubs);
    lift_session_log_line(line);
    for (unsigned id = 0; id <= CP_UPSTREAM_EMPTY; ++id) {
        CpUpstreamCounter counter = {
            __atomic_load_n(&cp_upstream_counters[id].calls, __ATOMIC_RELAXED),
            __atomic_load_n(&cp_upstream_counters[id].ticks, __ATOMIC_RELAXED),
        };
        if (id == CP_UPSTREAM_EMPTY) {
            cp_upstream_log_metric("metric", "empty_tick_pair", "calibration", counter, pubs);
            continue;
        }
        unsigned block = cp_upstream_metrics[id].block;
        cp_upstream_log_metric("metric", cp_upstream_metrics[id].name, blocks[block], counter, pubs);
        if (!cp_upstream_metrics[id].count_only) {
            totals[block].calls += counter.calls;
            totals[block].ticks += counter.ticks;
        }
    }
    for (unsigned block = 0; block < sizeof blocks / sizeof blocks[0]; ++block)
        cp_upstream_log_metric("block", "total", blocks[block], totals[block], pubs);
}

static void cp_upstream_window_update(int final) {
    lock(&sample_lock);
    if (cp_upstream_run_ms && !cp_upstream_closed) {
        uint64_t elapsed = armTicksToNs(armGetSystemTick()) / 1000000ull - cp_upstream_run_ms;
        if (final || elapsed >= 138000) {
            cp_upstream_closed = true;
            __atomic_store_n(&cp_upstream_on, false, __ATOMIC_RELAXED);
            if (cp_upstream_start_ms) cp_upstream_dump(elapsed);
        } else if (marked_until && elapsed >= 90000 && !cp_upstream_start_ms) {
            LiftVcProfile profile;
            cp_upstream_start_ms = elapsed;
            cp_upstream_pubs_valid = lift_vc_profile_snapshot(&profile);
            cp_upstream_start_pubs = cp_upstream_pubs_valid ? profile.frames : 0;
            CpUpstreamCounter empty = {0};
            for (unsigned i = 0; i < 1024; ++i) {
                uint64_t start = armGetSystemTick();
                empty.ticks += armGetSystemTick() - start;
                ++empty.calls;
            }
            cp_upstream_counters[CP_UPSTREAM_EMPTY] = empty;
            __atomic_store_n(&cp_upstream_on, true, __ATOMIC_RELAXED);
        }
    }
    unlock(&sample_lock);
}
#endif
#if LIFT_DIAG_MEMCPY_HIST && defined(__SWITCH__)
#include "lift_2c0.h"
#include "lift_vc_profile.h"

extern void lift_memcpy_hist_start(void);
extern void lift_memcpy_hist_stop(void);
extern void lift_memcpy_hist_dump(void (*log_line)(const char *));
extern size_t lift_threads_snapshot_os_handles(uint32_t *, uint32_t *, size_t);
extern uint32_t lift_memcpy_present_handle(void);

enum { MH_MAIN, MH_CP, MH_PENDING, MH_PRESENT, MH_FIRST_SLOT, MH_THREADS = MH_FIRST_SLOT + 64 };
typedef struct {
    uint32_t handle;
    uint64_t ticks;
    int valid;
} MemcpyThreadSample;

typedef struct {
    uint64_t mono_ns, pubs;
    int pubs_valid;
    MemcpyThreadSample threads[MH_THREADS];
} MemcpyWindowSample;

static MemcpyWindowSample memcpy_window_start;
static int memcpy_window_open;

static void memcpy_window_snapshot(MemcpyWindowSample *sample) {
    uint32_t handles[MH_THREADS] = {0};
    sample->mono_ns = armTicksToNs(armGetSystemTick());
    LiftVcProfile profile;
    sample->pubs_valid = lift_vc_profile_snapshot(&profile);
    sample->pubs = sample->pubs_valid ? profile.frames : 0;
    lift_threads_snapshot_os_handles(&handles[MH_MAIN], handles + MH_FIRST_SLOT,
                                     MH_THREADS - MH_FIRST_SLOT);
    handles[MH_CP] = lift_2c0_role_handle(LIFT_2C0_CP);
    handles[MH_PENDING] = lift_2c0_role_handle(LIFT_2C0_PENDING_OPS);
    handles[MH_PRESENT] = lift_memcpy_present_handle();
    for (unsigned i = 0; i < MH_THREADS; ++i) {
        MemcpyThreadSample *thread = &sample->threads[i];
        thread->handle = handles[i];
        thread->valid = handles[i] && R_SUCCEEDED(svcGetInfo(&thread->ticks, InfoType_ThreadTickCount,
                                                           handles[i], TickCountInfo_Total));
    }
}

void lift_memcpy_window_finish(void) {
    lock(&sample_lock);
    if (!memcpy_window_open) {
        unlock(&sample_lock);
        return;
    }
    memcpy_window_open = 0;
    lift_memcpy_hist_stop();
    MemcpyWindowSample end = {0};
    memcpy_window_snapshot(&end);
    unlock(&sample_lock);

    const MemcpyWindowSample *start = &memcpy_window_start;
    uint64_t pubs = start->pubs_valid && end.pubs_valid && end.pubs >= start->pubs
                   ? end.pubs - start->pubs : 0;
    char line[256];
    double wall_ms = (end.mono_ns - start->mono_ns) / 1e6;
    snprintf(line, sizeof line,
             "MEMCPY_WINDOW start_mono_ns=%llu end_mono_ns=%llu start_pubs=%llu end_pubs=%llu pubs=%llu wall_ms=%.3f wall_ms_per_pub=%.6f valid=%d",
             (unsigned long long)start->mono_ns, (unsigned long long)end.mono_ns,
             (unsigned long long)start->pubs, (unsigned long long)end.pubs,
             (unsigned long long)pubs, wall_ms, pubs ? wall_ms / pubs : 0.0, pubs != 0);
    lift_session_log_line(line);
    static const char *const roles[] = {"main", "cp", "pending_ops", "present"};
    for (unsigned i = 0; i < MH_THREADS; ++i) {
        const MemcpyThreadSample *a = &start->threads[i], *b = &end.threads[i];
        if (i >= MH_FIRST_SLOT && i != MH_FIRST_SLOT + 21 && !a->handle && !b->handle) continue;
        char slot[24];
        const char *name = i < MH_FIRST_SLOT ? roles[i] : slot;
        if (i >= MH_FIRST_SLOT) snprintf(slot, sizeof slot, "t%u", i - MH_FIRST_SLOT);
        int valid = a->valid && b->valid && a->handle == b->handle && b->ticks >= a->ticks;
        double cpu_ms = valid ? armTicksToNs(b->ticks - a->ticks) / 1e6 : 0.0;
        snprintf(line, sizeof line,
                 "MEMCPY_CPU thread=%s start_handle=%u end_handle=%u cpu_ms=%.3f cpu_ms_per_pub=%.6f valid=%d",
                 name, a->handle, b->handle, cpu_ms, valid && pubs ? cpu_ms / pubs : 0.0, valid && pubs);
        lift_session_log_line(line);
    }
    lift_memcpy_hist_dump(lift_session_log_line);
}
#endif
#if ME1_G3_TRACE
#include "lift_g3_trace.c"
#endif
void lift_profile_mark(uint64_t tick){
 int first=0;
 lock(&sample_lock);
 if(!marked_until){marked_until=tick+100000;marked_bytes=0;marked_done=0;first=1;}
#if LIFT_DIAG_MEMCPY_HIST && defined(__SWITCH__)
 if(first){
    memcpy_window_snapshot(&memcpy_window_start);
    memcpy_window_open=1;
    lift_memcpy_hist_start();
 }
#endif
 unlock(&sample_lock);
#ifdef ME1_TRAMPOLINE_TOP_DIAG
 if(first)tramp_window_update(0);
#endif
 extern void lift_off_bench_mark(uint64_t) __attribute__((weak));
 extern void lift_pc_sampler_start(void) __attribute__((weak));
#if ME1_G3_TRACE
 if(first)g3_start();
#endif
 if(first&&lift_off_bench_mark)lift_off_bench_mark(tick);
 if(first){lift_diag_main_cpu_mark_tramo(1);if(lift_pc_sampler_start)lift_pc_sampler_start();}
}
static int session_write_all(int fd, const char *p, size_t n);
static int session_line(const char *kind, int fd);
static void sync_dir(const char *path);
static int raw_record(int fd,const char *data,size_t n){
 if(fd<0)return 0;
 for(unsigned tries=0;n&&tries<32;tries++){
  ssize_t k=write(fd,data,n);if(k<0&&errno==EINTR)continue;
  if(k<=0)return 0;
  data+=k;n-=(size_t)k;
 }
 if(n)return 0;
 for(unsigned tries=0;tries<16;tries++){if(fsync(fd)==0)return 1;if(errno!=EINTR)return 0;}
 return 0;
}
/* Tiny formatter: unlike printf on the ring, this has no shared formatter state. */
typedef struct {char text[768];size_t n;} Emergency;
static void em_text(Emergency *w,const char *s){
 if(!s)s="unknown";
 for(unsigned i=0;s[i]&&i<160&&w->n<sizeof(w->text)-1;i++){
  char c=s[i];w->text[w->n++]=(c=='\n'||c=='\r')?'_':c;
 }
}
static void em_uint(Emergency *w,uint64_t v){char t[20];unsigned n=0;do{t[n++]=(char)('0'+v%10);v/=10;}while(v);while(n&&w->n<sizeof(w->text)-1)w->text[w->n++]=t[--n];}
static void em_int(Emergency*w,int64_t v){if(v<0){em_text(w,"-");em_uint(w,(uint64_t)(-(v+1))+1);}else em_uint(w,(uint64_t)v);}
/* Startup breadcrumbs deliberately bypass session_line, stdio, open wrappers and
 * all logger locks. They work before session_active, and preserve caller errno.
 * The first emergency open is observable through the platform debug sink. */
void lift_session_boot_trace(const char *operation, int64_t result, int error,
                             const char *path) {
    int saved=errno;
    Emergency w={{0},0};
    em_text(&w,"BOOT schema=1 operation=");em_text(&w,operation);
    em_text(&w," result=");em_int(&w,result);
    em_text(&w," errno=");em_int(&w,error);
    em_text(&w," build=");em_text(&w,session_build);
    em_text(&w," run=");em_text(&w,session_run);
    em_text(&w," path=");em_text(&w,path);w.text[w.n++]='\n';
#ifdef __SWITCH__
    extern void lift_boot_debug(const char *, size_t);
    lift_boot_debug(w.text,w.n);
#endif
    (void)raw_record(emergency_fd,w.text,w.n);
    /* A failed write must remain identifiable even if the raw text sink also
     * fails. Directory names need neither formatting nor file writes. They
     * stay inside the already reserved run; never create a shared root log. */
    if(session_dir[0] && (result<0 || error)) {
        Emergency marker={{0},0};em_text(&marker,session_dir);
        em_text(&marker,"/boot-failure-");em_text(&marker,operation);
        em_text(&marker,"-r");em_int(&marker,result);
        em_text(&marker,"-e");em_int(&marker,error);marker.text[marker.n]=0;
        (void)mkdir(marker.text,0777);
    }
    errno=saved;
}
static int boot_observing;
/* Caller owns profile_lock. Errors are sticky and independent of the failed write. */
static void telemetry_report(const char *stage, int code, int profile_error) {
    lift_capture_io_report(stage,code);
    __atomic_store_n(&telemetry_errno, code, __ATOMIC_RELEASE);
    if (profile_error) __atomic_store_n(&profile_io_error, 1, __ATOMIC_RELEASE);
    if (error_reports++ >= 16) return;
    fprintf(stderr, "TELEMETRY_ERROR build=%s run=%s tick=%llu stage=%s errno=%d\n", session_build, session_run,
            (unsigned long long)__atomic_load_n(&telemetry_tick, __ATOMIC_RELAXED), stage, code);
}
static void telemetry_error(const char *stage, int code) { telemetry_report(stage, code, 1); }
#if defined(ME1_TELEM_RAM) && ME1_TELEM_RAM
#define TELEM_RAM_CAP 262144u
#define TELEM_RAM_BATCH 32768u
#define TELEM_RAM_FLUSH_THRESH 4096u
#define TELEM_RAM_FSYNC_INTERVAL_NS 10000000000ull
static char telem_ram_buf[TELEM_RAM_CAP];
static size_t telem_ram_head, telem_ram_tail;
static unsigned long long telem_ram_dropped;
static pthread_mutex_t telem_ram_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t telem_ram_cond = PTHREAD_COND_INITIALIZER;
static int telem_ram_thread_started, telem_ram_stop;
static uint64_t telem_ram_last_fsync_ns;
#ifdef __SWITCH__
static Thread telem_ram_thread;
#else
static pthread_t telem_ram_pthread;
#endif

static uint64_t telem_ram_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int telem_ram_is_grave_error(const char *line) {
    return strstr(line, "FATAL") != NULL ||
           strstr(line, "FAIL") != NULL ||
           strstr(line, "ERROR") != NULL ||
           strstr(line, "CRASH") != NULL ||
           strstr(line, "ABORT") != NULL;
}

/* Caller owns profile_lock. Writes block to telemetry_fd without per-line fsync;
 * fsync runs at most once every 10s when allow_periodic_fsync is non-zero. */
static int telemetry_write_ram_raw(const char *data, size_t size, int allow_periodic_fsync) {
#ifdef ME1_DISABLE_SD_LOGS
    (void)data; (void)size; (void)allow_periodic_fsync; return 1;
#else
    if (__atomic_exchange_n(&writer_busy, 0, __ATOMIC_RELAXED)) telemetry_error("writer_busy", EBUSY);
    if (telemetry_fd < 0) { telemetry_error("destination", ENOENT); return 0; }
    if (!session_write_all(telemetry_fd, data, size)) { telemetry_error("write", errno); return 0; }
    if (allow_periodic_fsync) {
        uint64_t now = telem_ram_now_ns();
        if (!telem_ram_last_fsync_ns) telem_ram_last_fsync_ns = now;
        else if (now - telem_ram_last_fsync_ns >= TELEM_RAM_FSYNC_INTERVAL_NS) {
            if (fsync(telemetry_fd) != 0) { telemetry_error("fsync", errno); return 0; }
            telem_ram_last_fsync_ns = now;
        }
    }
    return 1;
#endif
}

static void telem_ram_enqueue(const char *data, size_t len) {
    if (!len || len > TELEM_RAM_CAP) return;
    pthread_mutex_lock(&telem_ram_mutex);
    size_t used = telem_ram_head - telem_ram_tail;
    size_t free_space = TELEM_RAM_CAP - used;
    if (len > free_space) {
        ++telem_ram_dropped;
        pthread_mutex_unlock(&telem_ram_mutex);
        return;
    }
    size_t pos = telem_ram_head & (TELEM_RAM_CAP - 1u);
    size_t first = TELEM_RAM_CAP - pos;
    if (first >= len) {
        memcpy(telem_ram_buf + pos, data, len);
    } else {
        memcpy(telem_ram_buf + pos, data, first);
        memcpy(telem_ram_buf, data + first, len - first);
    }
    telem_ram_head += len;
    if (used + len >= TELEM_RAM_FLUSH_THRESH) {
        pthread_cond_signal(&telem_ram_cond);
    }
    pthread_mutex_unlock(&telem_ram_mutex);
}

static size_t telem_ram_pop_batch(char *dst, size_t max_bytes) {
    size_t used = telem_ram_head - telem_ram_tail;
    if (!used) return 0;
    size_t n = used < max_bytes ? used : max_bytes;
    size_t pos = telem_ram_tail & (TELEM_RAM_CAP - 1u);
    size_t first = TELEM_RAM_CAP - pos;
    if (first >= n) {
        memcpy(dst, telem_ram_buf + pos, n);
    } else {
        memcpy(dst, telem_ram_buf + pos, first);
        memcpy(dst + first, telem_ram_buf, n - first);
    }
    telem_ram_tail += n;
    return n;
}

static void telem_ram_writer_loop(void) {
    static char batch[TELEM_RAM_BATCH];
    for (;;) {
        pthread_mutex_lock(&telem_ram_mutex);
        while (telem_ram_head == telem_ram_tail &&
               !__atomic_load_n(&telem_ram_stop, __ATOMIC_ACQUIRE)) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 250000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&telem_ram_cond, &telem_ram_mutex, &ts);
            if (telem_ram_head != telem_ram_tail ||
                __atomic_load_n(&telem_ram_stop, __ATOMIC_ACQUIRE)) {
                break;
            }
            pthread_mutex_unlock(&telem_ram_mutex);
            lock(&profile_lock);
            if (telemetry_fd >= 0) {
                uint64_t now = telem_ram_now_ns();
                if (telem_ram_last_fsync_ns &&
                    now - telem_ram_last_fsync_ns >= TELEM_RAM_FSYNC_INTERVAL_NS) {
                    if (fsync(telemetry_fd) != 0) telemetry_error("fsync", errno);
                    telem_ram_last_fsync_ns = now;
                }
            }
            unlock(&profile_lock);
            pthread_mutex_lock(&telem_ram_mutex);
        }
        size_t n = telem_ram_pop_batch(batch, sizeof batch);
        int stopping = __atomic_load_n(&telem_ram_stop, __ATOMIC_ACQUIRE);
        pthread_mutex_unlock(&telem_ram_mutex);

        if (n > 0) {
            lock(&profile_lock);
            if (telemetry_fd >= 0) (void)telemetry_write_ram_raw(batch, n, 1);
            unlock(&profile_lock);
        } else if (stopping) {
            break;
        }
    }
}

#ifdef __SWITCH__
static void telem_ram_thread_entry(void *arg) {
    (void)arg;
    (void)svcSetThreadCoreMask(CUR_THREAD_HANDLE, 5, 1ULL << 5);
    telem_ram_writer_loop();
}
#else
static void *telem_ram_pthread_entry(void *arg) {
    (void)arg;
    telem_ram_writer_loop();
    return NULL;
}
#endif

static void telem_ram_start_thread(void) {
    if (__atomic_load_n(&telem_ram_thread_started, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&telem_ram_stop, 0, __ATOMIC_RELEASE);
    telem_ram_last_fsync_ns = telem_ram_now_ns();
#ifdef __SWITCH__
    Result rc = threadCreate(&telem_ram_thread, telem_ram_thread_entry, NULL, NULL,
                             32u * 1024u, 0x38, 5);
    if (R_FAILED(rc)) {
        rc = threadCreate(&telem_ram_thread, telem_ram_thread_entry, NULL, NULL,
                          32u * 1024u, 0x38, -2);
    }
    if (R_SUCCEEDED(rc)) {
        (void)svcSetThreadCoreMask(telem_ram_thread.handle, 5, 1ULL << 5);
        rc = threadStart(&telem_ram_thread);
        if (R_SUCCEEDED(rc)) {
            __atomic_store_n(&telem_ram_thread_started, 1, __ATOMIC_RELEASE);
        } else {
            threadClose(&telem_ram_thread);
        }
    }
#else
    if (pthread_create(&telem_ram_pthread, NULL, telem_ram_pthread_entry, NULL) == 0) {
        __atomic_store_n(&telem_ram_thread_started, 1, __ATOMIC_RELEASE);
    }
#endif
}

static void telem_ram_shutdown_and_flush(void) {
    pthread_mutex_lock(&telem_ram_mutex);
    __atomic_store_n(&telem_ram_stop, 1, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&telem_ram_cond);
    pthread_mutex_unlock(&telem_ram_mutex);

    if (__atomic_exchange_n(&telem_ram_thread_started, 0, __ATOMIC_ACQ_REL)) {
#ifdef __SWITCH__
        (void)threadWaitForExit(&telem_ram_thread);
        threadClose(&telem_ram_thread);
#else
        (void)pthread_join(telem_ram_pthread, NULL);
#endif
    }

    static char flush_buf[TELEM_RAM_BATCH];
    for (;;) {
        pthread_mutex_lock(&telem_ram_mutex);
        size_t n = telem_ram_pop_batch(flush_buf, sizeof flush_buf);
        pthread_mutex_unlock(&telem_ram_mutex);
        if (!n) break;
        lock(&profile_lock);
        if (telemetry_fd >= 0) (void)telemetry_write_ram_raw(flush_buf, n, 0);
        unlock(&profile_lock);
    }
    if (telem_ram_dropped) {
        char dline[96];
        int dn = snprintf(dline, sizeof dline, "TELEM_RAM_DROPPED count=%llu\n",
                          telem_ram_dropped);
        if (dn > 0 && (size_t)dn < sizeof dline) {
            lock(&profile_lock);
            if (telemetry_fd >= 0) (void)telemetry_write_ram_raw(dline, (size_t)dn, 0);
            unlock(&profile_lock);
        }
    }
}
#endif
static int telemetry_write(const char *data, size_t size) {
#ifdef ME1_DISABLE_SD_LOGS
    (void)data; (void)size; return 1;
#elif defined(ME1_TELEM_RAM) && ME1_TELEM_RAM
    return telemetry_write_ram_raw(data, size, 1);
#else
    if (__atomic_exchange_n(&writer_busy, 0, __ATOMIC_RELAXED)) telemetry_error("writer_busy", EBUSY);
    if (telemetry_fd < 0) { telemetry_error("destination", ENOENT); return 0; }
    if (!session_write_all(telemetry_fd, data, size)) { telemetry_error("write", errno); return 0; }
    if (fsync(telemetry_fd) != 0) { telemetry_error("fsync", errno); return 0; }
    return 1;
#endif
}
#include "lift_t633_queue.h"
#include "lift_fixed720_decode.h"
#include "lift_guest_arena.h"
#include <time.h>
static uint64_t fixed720_us(void) {struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000+t.tv_nsec/1000;}
void lift_fixed720_probe(uint64_t site,const uint64_t *frame) {
 int saved_errno=errno;
 uint64_t thread=0;
#ifdef __SWITCH__
 svcGetThreadId(&thread,CUR_THREAD_HANDLE);
#else
 thread=(uint64_t)__builtin_thread_pointer();
#endif
 fixed720_note(fixed720_decode(site,frame,(const unsigned char *)(uintptr_t)frame[28],LIFT_GUEST_SIZE,fixed720_us(),thread));
 errno=saved_errno;
}
static int t633_sink(const char *data,size_t size) {
 lock(&profile_lock);
 int ok=telemetry_write(data,size);
 unlock(&profile_lock);return ok;
}
#if OVERLAP_TRACE
static void overlap_flush(int final);
#endif
void lift_t633_sample(void) {
#ifdef ME1_CP_UPSTREAM_DIAG
 cp_upstream_window_update(0);
#endif
#ifdef ME1_TRAMPOLINE_TOP_DIAG
 tramp_window_update(0);
#endif
#if OVERLAP_TRACE
 overlap_flush(0);
#endif
 unsigned long long lost=__atomic_load_n(&t633_queue.dropped,__ATOMIC_RELAXED);
 static unsigned long long reported;
 fixed720_drain(fixed720_us(),t633_sink);
 lift_t633_drain(t633_sink);
 if(lost!=reported) {char b[128];int n=snprintf(b,sizeof b,"T633 lost_batches=%llu capacity_batches=4 capacity_bytes=131072 session_batches=256 session_bytes=8388608\n",lost);t633_sink(b,(size_t)n);reported=lost;}
}
void lift_session_log_line(const char *line) {
 if(!line)return;
 size_t n=strlen(line);
#ifdef ME1_OVERLAP_TRACE
 char buf[2048];
#else
 char buf[1024];
#endif
 int k=snprintf(buf,sizeof buf,"%s\n",line); if(k<0 || (size_t)k>=sizeof buf || n+1!=(size_t)k)return;
#if defined(ME1_TELEM_RAM) && ME1_TELEM_RAM
 if (telem_ram_is_grave_error(line)) {
  (void)raw_record(emergency_fd,buf,(size_t)k);
 }
 if (!__atomic_load_n(&telem_ram_stop, __ATOMIC_ACQUIRE)) {
  telem_ram_enqueue(buf, (size_t)k);
  return;
 }
 lock(&profile_lock); if(telemetry_fd>=0)(void)telemetry_write_ram_raw(buf,(size_t)k,0); unlock(&profile_lock);
#else
 (void)raw_record(emergency_fd,buf,(size_t)k);
 lock(&profile_lock); if(telemetry_fd>=0)(void)telemetry_write(buf,(size_t)k); unlock(&profile_lock);
#endif
}
#if OVERLAP_TRACE
/* All durations are elapsed ns. Worker samples go in the window in which they finish. */
enum {
    TRACE_FLIP, TRACE_EOP_FLIP, TRACE_NEXT_SUBMIT, TRACE_RETURN_TO_SUBMIT, TRACE_EQ, TRACE_EQ_FLIP,
    TRACE_MAIN_LABEL, TRACE_MAIN_MEM, TRACE_CP_LABEL, TRACE_CP_MEM, TRACE_CP_EOS,
    TRACE_ZPASS, TRACE_VO_DELIVERY, TRACE_ADMIT_TO_LAST_ZPASS, TRACE_LAST_ZPASS_TO_VO, TRACE_TIMINGS,
#ifdef ME1_OVERLAP_TRACE
    TRACE_WRITE_FIRST = TRACE_TIMINGS, TRACE_METRICS = TRACE_WRITE_FIRST + 7
#else
    TRACE_METRICS = TRACE_TIMINGS
#endif
};
static const char *const overlap_names[TRACE_TIMINGS] = {
    "submit_flip", "submit_eop_flip", "flip_to_submit", "flip_return_to_submit", "equeue", "equeue_flip",
    "main_label", "main_pm4_mem", "cp_label", "cp_wait_reg_mem", "cp_eos_fence",
    "zpass_end_to_publish", "admit_to_vo_delivery", "admit_to_last_zpass", "last_zpass_to_vo"
};
typedef struct { uint64_t count, sum, max; } OverlapMetric;
static OverlapMetric overlap_metrics[TRACE_METRICS];
static uint64_t last_zpass_ns, gnm_calls[3], first_submit_ns, admit_ns, delivery_ns, first_sub_to_admit, cp_before_flip, cp_after_flip;
#define TRACE_LOAD(p) __atomic_load_n(&(p), __ATOMIC_RELAXED)
#define TRACE_TAKE(p) ((unsigned long long)__atomic_exchange_n(&(p), 0, __ATOMIC_RELAXED))
static unsigned overlap_lock, overlap_flush_lock, overlap_frames;
static int overlap_closed;
#ifdef ME1_OVERLAP_TRACE
static uint64_t overlap_pending_writes[TRACE_METRICS - TRACE_WRITE_FIRST];

void lift_overlap_trace_guest_write(unsigned kind) {
    lock(&overlap_lock);
    if (!overlap_closed && TRACE_LOAD(last_zpass_ns) &&
        kind < sizeof overlap_pending_writes / sizeof overlap_pending_writes[0])
        ++overlap_pending_writes[kind];
    unlock(&overlap_lock);
}
#endif
static struct { int count, num, pmax, pending; long long sub, prev, paired_sub, paired_prev, del; unsigned delta[3], submitted; } overlap_vo;
void lift_overlap_trace_vo_buffers(int count, int num) {
    lock(&overlap_lock); overlap_vo.count = count; overlap_vo.num = num; unlock(&overlap_lock);
}
void lift_overlap_trace_vo_submit(int64_t arg, int pending) {
    lock(&overlap_lock); overlap_vo.prev = overlap_vo.sub; overlap_vo.sub = arg; overlap_vo.submitted = 1;
    overlap_vo.pending = pending; if (pending > overlap_vo.pmax) overlap_vo.pmax = pending;
    unlock(&overlap_lock);
}
static _Thread_local uint64_t overlap_flip_enter, overlap_flip_return;
static _Thread_local int overlap_flip_slot;
extern int me1_current_slot(void);

static uint64_t overlap_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void lift_overlap_trace_gnm(unsigned call) {
    if (call < 3) __atomic_fetch_add(&gnm_calls[call], 1, __ATOMIC_RELAXED);
    if (call) return;
    uint64_t first = TRACE_LOAD(first_submit_ns), delivered = TRACE_LOAD(delivery_ns), now = overlap_now();
    if (delivered && first <= delivered && now > delivered)
        __atomic_compare_exchange_n(&first_submit_ns, &first, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
void lift_overlap_trace_admit(void) {
    uint64_t now = overlap_now(), first = TRACE_LOAD(first_submit_ns);
    uint64_t previous = __atomic_exchange_n(&admit_ns, now, __ATOMIC_RELAXED);
    if (first > previous && first > TRACE_LOAD(delivery_ns) && first <= now)
        __atomic_fetch_add(&first_sub_to_admit, now - first, __ATOMIC_RELAXED);
}
void lift_overlap_trace_cp_split(uint64_t start) {
    uint64_t end = overlap_now(), admit = TRACE_LOAD(admit_ns), delivered = TRACE_LOAD(delivery_ns);
    uint64_t lo = start > admit ? start : admit, hi = delivered >= admit && delivered < end ? delivered : end;
    uint64_t after = admit && hi > lo ? hi - lo : 0;
    __atomic_fetch_add(&cp_after_flip, after, __ATOMIC_RELAXED);
    __atomic_fetch_add(&cp_before_flip, end - start - after, __ATOMIC_RELAXED);
}

uint64_t lift_overlap_trace_begin(void) {
    return overlap_now();
}

uint64_t lift_overlap_trace_main_begin(void) {
    if (me1_current_slot() != -1) return 0;
#ifdef __SWITCH__
    extern void lift_threads_get_os_handles(uint32_t *, uint32_t *);
    uint32_t main_handle;
    lift_threads_get_os_handles(&main_handle, NULL);
    Thread *self = threadGetSelf();
    if (main_handle && self && self->handle == main_handle) return overlap_now();
#endif
    return 0;
}

static void overlap_add_locked(unsigned kind, uint64_t ns) {
    if (!overlap_closed) {
        OverlapMetric *m = &overlap_metrics[kind];
        ++m->count;
        m->sum += ns;
        if (ns > m->max) m->max = ns;
    }
}

static void overlap_add(unsigned kind, uint64_t ns) {
    lock(&overlap_lock);
    overlap_add_locked(kind, ns);
    unlock(&overlap_lock);
}

static void overlap_flush(int final) {
    OverlapMetric snapshot[TRACE_METRICS];
    lock(&overlap_flush_lock);
    lock(&overlap_lock);
    if (overlap_closed || (!final && overlap_frames < 60)) {
        unlock(&overlap_lock);
        unlock(&overlap_flush_lock);
        return;
    }
    const unsigned frames = overlap_frames;
    overlap_closed = final;
    overlap_frames = 0; const __typeof__(overlap_vo) vo = overlap_vo;
    memset(overlap_vo.delta, 0, sizeof overlap_vo.delta); overlap_vo.pmax = 0;
    memcpy(snapshot, overlap_metrics, sizeof snapshot);
    memset(overlap_metrics, 0, sizeof overlap_metrics);
    unlock(&overlap_lock);

#ifdef ME1_OVERLAP_TRACE
    char line[2047];
#else
    char line[1023];
#endif
    int used = snprintf(line, sizeof line, "OVERLAP_TRACE frames=%u final=%d fields=count,sum_ns,max_ns"
                        " vo_bufs=%d/%d delta_0_1_gt1=%u/%u/%u sub_arg=%lld del_arg=%lld prev_sub_arg=%lld pending_max=%d pending_last=%d gnm_calls=%llu/%llu/%llu first_sub_to_admit=%llu cp_before_flip=%llu cp_after_flip=%llu",
                        frames, final, vo.count, vo.num, vo.delta[0], vo.delta[1], vo.delta[2], vo.paired_sub, vo.del, vo.paired_prev, vo.pmax, vo.pending,
                        TRACE_TAKE(gnm_calls[0]), TRACE_TAKE(gnm_calls[1]), TRACE_TAKE(gnm_calls[2]),
                        TRACE_TAKE(first_sub_to_admit), TRACE_TAKE(cp_before_flip), TRACE_TAKE(cp_after_flip));
    for (unsigned i = 0; i < TRACE_TIMINGS && used > 0 && (size_t)used < sizeof line; ++i) {
        const OverlapMetric *m = &snapshot[i];
        used += snprintf(line + used, sizeof line - (size_t)used, " %s=%llu,%llu,%llu",
                         overlap_names[i], (unsigned long long)m->count,
                         (unsigned long long)m->sum, (unsigned long long)m->max);
    }
#ifdef ME1_OVERLAP_TRACE
    static const char *const write_names[] = {"eos", "eop", "wd", "dma", "sem", "brb", "iq"};
    for (unsigned i = 0; i < sizeof write_names / sizeof write_names[0] &&
                         used > 0 && (size_t)used < sizeof line; ++i) {
        const OverlapMetric *m = &snapshot[TRACE_WRITE_FIRST + i];
        used += snprintf(line + used, sizeof line - (size_t)used, "%s%s:%llu/%llu/%llu",
                         i == 0 ? " post_zpass_writes=" : ",", write_names[i],
                         (unsigned long long)m->count, (unsigned long long)m->sum,
                         (unsigned long long)m->max);
    }
#endif
    if (used > 0 && (size_t)used < sizeof line) lift_session_log_line(line);
    unlock(&overlap_flush_lock);
}

void lift_overlap_trace_flip_end(uint64_t start, int eop, int success) {
    if (!start) return;
    const uint64_t end = overlap_now();
    overlap_add(eop ? TRACE_EOP_FLIP : TRACE_FLIP, end - start);
    if (!success) return;
    lock(&overlap_lock);
    if (!overlap_closed) ++overlap_frames;
    unlock(&overlap_lock);
    overlap_flip_slot = me1_current_slot();
    overlap_flip_enter = start;
    overlap_flip_return = end;
}

void lift_overlap_trace_submit(void) {
    if (!overlap_flip_enter || overlap_flip_slot != me1_current_slot()) return;
    const uint64_t now = overlap_now();
    overlap_add(TRACE_NEXT_SUBMIT, now - overlap_flip_enter);
    overlap_add(TRACE_RETURN_TO_SUBMIT, now - overlap_flip_return);
    overlap_flip_enter = 0;
}

void lift_overlap_trace_equeue(uint64_t start, int flip) {
    if (start) overlap_add(flip ? TRACE_EQ_FLIP : TRACE_EQ, overlap_now() - start);
}

void lift_overlap_trace_pm4(uint64_t start, int label) {
    if (start) overlap_add(label ? TRACE_MAIN_LABEL : TRACE_MAIN_MEM, overlap_now() - start);
}

void lift_overlap_trace_cp_wait(uint64_t ns, int label) {
    overlap_add(label ? TRACE_CP_LABEL : TRACE_CP_MEM, ns);
}

void lift_overlap_trace_cp_eos(uint64_t ns) {
    overlap_add(TRACE_CP_EOS, ns);
}

void lift_overlap_trace_zpass(uint64_t ns) {
    overlap_add(TRACE_ZPASS, ns);
}

void lift_overlap_trace_zpass_end(void) {
    lock(&overlap_lock);
    __atomic_store_n(&last_zpass_ns, overlap_now(), __ATOMIC_RELAXED);
#ifdef ME1_OVERLAP_TRACE
    memset(overlap_pending_writes, 0, sizeof overlap_pending_writes);
#endif
    unlock(&overlap_lock);
}

void lift_overlap_trace_vo_delivery(uint64_t admit_ticks, uint64_t delivered_ticks, int64_t del_arg) {
    lock(&overlap_lock);
    const uint64_t delivered = overlap_now(), admit = TRACE_LOAD(admit_ns), zpass = TRACE_TAKE(last_zpass_ns);
    __atomic_store_n(&delivery_ns, delivered, __ATOMIC_RELAXED);
    if (admit_ticks && admit && zpass) {
        overlap_add_locked(TRACE_ADMIT_TO_LAST_ZPASS, zpass > admit ? zpass - admit : 0);
        overlap_add_locked(TRACE_LAST_ZPASS_TO_VO, delivered - zpass);
#ifdef ME1_OVERLAP_TRACE
        for (unsigned i = 0; i < sizeof overlap_pending_writes / sizeof overlap_pending_writes[0]; ++i)
            overlap_add_locked(TRACE_WRITE_FIRST + i, overlap_pending_writes[i]);
#endif
    }
#ifdef ME1_OVERLAP_TRACE
    memset(overlap_pending_writes, 0, sizeof overlap_pending_writes);
#endif
    overlap_vo.del = del_arg;
    overlap_vo.paired_sub = overlap_vo.sub; overlap_vo.paired_prev = overlap_vo.prev;
    if (overlap_vo.submitted && overlap_vo.sub >= del_arg)
        ++overlap_vo.delta[overlap_vo.sub == del_arg ? 0 : overlap_vo.sub == del_arg + 1 ? 1 : 2];
    unlock(&overlap_lock);
#ifdef __SWITCH__
    if (admit_ticks && delivered_ticks >= admit_ticks)
        overlap_add(TRACE_VO_DELIVERY, armTicksToNs(delivered_ticks - admit_ticks));
#else
    (void)admit_ticks;
    (void)delivered_ticks;
#endif
}
#endif

int lift_telemetry_errno(void) { return __atomic_load_n(&telemetry_errno, __ATOMIC_ACQUIRE); }
const char *lift_session_build(void) { return session_build[0] ? session_build : NULL; }
const char *lift_session_run(void) { return session_run[0] ? session_run : NULL; }
int lift_session_append_audio(const char *data, unsigned long size, int final) {
    unsigned long limit = final ? AUDIO_LIMIT : AUDIO_LIMIT - AUDIO_FINAL_RESERVE;
    if (__atomic_exchange_n(&profile_lock, 1, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&writer_busy, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&telemetry_errno, EBUSY, __ATOMIC_RELEASE);
        __atomic_store_n(&profile_io_error, 1, __ATOMIC_RELEASE); return 0;
    }
    int ok = 0;
    if (session_active && data && size <= limit && audio_bytes <= limit - size) {
        audio_bytes += size; ok = telemetry_write(data, size);
    }
    unlock(&profile_lock); return ok;
}
static int append_profile_locked(const char *data, unsigned long size, int final) {
    enum { MARKER_RESERVE = 160 };
    unsigned long limit = (final ? PROFILE_LIMIT : PROFILE_LIMIT - PROFILE_FINAL_RESERVE) - MARKER_RESERVE;
    int ok = 0;
    if (session_active && telemetry_fd < 0
#ifdef ME1_DISABLE_SD_LOGS
        && 0
#endif
        ) telemetry_error("destination", ENOENT);
    else if (session_active && data) {
        if (size <= limit && profile_bytes <= limit - size) {
            profile_bytes += size; ok = telemetry_write(data, size);
        } else if (!profile_truncated) {
            char marker[MARKER_RESERVE];
            int n = snprintf(marker, sizeof marker, "build=%s run=%s tick=%llu PROFILE_TRUNCATED\n", session_build, session_run, (unsigned long long)__atomic_load_n(&telemetry_tick, __ATOMIC_RELAXED));
            profile_truncated = 1;
            if (n > 0 && (size_t)n < sizeof marker && profile_bytes <= PROFILE_LIMIT - (unsigned)n) {
                profile_bytes += (unsigned)n; (void)telemetry_write(marker, (size_t)n);
            }
        }
    }
    return ok;
}
int lift_session_append_profile(const char *data, unsigned long size, int final) {
    if (__atomic_exchange_n(&profile_lock, 1, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&writer_busy, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&telemetry_errno, EBUSY, __ATOMIC_RELEASE);
        __atomic_store_n(&profile_io_error, 1, __ATOMIC_RELEASE); return 0;
    }
    int ok=append_profile_locked(data,size,final);
    unlock(&profile_lock); return ok;
}
#define LIFT_SAMPLER_MARKED 1
#include "lift_sampler_pending.h"
void lift_profile_register(lift_profile_source source, void *context) {
    lock(&sample_lock);
    if (!profile_final) { profile_source = source; profile_context = context; }
    unlock(&sample_lock);
}
__attribute__((weak)) int lift_threads_sample_cpu(char *buf, size_t cap, int final) {
    (void)buf; (void)cap; (void)final; return 0;
}
int lift_profile_sample(uint64_t tick, int final) {
    char payload[4096] = {0}, cpu_buf[512] = {0}, clocks[160] = {0}, vkpc[512] = {0}, gate[1536] = {0}, line[8192];
#ifdef __SWITCH__
    extern void lift_perf_clock_format(char *, size_t) __attribute__((weak)); if(lift_perf_clock_format) lift_perf_clock_format(clocks,sizeof clocks);
#endif
    extern void lift_vkpc_format(char *, size_t) __attribute__((weak));
    if(lift_vkpc_format)lift_vkpc_format(vkpc,sizeof vkpc);
    if (__atomic_exchange_n(&sample_lock, 1, __ATOMIC_ACQUIRE)) return 0;
    if (profile_final || !session_active) { unlock(&sample_lock); return 0; }
    if (final) profile_final = 1;
    __atomic_store_n(&telemetry_tick, tick, __ATOMIC_RELAXED);
    extern void t63_gate_format(char*,size_t) __attribute__((weak));
    if(t63_gate_format)t63_gate_format(gate,sizeof gate);
    extern int lift_vc_present_boundary(uint64_t*) __attribute__((weak));
    uint64_t before=0,after=0; int bv=lift_vc_present_boundary?lift_vc_present_boundary(&before):0;
    extern void lift_profile_presentation_begin(void) __attribute__((weak));
    extern void lift_profile_presentation_end(char*,size_t,int) __attribute__((weak));
    if(lift_profile_presentation_begin)lift_profile_presentation_begin();
    uint64_t seq = ++telemetry_seq;
    int n = profile_source ? profile_source(payload, sizeof payload, profile_context) : 0;
    int av=lift_vc_present_boundary?lift_vc_present_boundary(&after):0;
    char present_bridge[160]; snprintf(present_bridge,sizeof present_bridge," present_bridge_valid=%d present_before=%llu present_after=%llu",bv && av && before==after,(unsigned long long)before,(unsigned long long)after);
    char presentation_cpu[320]={0};
    int ok = 0;
    if (n < 0) payload[0] = 0;
    if (n >= 0 && (size_t)n >= sizeof payload) (void)lift_session_append_profile("", PROFILE_LIMIT, final);
    else {
        for (int i = 0; i < n; i++) if (payload[i] == '\r' || payload[i] == '\n' || !payload[i]) payload[i] = ' ';
        if (n > 0) payload[n] = 0;
        int cn = lift_threads_sample_cpu(cpu_buf, sizeof cpu_buf, final);
        if (cn <= 0 || (size_t)cn >= sizeof cpu_buf) cpu_buf[0] = 0;
        if(lift_profile_presentation_end)lift_profile_presentation_end(presentation_cpu,sizeof presentation_cpu,cpu_buf[0]!=0);
        int len = snprintf(line, sizeof line, "build=%s run=%s tick=%llu SAMPLER seq=%llu errno=%d snapshot_busy=%d snapshot_error=%d final=%d %s%s%s %s%s%s%s%s%s%s\n",
                           session_build, session_run, (unsigned long long)tick, (unsigned long long)seq,
                           lift_telemetry_errno(), 0, n < 0, final, payload,
                           cpu_buf[0] ? " " : "", cpu_buf, clocks, vkpc[0] ? " " : "", vkpc, gate[0] ? " " : "", gate, present_bridge, presentation_cpu);
        if (len > 0 && (size_t)len < sizeof line) {
            ok = sampler_submit(line, (unsigned long)len, final);
        }
    }
    unlock(&sample_lock); return ok;
}
int lift_profile_write_failed(void) { return __atomic_load_n(&profile_io_error, __ATOMIC_ACQUIRE); }
static int session_write_all(int fd, const char *p, size_t n) {
    while (n) { ssize_t w=write(fd,p,n); if(boot_observing)lift_session_boot_trace("begin.write",w,w<0?errno:0,NULL); if (w<0 && errno==EINTR) continue; if (w<=0) { if(!w) errno=EIO; return 0; } p+=w; n-=(size_t)w; }
    return 1;
}
static int session_line(const char *kind, int fd) {
    char line[128];
    int n=snprintf(line,sizeof line,"%s build=%s run=%s\n",kind,session_build,session_run);
    if(boot_observing)lift_session_boot_trace("begin.format",n,n<0?errno:0,NULL);
    return n>0 && (size_t)n<sizeof line && session_write_all(fd,line,(size_t)n);
}
static int session_path_line(const char *path, const char *kind) {
#ifdef ME1_DISABLE_SD_LOGS
    (void)path; (void)kind; return 1;
#else
    /* Diagnostic15 on Horizon rejected the second writable open while the
     * reserved fd was live. RUN_BEGIN and RUN_END belong to that fd; retain
     * it for subsequent marks instead of reopening (or closing) the file. */
    if(partial_fd>=0 && !strcmp(path,reserved_partial_path)) {
        if(boot_observing)lift_session_boot_trace("begin.reuse",partial_fd,0,path);
        int ok=session_line(kind,partial_fd);
        int first=ok?0:errno;
        int rc=fsync(partial_fd);
        int error=rc?errno:0;if(rc && ok)first=error;
        if(boot_observing)lift_session_boot_trace("begin.fsync",rc,error,path);
        if(!ok || rc)errno=first;
        return ok && rc==0;
    }
    if(boot_observing)lift_session_boot_trace("begin.open.enter",0,0,path);
    int fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
    if(boot_observing)lift_session_boot_trace("begin.open",fd,fd<0?errno:0,path);
    if(fd<0) return 0;
    int ok=session_line(kind,fd), first=ok?0:errno;
    int rc=fsync(fd), error=rc?errno:0;
    if(boot_observing)lift_session_boot_trace("begin.fsync",rc,error,path);
    if(rc){if(ok)first=error;ok=0;}
    rc=close(fd);error=rc?errno:0;
    if(boot_observing)lift_session_boot_trace("begin.close",rc,error,path);
    if(rc){if(ok)first=error;ok=0;}
    if(!ok)errno=first;
    return ok;
#endif
}
void lift_session_end(void) {
    extern void lift_crash_mark_clean_exit(void) __attribute__((weak));
    if (lift_crash_mark_clean_exit) lift_crash_mark_clean_exit();
#if LIFT_DIAG_MEMCPY_HIST && defined(__SWITCH__)
    lift_memcpy_window_finish();
#endif
    pf_switch_stop();
    if (__atomic_exchange_n(&session_ending, 1, __ATOMIC_ACQ_REL) || !session_active) return;
#ifdef ME1_CP_UPSTREAM_DIAG
    cp_upstream_window_update(1);
#endif
#ifdef ME1_TRAMPOLINE_TOP_DIAG
    tramp_window_update(1);
#endif
    extern void lift_sampler_stop(void) __attribute__((weak));
    if (lift_sampler_stop) lift_sampler_stop();
    extern void lift_pc_sampler_stop(void) __attribute__((weak));
    if (lift_pc_sampler_stop) lift_pc_sampler_stop();
#if ME1_G3_TRACE
    g3_dump();
#endif
#if ME1_ORBIS_RHI_B0_TRACE
    extern void orbis_rhi_b0_on_close(void);
    orbis_rhi_b0_on_close();
#endif
#if ME1_ORBIS_RHI_B1_SHADOW
    extern void orbis_rhi_b1_shadow_on_close(void);
    orbis_rhi_b1_shadow_on_close();
#endif
#if ME1_L2_PASS_TIMING
    extern void me1_l2_pass_timing_on_close(void);
    me1_l2_pass_timing_on_close();
#endif
#if ME1_L2_EARLY_CONSUME
    extern void me1_l2_early_consume_on_close(void);
    me1_l2_early_consume_on_close();
#endif
    extern void lift_profile_final(void) __attribute__((weak));
    if (lift_profile_final) lift_profile_final();
#if OVERLAP_TRACE
    overlap_flush(1);
#endif
#if LIFT_DIAG_MAIN_CPU
    {
        char diag_path[512];
        if (lift_session_path(diag_path, sizeof diag_path, "diag-main-cpu.json")) {
            (void)lift_diag_main_cpu_dump(diag_path, lift_session_log_line);
        }
        if (lift_session_path(diag_path, sizeof diag_path, "diag-t21-cpu.json")) {
            (void)lift_diag_t21_cpu_dump(diag_path, lift_session_log_line);
        }
    }
#endif
    lock(&sample_lock);
#if defined(ME1_TELEM_RAM) && ME1_TELEM_RAM
    telem_ram_shutdown_and_flush();
#endif
    lock(&profile_lock);
    (void)sampler_flush_locked();
    if(__atomic_exchange_n(&writer_busy,0,__ATOMIC_RELAXED))telemetry_error("writer_busy",EBUSY);
    if(telemetry_fd>=0) {
        if(!session_line("RUN_END",telemetry_fd))telemetry_error("write_end",errno);
        if(fsync(telemetry_fd)!=0)telemetry_error("fsync_end",errno);
        if(close(telemetry_fd)!=0)telemetry_error("close",errno);
        telemetry_fd=-1;
    }
    session_active=0;
    unlock(&profile_lock);
    unlock(&sample_lock);
    if(lift_capture_exit_active()) {
        /* An SD failure must not trigger a fallback open during auto-exit. */
        if(partial_fd>=0) {
            if(!session_line("RUN_END",partial_fd))lift_capture_io_report("session_RUN_END",errno);
            if(fsync(partial_fd))lift_capture_io_report("session_RUN_END_sync",errno);
        } else lift_capture_io_report("session_RUN_END_missing",ENOENT);
    } else if(!session_path_line(session_path,"RUN_END"))lift_capture_io_report("session_RUN_END",errno);
    if(session_log_fd>=0) { if(!session_line("RUN_END",session_log_fd))lift_capture_io_report("log_RUN_END",errno); if(fsync(session_log_fd))lift_capture_io_report("log_sync_end",errno); }
}
int lift_session_start(const char *path,const char *build,uint64_t a,uint64_t b) {
    lift_session_boot_trace("start.enter",session_active,0,path);
    if(session_active) return 1;
    if(lift_capture_exit_active()&&!lift_capture_exit_closed()){errno=EBUSY;return 0;}
    if(!path || !build || strlen(path)>=sizeof session_path || strlen(build)!=32) return 0;
    for(unsigned i=0;i<32;i++) if(!((build[i]>='0' && build[i]<='9') || (build[i]>='a' && build[i]<='f'))) return 0;
    strcpy(session_path,path); strcpy(session_build,build);
    lift_diag_main_cpu_session_reset();
    int run_length=snprintf(session_run,sizeof session_run,"%016llx%016llx",(unsigned long long)a,(unsigned long long)b);
    lift_session_boot_trace("start.run.format",run_length,run_length<0?errno:0,path);
    lift_session_boot_trace("start.identity",1,0,session_path);
    lift_session_boot_trace("start.atexit.enter",0,0,session_path);
    {
        extern void lift_crash_install_atexit(void) __attribute__((weak));
        if (lift_crash_install_atexit) lift_crash_install_atexit();
    }
    errno=0; /* atexit does not promise an errno value on failure. */
    int rc=atexit(lift_session_end);
    lift_session_boot_trace("start.atexit",rc,rc?errno:0,session_path);
    if(rc) return 0;
    boot_observing=1;
    int ok=session_path_line(session_path,"RUN_BEGIN");
    boot_observing=0;
    lift_session_boot_trace("start.RUN_BEGIN",ok,ok?0:errno,session_path);
    if(!ok) return 0;
#if OVERLAP_TRACE
    lock(&overlap_lock);
    memset(overlap_metrics, 0, sizeof overlap_metrics);
    overlap_frames = 0;
    memset(&overlap_vo, 0, sizeof overlap_vo); overlap_closed = 0;
    unlock(&overlap_lock);
    overlap_flip_enter = 0;
#endif
#ifdef ME1_TRAMPOLINE_TOP_DIAG
    lock(&sample_lock);
    tramp_run_start_ms = armTicksToNs(armGetSystemTick()) / 1000000ull;
    unlock(&sample_lock);
#endif
#ifdef ME1_CP_UPSTREAM_DIAG
    lock(&sample_lock);
    cp_upstream_run_ms = armTicksToNs(armGetSystemTick()) / 1000000ull;
    unlock(&sample_lock);
#endif
    session_active=1; return 1;
}
int lift_session_attach_path(const char *path) {
#ifdef ME1_DISABLE_SD_LOGS
    (void)path; return 1;
#else
    char resolved[512];
    if(!lift_session_path(resolved,sizeof resolved,path))return 0;
    path=resolved;
    lock(&profile_lock);
    int ok=0;
    if(telemetry_fd>=0) {unlock(&profile_lock);return 0;}
    if(session_active && path && strlen(path)<sizeof session_extra_path && strcmp(path,session_path)) {
        telemetry_fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
        if(telemetry_fd<0)telemetry_report("open",errno,0);
        else {
            strcpy(session_extra_path,path);
            ok=session_line("RUN_BEGIN",telemetry_fd);
            if(!ok)telemetry_report("write_begin",errno,0);
            if(fsync(telemetry_fd)!=0){telemetry_report("fsync_begin",errno,0);ok=0;}
        }
    } else if(session_active)telemetry_report("attach",EINVAL,0);
    unlock(&profile_lock); if(ok && session_dir[0])sync_dir(session_dir);
#if defined(ME1_TELEM_RAM) && ME1_TELEM_RAM
    if (ok) telem_ram_start_thread();
#endif
    return ok;
#endif
}
void lift_session_attach_log(int fd) {
    if(!session_active || fd<0) return;
    session_log_fd=fd; (void)session_line("RUN_BEGIN",fd); (void)fsync(fd);
}

static void sync_dir(const char *path) {
 int saved=errno, first=0, failed=0;
 int fd=open(path,O_RDONLY);
 if(fd<0){failed=1;first=errno;lift_session_boot_trace("dir.open",fd,first,path);}
 else {
  int rc=fsync(fd), error=rc?errno:0;
  if(rc){failed=1;first=error;}
  lift_session_boot_trace("dir.fsync",rc,error,path);
  rc=close(fd);error=rc?errno:0;
  if(rc){if(!failed)first=error;failed=1;lift_session_boot_trace("dir.close",rc,error,path);}
 }
#ifdef __SWITCH__
 Result commit=fsdevCommitDevice("sdmc");
 if(R_FAILED(commit))lift_session_boot_trace("dir.commit",(int64_t)commit,0,path);
#endif
 errno=failed?first:saved;
}
/* Only this startup path creates directories. mkdir is the collision test and
 * reservation in one operation; stat-before-create would allow two starters. */
static int directory(const char *path) {
 if(mkdir(path,0777)==0){
  char parent[384]; size_t len=strlen(path);
  if(len<sizeof parent){memcpy(parent,path,len+1); char *slash=strrchr(parent,'/'); if(slash && slash!=parent){*slash=0;sync_dir(parent);}}
  sync_dir(path);
  return 1;
 }
 if(errno!=EEXIST)return 0;
 struct stat st;return stat(path,&st)==0 && S_ISDIR(st.st_mode);
}
static int parents(const char *path) {
 char tmp[384];size_t n=strlen(path);if(n>=sizeof tmp){errno=ENAMETOOLONG;return 0;}
 memcpy(tmp,path,n+1);char *start=strchr(tmp,':');start=start?start+2:tmp+(*tmp=='/');
 for(char *p=start;*p;p++)if(*p=='/'){*p=0;if(!directory(tmp))return 0;*p='/';}
 return directory(tmp);
}
const char *lift_session_directory(void){return session_dir[0]?session_dir:NULL;}
int lift_session_path(char *out,size_t capacity,const char *path){
 if(!out||!capacity||!path){errno=EINVAL;return 0;}
 if(!session_dir[0]) {
#ifdef __SWITCH__
  errno=ENOTCONN;return 0;
#endif
  size_t n=strlen(path);if(n>=capacity){errno=ENAMETOOLONG;return 0;}memcpy(out,path,n+1);return 1;}
 const char *name=strrchr(path,'/');name=name?name+1:path;
 if(!*name||!strcmp(name,".")||!strcmp(name,"..")){errno=EINVAL;return 0;}
 int n=snprintf(out,capacity,"%s/%s",session_dir,name);
 if(n<0||(size_t)n>=capacity){errno=ENAMETOOLONG;return 0;}return 1;
}
int lift_session_emergency_fd(void){return emergency_fd;}
int lift_session_fatal_write(const char *data,unsigned long size){pf_switch_failure();/* Fatal batches use the preopened emergency descriptor if the primary sink
 * fails (including short writes or fsync). Never retry forever or open a file. */
 if(!data || size>65536)return 0;
 if(raw_record(fatal_fd,data,(size_t)size))return 1;
 return raw_record(emergency_fd,data,(size_t)size);}
int lift_session_failure(const char*phase,const char*operation,int64_t result,uint64_t size,int32_t memory_type,uint32_t bits){pf_switch_failure();
 Emergency w={{0},0};em_text(&w,"FAILURE schema=1 build=");em_text(&w,session_build);em_text(&w," run=");em_text(&w,session_run);
 em_text(&w," phase=");em_text(&w,phase);em_text(&w," operation=");em_text(&w,operation);em_text(&w," result_available=");em_uint(&w,result!=INT64_MIN);em_text(&w," result=");em_int(&w,result);
 em_text(&w," size=");em_uint(&w,size);em_text(&w," memory_type=");em_int(&w,memory_type);em_text(&w," memory_type_bits=");em_uint(&w,bits);w.text[w.n++]='\n';
 int ok=raw_record(emergency_fd,w.text,w.n);(void)raw_record(fatal_fd,w.text,w.n);return ok;
}
int lift_session_buffer_failure(const char *phase,const LiftBufferAllocationFailure *r){pf_switch_failure();
 if(!r)return 0;
 Emergency w={{0},0};
 em_text(&w,"FAILURE schema=2 build=");em_text(&w,session_build);
 em_text(&w," run=");em_text(&w,session_run);
 em_text(&w," phase=");em_text(&w,phase);
 em_text(&w," operation=vmaCreateBuffer result_available=1 result=");em_int(&w,r->result);
 em_text(&w," size=");em_uint(&w,r->size);
 em_text(&w," buffer_usage=");em_uint(&w,r->buffer_usage);
 em_text(&w," buffer_flags=");em_uint(&w,r->buffer_flags);
 em_text(&w," memory_usage=");em_uint(&w,r->memory_usage);
 em_text(&w," allocation_flags=");em_uint(&w,r->allocation_flags);
 em_text(&w," required_flags=");em_uint(&w,r->required_flags);
 em_text(&w," preferred_flags=");em_uint(&w,r->preferred_flags);
 em_text(&w," requested_memory_type_bits=");em_uint(&w,r->requested_memory_type_bits);
 em_text(&w," pool_present=");em_uint(&w,r->pool_present);
 em_text(&w," memory_type=-1 memory_requirements_available=0");w.text[w.n++]='\n';
 int ok=raw_record(emergency_fd,w.text,w.n);
 (void)raw_record(fatal_fd,w.text,w.n);return ok;
}
int lift_session_phase(const char*phase,const char*operation){
 Emergency w={{0},0};em_text(&w,"PHASE build=");em_text(&w,session_build);em_text(&w," run=");em_text(&w,session_run);em_text(&w," phase=");em_text(&w,phase);em_text(&w," operation=");em_text(&w,operation);w.text[w.n++]='\n';return raw_record(emergency_fd,w.text,w.n);
}
int lift_session_mark(const char*tag){
 if(!tag||partial_fd<0)return 0;
 size_t n=0;while(n<65536&&tag[n])++n;if(n==65536){errno=EMSGSIZE;return 0;}
 /* Incident snapshots are multiline and may exceed the emergency formatter's
  * bounded fields. Preserve the complete payload without heap/stdio or locks. */
 Emergency w={{0},0};em_text(&w,"build=");em_text(&w,session_build);em_text(&w," run=");em_text(&w,session_run);em_text(&w," phase=");
 return raw_record(partial_fd,w.text,w.n)&&raw_record(partial_fd,tag,n)&&raw_record(partial_fd,"\n",1);
}

int lift_session_reserve(const char *root,const char *build,uint64_t a,uint64_t b){
 lift_session_boot_trace("reserve.enter",session_active,0,root);
 if(session_active)return 1;
 if(lift_capture_exit_active()&&!lift_capture_exit_closed()){errno=EBUSY;return 0;}
 if(!root||!build||strlen(build)!=32){errno=EINVAL;return 0;}
 for(unsigned i=0;i<32;i++)if(!((build[i]>='0'&&build[i]<='9')||(build[i]>='a'&&build[i]<='f'))){errno=EINVAL;return 0;}
 char parent[320];int n=snprintf(parent,sizeof parent,"%s/%s",root,build);
 if(n<0||(size_t)n>=sizeof parent){errno=ENAMETOOLONG;return 0;}
 if(!parents(parent))return 0;
 for(unsigned attempt=0;attempt<65536;attempt++){
  n=snprintf(session_dir,sizeof session_dir,"%s/%016llx%016llx",parent,(unsigned long long)a,(unsigned long long)b);
  if(n<0||(size_t)n>=sizeof session_dir){session_dir[0]=0;errno=ENAMETOOLONG;return 0;}
  if(mkdir(session_dir,0777)==0){
   sync_dir(parent); sync_dir(session_dir);
   break;
  }
  if(errno!=EEXIST||attempt==65535){session_dir[0]=0;return 0;}
  if(++b==0)++a;
 }
 char path[512];
 #ifndef ME1_DISABLE_SD_LOGS
 if(!lift_session_path(path,sizeof path,"emergency.log"))goto fail;
 lift_session_boot_trace("reserve.emergency.enter",0,0,path);
 emergency_fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_APPEND,0666);
 lift_session_boot_trace("reserve.emergency",emergency_fd,emergency_fd<0?errno:0,path);if(emergency_fd<0)goto fail;
 #endif
 if(!lift_session_path(path,sizeof path,"t8-fatal.log"))goto fail;
 lift_session_boot_trace("reserve.fatal.enter",0,0,path);
 fatal_fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_APPEND,0666);
 lift_session_boot_trace("reserve.fatal",fatal_fd,fatal_fd<0?errno:0,path);if(fatal_fd<0)goto fail;
 #ifndef ME1_DISABLE_SD_LOGS
 if(!lift_session_path(path,sizeof path,"session.partial"))goto fail;
 lift_session_boot_trace("reserve.partial.enter",0,0,path);
 partial_fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_APPEND,0666);
 lift_session_boot_trace("reserve.partial",partial_fd,partial_fd<0?errno:0,path);if(partial_fd<0)goto fail;
 strcpy(reserved_partial_path,path);
 #endif
 lift_session_boot_trace("reserve.start.enter",0,0,path);
 if(!lift_session_start(path,build,a,b))goto fail;
 #ifndef ME1_DISABLE_SD_LOGS
 if(!session_line("RUN_BEGIN",emergency_fd)||fsync(emergency_fd))goto fail;
 #endif
 if(!session_line("RUN_BEGIN",fatal_fd)||fsync(fatal_fd))goto fail;
 sync_dir(session_dir);
 (void)lift_session_mark("session_reserved");lift_session_boot_trace("reserve.complete",1,0,path);return 1;
fail:
 {int saved=errno;lift_session_boot_trace("reserve.fail",0,saved,path);if(emergency_fd>=0)close(emergency_fd);if(fatal_fd>=0)close(fatal_fd);if(partial_fd>=0)close(partial_fd);emergency_fd=fatal_fd=partial_fd=-1;session_active=0;session_dir[0]=0;reserved_partial_path[0]=0;errno=saved;return 0;}
}

/* Dedicated binary stream through existing durable raw_record writer, no
 * profile budget and no ring mutex. Open before guest; only writer task writes.
 * Retain .partial and all committed blocks on fatal, short write or fsync error. */
static int pf_fd=-1;
static char pf_partial[512],pf_complete[512];
int lift_pf_open(void){
 if(!lift_session_path(pf_partial,sizeof pf_partial,"guest-functions.partial") ||
    !lift_session_path(pf_complete,sizeof pf_complete,"guest-functions.bin"))return 0;
 pf_fd=open(pf_partial,O_CREAT|O_EXCL|O_WRONLY,0666);
 if(pf_fd<0){lift_session_boot_trace("profiler.open",-1,errno,pf_partial);return 0;}
 sync_dir(pf_partial);return 1;
}
int lift_pf_write(const void*data,size_t n,void*ctx){
 (void)ctx;int ok=raw_record(pf_fd,data,n);
 if(!ok)lift_session_boot_trace("profiler.write",-1,errno,pf_partial);
 return ok;
}
void lift_pf_close(int complete){
 int ok=1, first=0;
 if(pf_fd>=0){
  if(fsync(pf_fd)){first=errno;ok=0;}
  if(close(pf_fd)){if(ok)first=errno;ok=0;}pf_fd=-1;
 }
 if(complete&&ok){if(rename(pf_partial,pf_complete)){first=errno;ok=0;}else sync_dir(pf_complete);}
 if(!complete||!ok)lift_session_boot_trace("profiler.partial",-1,ok?0:first,pf_partial);
 if(!ok)errno=first;
}

/* After final log flush: all aliases are invalidated before closing. */
void lift_session_detach_log(int fd){if(session_log_fd==fd)session_log_fd=-1;}
void lift_session_close_files(void){
 int *owned[]={&telemetry_fd,&partial_fd,&fatal_fd,&emergency_fd};
 const char *names[]={"telemetry_final_close","session_partial_close","session_fatal_close","session_emergency_close"};
 for(unsigned i=0;i<4;i++){int fd=*owned[i];*owned[i]=-1;lift_capture_fd_close(fd,names[i]);}
 /* The ring owns session_log_fd and closes it through lift_log_close. */
 session_log_fd=-1;
}
