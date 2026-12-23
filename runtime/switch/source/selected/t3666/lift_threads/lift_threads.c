#include "partial-mode.h"
#include "lift_terminal_runtime.h"
#include "profiler.h"
#define Thread LiftNxThread
#include "lift_2c0.h"
#include "lift_affinity_policy.h"
#include "lift_thread_cpu_fmt.h"
#undef Thread
#include "guest_context.h"
#include "lift_thread_state.h"
#include "lift_sync.h"
#include "lift_sema_lock_release.h"
#include "lift_diag.h"
#include "lift_wait_profile.h"
#include "lift_frame_accounting.h"
#ifdef __SWITCH__
#include "t3192_join.h"
#endif
#include "lift_audio_timing.h"
#include "lift_hle_observer.h"
/* Cooperative guest threads (fibers) for the lifted corpus: NRO + host bench.
 * Replaces runtime/bare/threads.c (not edited). Same model: every guest thread owns a host
 * stack and a guest stack, and blocking HLE calls hand the CPU to the next runnable one.
 * Differences from bare: (1) no timer-IRQ preemption, (2) me1_thread_create publishes a
 * complete context and the host shim calls me1_switch_to only after pthread_create returns,
 * (3) deterministic
 * round-robin, so host logs are reproducible, (4) every first start / finish is logged
 * (LIFT_THREAD ...). ctx_switch / call_guest_thread come from bare/threads.S (assembled
 * from a sed copy). Guest memory is `guest` (arena pointer). */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifndef __SWITCH__
#include <sched.h>
#endif
#include "lift_guest_arena.h"

#define THREAD_MAX 48
#define NATIVE_STACK_SIZE (4u*1024u*1024u)
#ifdef LIFT_HLE_OBSERVER
_Static_assert(THREAD_MAX + 1 == LIFT_HLE_OBSERVER_SLOTS, "observer slot coverage");
#endif
#ifndef HOST_STACK_SIZE
#define HOST_STACK_SIZE (256u * 1024u)
#endif
#define GUEST_STACK_SIZE 0x100000u
#define GUEST_STACK_BASE 0x06000000u
#ifdef LIFT_PROFILE_ME2
#define TLS_BLOCK 0x1000u
typedef struct {
    uint32_t module_id;
    uint64_t image_offset, init_size, total_size, alignment, tls_offset;
} LiftTlsModule;
extern const LiftTlsModule lift_tls_modules[];
extern const size_t lift_tls_module_count;
#else
#define TLS_BLOCK 0x200u
#endif
enum { TH_FREE, TH_RUNNABLE, TH_RUNNING, TH_DONE };

typedef struct { uint64_t gpr[12], sp, nzcv, vec[64], fpcr, fpsr; } ThreadCtx;
_Static_assert(offsetof(ThreadCtx, sp)==96, "stack ABI");
_Static_assert(offsetof(ThreadCtx, nzcv)==104, "nzcv ABI");
_Static_assert(offsetof(ThreadCtx, vec)==112, "vector ABI");
_Static_assert(offsetof(ThreadCtx, fpcr)==624, "fpcr ABI");
_Static_assert(offsetof(ThreadCtx, fpsr)==632, "fpsr ABI");
_Static_assert(sizeof(ThreadCtx)==640, "context ABI");
typedef struct {
    ThreadCtx ctx;
    LiftGuestContext cpu;
    uint64_t guest_fn, guest_arg, guest_sp, tls_off, result;
    unsigned run_count;
    uint64_t generation;
    int state, detached, native_bound;
    int native_created,native_ready,native_launching,native_joining;
    int native_core;
    int ps4_priority;
    uint64_t ps4_affinity,ps4_attr;
#ifdef __SWITCH__
    Thread os_thread;
#else
    pthread_t os_thread;
#endif
    char host_stack[HOST_STACK_SIZE] __attribute__((aligned(16)));
} LiftGuestThread;

void me1_yield(void);
static int has_runnable_other(int cur);
static int has_runnable_locked(int cur);
extern void ctx_switch(ThreadCtx *from, ThreadCtx *to);
extern uint64_t call_guest_thread(uint64_t fn, uint64_t base, uint64_t sp, uint64_t fs, uint64_t arg);
static uint64_t pf_call_guest_thread(uint64_t a,uint64_t b,uint64_t c,uint64_t d,uint64_t e){pf_event(PF_ROOT,0,0);uint64_t v=call_guest_thread(a,b,c,d,e);pf_event(PF_END,0,0);return v;}

extern void *recomp_lookup_guest(uint64_t rip);

static LiftMutex thread_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_THREAD);
static LiftMutex sema_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE);
static uint64_t thread_epoch;
static LiftCond thread_changed;
static int thread_cond_ready;
static uint64_t wait_now_ns(void) { struct timespec ts;clock_gettime(CLOCK_MONOTONIC,&ts);return (uint64_t)ts.tv_sec*1000000000ull+ts.tv_nsec; }
static uint64_t wait_deadline(uint64_t ns) { uint64_t now=wait_now_ns();return ns>UINT64_MAX-now ? UINT64_MAX : now+ns; }
static uint64_t wait_left(uint64_t until) { uint64_t now=wait_now_ns();return until==UINT64_MAX ? UINT64_MAX : now<until?until-now:0; }
int me1_wait_concurrent(void);
int me1_sema_wait_ns(int id,uint64_t timeout_ns);
int me1_thread_join_ns(int idx,uint64_t timeout_ns);
#define KEY_MAX 64
static uint64_t g_tls_values[THREAD_MAX + 1][KEY_MAX];
/* Keys are monotonic, never recycled (KeyDelete is an HLE no-op). All
 * accesses to the frontier use atomics; rows start zero in static storage. */
static int g_key_next = 1;
_Static_assert(__atomic_always_lock_free(sizeof(uint64_t), 0), "TLS values need lock-free atomics");
_Static_assert(__atomic_always_lock_free(sizeof(int), 0), "TLS keys need lock-free atomics");
static LiftGuestThread g_threads[THREAD_MAX];
static ThreadCtx g_main_ctx;
static LiftGuestContext g_main_cpu;
static uint64_t g_tls_base;
static int g_started, g_main_state = TH_RUNNING;
static int native_enabled;
#ifdef __SWITCH__
static uint32_t native_core_mask,native_core_next;
static uint64_t native_authorized_mask;
/* Effective process rights, never physical core counts or PS4 affinity metadata. */
static uint32_t native_select_mask(uint64_t allowed, unsigned count) {
 if(!allowed || allowed>UINT32_MAX)return 0;
 uint32_t selected=0;
 for(unsigned k=0;k<32 && count;k++)if(allowed&(UINT64_C(1)<<k)){selected|=1u<<k;--count;}
 return count?0:selected;
}
static uint32_t g_main_os_handle;
static uint32_t g_thread_os_handles[THREAD_MAX];
extern void __attribute__((weak)) lift_session_log_line(const char *line);
static int native_verify_affinity(int slot,int core,uint64_t generation) {
 s32 ideal=-1;u64 applied=0,tid=0;Result rc=svcGetThreadCoreMask(&ideal,&applied,CUR_THREAD_HANDLE);
 Result trc=svcGetThreadId(&tid,CUR_THREAD_HANDLE);int cpu=svcGetCurrentProcessorNumber();
 uint64_t preferred=core>=0 && core<64?1ull<<core:0;
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 uint64_t requested=lift_affinity_six_available(native_authorized_mask)
  ? (slot==-1 ? lift_affinity_nth(native_authorized_mask,0)
     : (slot==21 ? lift_affinity_nth(native_authorized_mask,1) : (uint64_t)native_core_mask))
  : preferred;
#else
 uint64_t requested=lift_affinity_guest_mask(native_authorized_mask,preferred);
#endif
 fprintf(stderr,"LIFT_NATIVE_AFFINITY slot=%d generation=%llu tid=%llu requested=0x%llx applied=0x%llx ideal=%d cpu=%d query=0x%x tid_rc=0x%x\n",slot,(unsigned long long)generation,(unsigned long long)tid,(unsigned long long)requested,(unsigned long long)applied,ideal,cpu,rc,trc);
 int ok=!(rc || trc || !tid || !lift_affinity_binding_valid(native_authorized_mask,preferred,applied,ideal,cpu));
 if(!ok && lift_session_log_line) {
  char msg[256];
  int n=snprintf(msg,sizeof msg,"AFFINITY_ABORT slot=%d expected_core=%d ideal=%d cpu=%d applied=0x%llx rc=0x%x tid_rc=0x%x",
   slot,core,ideal,cpu,(unsigned long long)applied,rc,trc);
  if(n>0 && (size_t)n<sizeof msg) lift_session_log_line(msg);
 }
 return ok ? 0 : -1;
}
#endif
/* Only the main guest thread contributes. Nested waits belong to the outer scope. */
static uint64_t lift_wait_ns[LIFT_WAIT_COUNT], lift_wait_active_ns;
static uint64_t lift_wait_latest[4], lift_wait_finish_ns;
static _Thread_local unsigned lift_wait_depth;
static _Thread_local uint64_t frame_wait_tokens[32];
static _Thread_local uint64_t lift_wait_cpu_start;
uint64_t lift_wait_begin(unsigned kind) {
#ifdef __SWITCH__
 Thread *self=threadGetSelf();
 if(!self || !self->handle || self->handle!=__atomic_load_n(&g_main_os_handle,__ATOMIC_ACQUIRE)) return 0;
#else
 return 0;
#endif
 if(lift_wait_depth<32){static const unsigned kinds[]={LF_FLIP,LF_FLIP,LF_EVENT,LF_SPIN,LF_TIMER};frame_wait_tokens[lift_wait_depth]=lf_enter(kind<5?kinds[kind]:LF_REST);}else (void)lf_enter(LF_KINDS);
 if(lift_wait_depth++) return 1;
#ifdef __SWITCH__
 if(kind==LIFT_WAIT_SPIN) { u64 ticks=0; lift_wait_cpu_start=R_SUCCEEDED(svcGetInfo(&ticks,InfoType_ThreadTickCount,self->handle,TickCountInfo_Total)) ? ticks+1 : 0; }
#else
 (void)kind;
#endif
 return wait_now_ns()+2;
}
void lift_wait_end(unsigned kind,uint64_t token) {
 if(!token) return;
 if(lift_wait_depth&&lift_wait_depth<=32)lf_leave(frame_wait_tokens[lift_wait_depth-1]);
 if(lift_wait_depth) --lift_wait_depth;
 if(token>1 && kind<LIFT_WAIT_COUNT) {
  uint64_t now=wait_now_ns(), start=token-2;
  if(now>=start) __atomic_fetch_add(&lift_wait_ns[kind],now-start,__ATOMIC_RELAXED);
#ifdef __SWITCH__
  if(kind==LIFT_WAIT_SPIN && lift_wait_cpu_start) { u64 ticks=0; Thread *self=threadGetSelf();
   if(self && R_SUCCEEDED(svcGetInfo(&ticks,InfoType_ThreadTickCount,self->handle,TickCountInfo_Total)) && ticks>=lift_wait_cpu_start-1)
    __atomic_fetch_add(&lift_wait_active_ns,armTicksToNs(ticks-(lift_wait_cpu_start-1)),__ATOMIC_RELAXED);
  }
#endif
 }
}
void lift_wait_finish_sample(uint64_t ns) { __atomic_store_n(&lift_wait_finish_ns,ns,__ATOMIC_RELAXED); }
void lift_wait_snapshot(LiftWaitSample *out) { if(!out)return; uint64_t *p=(uint64_t*)out;
 for(unsigned i=0;i<4;i++)p[i]=__atomic_load_n(&lift_wait_latest[i],__ATOMIC_RELAXED); }
static _Thread_local unsigned native_backoff_rounds,native_yield_rounds,native_time_ticks;
static _Thread_local uint64_t native_last_yield_ns;
_Thread_local unsigned lift_native_spin_left __attribute__((visibility("hidden")))=64;
unsigned long long lift_native_yields,lift_native_sleeps;
int me1_thread_launch(int idx);
static void native_reap_detached(void);
static _Thread_local int g_current_idx = -1;
_Thread_local unsigned lift_preemptive_mode __attribute__((visibility("hidden")));
/* T731: observation only; no scheduling/affinity changes. Native pause and
 * semaphore-condition elapsed times include time to be scheduled again. */
static _Thread_local uint64_t audio_observed_wait_ns;
int lift_audio_thread_sample(uint64_t *cpu_ns,uint64_t *generation,uint64_t *wait_ns) {
 *cpu_ns=*generation=*wait_ns=0;
#ifdef __SWITCH__
 if(g_current_idx!=18 || !lift_preemptive_mode)return -1;
 *generation=g_threads[18].generation;*wait_ns=audio_observed_wait_ns;
 Thread *self=threadGetSelf();if(!self || !self->handle)return -2;
 u64 ticks=0;Result rc=svcGetInfo(&ticks,InfoType_ThreadTickCount,self->handle,TickCountInfo_Total);
 if(R_SUCCEEDED(rc))*cpu_ns=armTicksToNs(ticks);
 return (int)rc;
#else
 return -1;
#endif
}

unsigned lift_thread_switches;
static unsigned g_thread_events;
static uint64_t g_last_time_value;
static unsigned g_time_calls, g_time_same, g_time_yields;
static int g_exp3_main_yield7 = -1;
static int exp3_main_yield7(void) {
 int value=__atomic_load_n(&g_exp3_main_yield7,__ATOMIC_ACQUIRE);
 if(value>=0)return value;
 int detected=access("sdmc:/switch/me1-main-yield7.enable",F_OK)==0;
 int expected=-1;__atomic_compare_exchange_n(&g_exp3_main_yield7,&expected,detected,0,__ATOMIC_RELEASE,__ATOMIC_ACQUIRE);
 return __atomic_load_n(&g_exp3_main_yield7,__ATOMIC_ACQUIRE);
}
int me1_exp3_main_yield7_enabled(void) { return exp3_main_yield7(); }

/* Per-owner evidence counts actual HLE entries and slow spin probes, not FPS.
 * Log only the first event and powers of two >=1024, plus the final count.
 * TLS avoids races and distinguishes reused slots with their generation. */
static _Thread_local uint64_t native_progress_count;
static void native_progress(const char *event) {
 if(!lift_preemptive_mode)return;
 uint64_t n=++native_progress_count;
 if(n==1 || (n>=1024 && !(n&(n-1))))
  fprintf(stderr,"LIFT_NATIVE_PROGRESS slot=%d generation=%llu events=%llu event=%s\n",g_current_idx,(unsigned long long)(g_current_idx<0?0:g_threads[g_current_idx].generation),(unsigned long long)n,event);
}
/* Step3a attachment API for an already reserved slot. No native guest launcher. */
int me1_wait_concurrent(void) { return lift_preemptive_mode!=0; }
int me1_native_threads_enabled(void) { return native_enabled; }
static void native_pause(unsigned round,unsigned migration_yield_rounds) {
 uint64_t audio_wait_start=g_current_idx==18?wait_now_ns():0;
 uint64_t wait_token=lift_wait_enter(round<=migration_yield_rounds ? LIFT_WAIT_SPIN : LIFT_WAIT_SLEEP);
 if(round<=migration_yield_rounds) {
  __atomic_fetch_add(&lift_native_yields,1,__ATOMIC_RELAXED);
#ifdef __SWITCH__
  svcSleepThread(YieldType_WithCoreMigration);
#else
  sched_yield();
#endif
 } else {
  __atomic_fetch_add(&lift_native_sleeps,1,__ATOMIC_RELAXED);
#ifdef __SWITCH__
  svcSleepThread(round<64?50000:100000);
#else
  struct timespec pause={0,round<64?50000:100000};nanosleep(&pause,NULL);
#endif
 }
 lift_wait_leave(round<=migration_yield_rounds ? LIFT_WAIT_SPIN : LIFT_WAIT_SLEEP,wait_token);
 if(audio_wait_start)audio_observed_wait_ns+=wait_now_ns()-audio_wait_start;
}
/* HLE entry resets only short-spin streaks. Explicit yields keep an independent
 * streak across HLE calls, decaying after a2ms gap of useful/nonpolling work. */
static void native_backoff(void) {native_progress("spin");lift_native_spin_left=64;native_pause(++native_backoff_rounds,3);}
static void native_owner_yield(void) {
 uint64_t now=wait_now_ns();
 if(now-native_last_yield_ns>2000000ull)native_yield_rounds=0;
 native_last_yield_ns=now;native_pause(++native_yield_rounds,g_current_idx==-1&&exp3_main_yield7()?7:3);
}
/* Dispatch quota (cooperative scheduler fairness).  The guest scheduler is cooperative: a guest thread that
 * spins on a condition another fiber must change (UE3 FlushAsyncLoading: _fn_0x73ffe0 polls [R12+0x78] while
 * the loader workers are RUNNABLE) never gives the CPU away, because it calls no blocking HLE.  Every
 * lift_yield_quota indirect dispatches (me1_diag_block / lift_diag_block call lift_quota_tick) the running fiber
 * yields if another one is RUNNABLE.  Off (0) unless -DLIFT_YIELD_QUOTA=N or ME1_YIELD_QUOTA=N (host).  It never
 * yields while the fiber is inside an HLE (lift_hle_enter/leave around host_shim_hit: a guest callback made by
 * an HLE may sit under runtime locks); after resuming nothing carries over from before the yield: the dispatch
 * SAVE frame (x8-x15, v0-v31, NZCV, RIP) lives on the fiber's own host stack, and HLE activation frames are only
 * read between the trampoline and its HLE, never across a dispatch. */
#ifndef LIFT_YIELD_QUOTA
#define LIFT_YIELD_QUOTA 4096u
#endif
unsigned lift_yield_quota = LIFT_YIELD_QUOTA;
#ifdef LIFT_STACK_PROBE
/* High-water mark of every worker fibre's host stack (painted 0xA5 at creation): bytes used, 0 = never touched. */
void lift_stack_report(void) {
    lift_mutex_lock(&thread_lock);
    unsigned maxused = 0; int maxslot = -1;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (g_threads[i].state == TH_FREE) continue;
        const unsigned char *b = (const unsigned char *)g_threads[i].host_stack;
        unsigned off = 0;
        while (off < HOST_STACK_SIZE && b[off] == 0xA5) off++;
        unsigned used = HOST_STACK_SIZE - off;
        if (used > maxused) { maxused = used; maxslot = i; }
        LIFT_DIAG_PRINTF("LIFT_STACK slot=%d used=%u of=%u\n", i, used, (unsigned)HOST_STACK_SIZE);
    }
    LIFT_DIAG_PRINTF("LIFT_STACK_MAX slot=%d used=%u of=%u\n", maxslot, maxused, (unsigned)HOST_STACK_SIZE);
    lift_mutex_unlock(&thread_lock);
}
#endif
unsigned long long lift_quota_yields, lift_quota_skipped_hle;
/* OS-thread TLS: cooperative fibers still share one owner's quota; native owners
 * have separate counters. Assembly uses the same local-exec TLS ABI as guest_context.S. */
_Thread_local unsigned lift_quota_left __attribute__((visibility("hidden"))) = 0xffffffffu;
#ifdef LIFT_SPIN_BENCH_COUNTERS
/* Diagnostic only; no stores on the production fast path. Slow calls count
 * quota exhaustion, not necessarily an actual yield (guards still apply). */
unsigned long long lift_spin_fast_hits __attribute__((visibility("hidden")));
unsigned long long lift_spin_slow_calls __attribute__((visibility("hidden")));
#endif
static _Thread_local unsigned g_hle_depth[THREAD_MAX + 1];
void lift_hle_enter(void) { pf_event(PF_HLE_IN,0,0); native_progress("hle");if(lift_preemptive_mode){native_backoff_rounds=0;lift_native_spin_left=64;} int s=__atomic_load_n(&g_current_idx,__ATOMIC_RELAXED)+1; if(s>=0 && s<=THREAD_MAX) __atomic_fetch_add(&g_hle_depth[s],1,__ATOMIC_RELAXED); }
void lift_hle_leave(void) { pf_event(PF_HLE_OUT,0,0);
 int s=__atomic_load_n(&g_current_idx,__ATOMIC_RELAXED)+1;
 if(s>=0 && s<=THREAD_MAX) {
  unsigned n=__atomic_load_n(&g_hle_depth[s],__ATOMIC_RELAXED);
  while(n && !__atomic_compare_exchange_n(&g_hle_depth[s],&n,n-1,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) {}
 }
}
void lift_quota_tick(void) {
    if (lift_preemptive_mode) return;
    if (__builtin_expect(lift_quota_left > 1u, 1)) { lift_quota_left--; return; }
    lift_quota_left = lift_yield_quota ? lift_yield_quota : 0xffffffffu;
    if (!lift_yield_quota || !__atomic_load_n(&g_started,__ATOMIC_ACQUIRE)) return;
    int s = __atomic_load_n(&g_current_idx,__ATOMIC_RELAXED) + 1;
    if (s < 0 || s > THREAD_MAX) return;
    if (__atomic_load_n(&g_hle_depth[s],__ATOMIC_RELAXED)) { __atomic_fetch_add(&lift_quota_skipped_hle,1,__ATOMIC_RELAXED); return; }
    if (!has_runnable_other(g_current_idx)) return;
    __atomic_fetch_add(&lift_quota_yields,1,__ATOMIC_RELAXED);
#ifdef LIFT_STACK_PROBE
    if ((lift_quota_yields & 0x3fffu) == 0) lift_stack_report();
#endif
    if (lift_quota_yields <= 16u || (lift_quota_yields & 0xffffu) == 0)
        LIFT_DIAG_PRINTF("LIFT_QUOTA_YIELD n=%llu slot=%d\n", lift_quota_yields, g_current_idx);
    me1_yield();
}

int me1_threads_bind_current(int idx) {
 lift_sync_assert_unlocked();
 if (lift_preemptive_mode || g_current_idx!=-1 || idx<0 || idx>=THREAD_MAX) return -1;
 for(unsigned i=0;i<=THREAD_MAX;i++)if(g_hle_depth[i])return -1;
 lift_mutex_lock(&thread_lock);LiftGuestThread *t=&g_threads[idx];
 if(t->state!=TH_RUNNABLE || t->native_bound){lift_mutex_unlock(&thread_lock);return -1;}
 t->native_bound=1;__atomic_store_n(&t->state,TH_RUNNING,__ATOMIC_RELEASE);
 lift_mutex_unlock(&thread_lock);
 g_current_idx=idx;native_progress_count=0;lift_preemptive_mode=1;lift_quota_left=0xffffffffu;native_backoff_rounds=0;lift_native_spin_left=64;
 lift_guest_context_activate(&t->cpu);
 return 0;
}
uint64_t me1_terminal_generation(void) { int s=g_current_idx;return s>=0 && s<THREAD_MAX?__atomic_load_n(&g_threads[s].generation,__ATOMIC_RELAXED):0; }
void me1_threads_complete_current(uint64_t result) {
 lift_sync_assert_unlocked();if(!lift_preemptive_mode || g_current_idx<0)return;
#ifdef __SWITCH__
 lift_frame_lifetime(1,g_current_idx,g_threads[g_current_idx].generation,__atomic_load_n(&g_thread_os_handles[g_current_idx],__ATOMIC_ACQUIRE));
#endif
#ifdef LIFT_HLE_OBSERVER
 lift_hle_observer_retire(g_current_idx);
#endif
 fprintf(stderr,"LIFT_NATIVE_PROGRESS slot=%d generation=%llu events=%llu event=done\n",g_current_idx,(unsigned long long)g_threads[g_current_idx].generation,(unsigned long long)native_progress_count);
 lift_mutex_lock(&thread_lock);LiftGuestThread *t=&g_threads[g_current_idx];
 t->result=result;t->native_bound=0;
 __atomic_store_n(&t->state,t->detached && !t->native_created?TH_FREE:TH_DONE,__ATOMIC_RELEASE);
 if(thread_cond_ready)lift_cond_broadcast(&thread_changed);
 lift_mutex_unlock(&thread_lock);
 g_current_idx=-1;lift_preemptive_mode=0;lift_quota_left=0xffffffffu;
 memset(g_hle_depth,0,sizeof(g_hle_depth));lift_guest_context_activate(NULL);
}
static int native_join_result_impl(int idx,uint64_t ns,uint64_t *value) {
 lift_sync_assert_unlocked();if(idx<0 || idx>=THREAD_MAX || idx==g_current_idx)return -1;
 uint64_t until=wait_deadline(ns);
 lift_mutex_lock(&thread_lock);LiftGuestThread *t=&g_threads[idx];uint64_t gen=t->generation;
 if(t->state==TH_FREE || t->detached || t->native_joining){lift_mutex_unlock(&thread_lock);return -1;}
 /* One joiner per generation: reserve before any wait so a second joiner fails at entry
  * and only the reserving joiner can wait for/close the OS thread. Released on every
  * early exit of this generation; a reused slot (new generation) resets it on create. */
 t->native_joining=1;
 if(lift_leaving()){t->native_joining=0;lift_mutex_unlock(&thread_lock);return (int)0x8002003c;}
 LiftCond *cond=lift_cond_ensure(&thread_changed,&thread_cond_ready);
 while(t->state!=TH_DONE) {
  if(lift_leaving()){t->native_joining=0;lift_mutex_unlock(&thread_lock);return (int)0x8002003c;}
  uint64_t left=wait_left(until);
  if(!left){t->native_joining=0;lift_mutex_unlock(&thread_lock);return (int)0x8002003c;}
  int rc=lift_cond_wait_ns(cond,&thread_lock,left);
  if(t->generation!=gen){lift_mutex_unlock(&thread_lock);return -1;}
  if(t->state==TH_FREE || t->detached){t->native_joining=0;lift_mutex_unlock(&thread_lock);return -1;}
  if(rc && rc!=ETIMEDOUT){t->native_joining=0;lift_mutex_unlock(&thread_lock);return -1;}
 }
 uint64_t result=t->result;
 if(!t->native_created)t->native_joining=0;
 else {
  lift_mutex_unlock(&thread_lock);
#ifdef __SWITCH__
  Result rc=lift_frame_join_os(&t->os_thread,(int)(t-g_threads),t->generation);if(!rc)__atomic_store_n(&g_thread_os_handles[idx],0u,__ATOMIC_RELEASE);
#else
  int rc=pthread_join(t->os_thread,NULL);
#endif
  lift_mutex_lock(&thread_lock);
  if(rc){t->native_joining=0;lift_mutex_unlock(&thread_lock);return -1;}
  t->native_created=t->native_ready=t->native_joining=0;
 }
 __atomic_store_n(&t->state,TH_FREE,__ATOMIC_RELEASE);
 lift_mutex_unlock(&thread_lock);*value=result;return 0;
}
static int native_join_result(int idx,uint64_t ns,uint64_t *value) {uint64_t token=lf_enter_detail(LF_JOIN,(uint64_t)(idx+1));int rc=native_join_result_impl(idx,ns,value);lf_leave(token);return rc;}
int me1_thread_join_ns(int idx,uint64_t ns) {uint64_t value=0;int rc=native_join_result(idx,ns,&value);return rc?rc:(int)value;}
int me1_thread_join_value(int idx,uint64_t *value) {return native_join_result(idx,UINT64_MAX,value);}

static void thread_event(const char *kind,int slot,int aux) {
 unsigned n=__atomic_add_fetch(&g_thread_events,1,__ATOMIC_RELAXED);
 if(n<=4096u) LIFT_DIAG_PRINTF("HOST_THREAD_EVENT n=%u kind=%s slot=%d aux=%d\n",n,kind,slot,aux);
}

static int has_runnable_locked(int cur) {
    if (cur != -1 && g_main_state == TH_RUNNABLE) return 1;
    for (int i = 0; i < THREAD_MAX; i++)
        if (i != cur && g_threads[i].state == TH_RUNNABLE) return 1;
    return 0;
}

static int has_runnable_other(int cur) {
 lift_mutex_lock(&thread_lock);int yes=has_runnable_locked(cur);lift_mutex_unlock(&thread_lock);return yes;
}
static void state_set(LiftGuestThread *t,int state) { __atomic_store_n(&t->state,state,__ATOMIC_RELEASE); }
/* lift_equeue.c: an infinite wait with no other runnable fiber can never be released. */
int me1_has_runnable_other(void) {
 return __atomic_load_n(&g_started,__ATOMIC_ACQUIRE) && has_runnable_other(__atomic_load_n(&g_current_idx,__ATOMIC_RELAXED));
}

/* Bind the scheduler main CPU on the OS thread which actually runs guest code.
 * Initialization may happen on the UI thread; TLS activation does not migrate. */
void me1_threads_activate_main(void) {
    static __thread int bound;
    if(!native_enabled && !bound) { lift_2c0_bind("guest-cooperative",1); bound=1; }
    g_current_idx=-1;native_progress_count=0;lift_preemptive_mode=native_enabled;native_backoff_rounds=0;lift_native_spin_left=64;
    memset(g_hle_depth,0,sizeof(g_hle_depth));
    lift_quota_left=lift_yield_quota?lift_yield_quota:0xffffffffu;
    lift_guest_context_activate(&g_main_cpu);
}

void me1_threads_init(uint64_t tls_base) {
    lift_mutex_lock(&thread_lock);
    /* Cooperative fibers stay the default. Native OS threads are opt-in: the env var
     * (host/QEMU) or a ME1_NATIVE_1CORE=1 build (Switch has no launch environment). */
    const char *native=getenv("ME1_NATIVE_THREADS");
    native_enabled=native && native[0]=='1' && !native[1];
#if defined(LIFT_NATIVE_1CORE) || defined(LIFT_NATIVE_2CORE)
    native_enabled=1;
#endif
#ifdef __SWITCH__
    if(native_enabled) {
        u64 mask=0;Result rc=svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0);
        native_authorized_mask=rc?0:mask;
        unsigned cores=1;
#ifdef LIFT_NATIVE_2CORE
        cores=2;
#endif
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
        /* Fixed 6-core layout (cpypwn/bloodborne-ounce, bb_switch_sched.c, GPL-2.0-or-later):
         * Core 0=main, Core 1=t21, Core 2=Stage A, Core 3=Stage B, Cores 4-5=guest/aux. */
        cores=2;
        native_core_mask=(rc || !lift_affinity_six_available(mask)) ? 0
         : (uint32_t)(lift_affinity_nth(mask,4)|lift_affinity_nth(mask,5));
#elif defined(LIFT_T73_SIX_CORE)
        cores=4;
        native_core_mask=rc?0:lift_affinity_guest_four(mask);
#else
        native_core_mask=rc?0:native_select_mask(mask,cores);
#endif
        native_core_next=native_core_mask?(unsigned)__builtin_ctz(native_core_mask):0;
        fprintf(stderr,"LIFT_NATIVE_POLICY enabled=1 cores=%u priority=0x2c process_mask=0x%llx mask=0x%x query=0x%x stack=%u\n",cores,(unsigned long long)mask,native_core_mask,rc,NATIVE_STACK_SIZE);
        /* No silent downgrade, invalid launch or use of unavailable cores. */
        if(!native_core_mask)abort();
    }
#else
    if(native_enabled)fprintf(stderr,"LIFT_NATIVE_POLICY enabled=1 stack=%u affinity=inherit\n",NATIVE_STACK_SIZE);
#endif
    lift_guest_context_reset(&g_main_cpu);
    me1_threads_activate_main();
#ifdef LIFT_HLE_OBSERVER
    for (int slot = -1; slot < THREAD_MAX; ++slot) lift_hle_observer_reset(slot);
#endif
    g_tls_base=tls_base; __atomic_store_n(&g_started,1,__ATOMIC_RELEASE); __atomic_store_n(&g_current_idx,-1,__ATOMIC_RELEASE); g_main_state=TH_RUNNING; __atomic_store_n(&g_thread_events,0,__ATOMIC_RELAXED);
#ifdef LIFT_PROFILE_ME2
    /* PS4Recomp lifted helpers (e.g. _recomp_vpcmpistri) read FS:[0x70] as the
     * host LiftGuestContext* pointer for the current thread. */
    if (guest && g_tls_base) {
        *(uint64_t *)(void *)(guest + g_tls_base + 0x70) = (uint64_t)(uintptr_t)&g_main_cpu;
    }
#endif
    {
        const char *q = getenv("ME1_YIELD_QUOTA");
        if (q && *q) lift_yield_quota = (unsigned)strtoul(q, NULL, 0);
        lift_quota_left = lift_yield_quota ? lift_yield_quota : 0xffffffffu;
        LIFT_DIAG_PRINTF("LIFT_YIELD_QUOTA %u\n", lift_yield_quota);
    }
    for(int i=0;i<THREAD_MAX;i++) __atomic_store_n(&g_threads[i].state,TH_FREE,__ATOMIC_RELEASE);
    for(int i=0;i<=THREAD_MAX;i++) __atomic_store_n(&g_hle_depth[i],0,__ATOMIC_RELAXED);
    lift_mutex_unlock(&thread_lock);
#ifdef LIFT_WG_ENABLED
    lift_wg_start();
#endif
}
static ThreadCtx *slot_ctx(int idx) { return idx < 0 ? &g_main_ctx : &g_threads[idx].ctx; }

static void thread_start(void) {
 lift_mutex_lock(&thread_lock);int slot=__atomic_load_n(&g_current_idx,__ATOMIC_RELAXED);LiftGuestThread *t=&g_threads[slot];
 t->run_count++;state_set(t,TH_RUNNING);
 uint64_t fn=t->guest_fn,arg=t->guest_arg,gsp=t->guest_sp,tls=t->tls_off;
 LIFT_DIAG_PRINTF("LIFT_THREAD start slot=%d run=%u fn=0x%llx arg=0x%llx\n",slot,t->run_count,(unsigned long long)fn,(unsigned long long)arg);
 lift_mutex_unlock(&thread_lock);lift_sync_assert_unlocked();
 uint64_t host_fn=(uint64_t)(uintptr_t)recomp_lookup_guest(fn),result=0;
 if(host_fn && !lift_leaving()) {
  jmp_buf leave_env;
  if(setjmp(leave_env)==0){lift_leave_set_unwind_target(&leave_env);result=pf_call_guest_thread(host_fn,(uint64_t)(uintptr_t)guest,gsp,tls,arg);}
  lift_leave_set_unwind_target(NULL);
 }
 else if(!host_fn) fprintf(stderr,"LIFT_THREAD no_lifted_code fn=0x%llx\n",(unsigned long long)fn);
#ifdef LIFT_HLE_OBSERVER
 lift_hle_observer_retire(slot);
#endif
 lift_mutex_lock(&thread_lock);t->result=result;state_set(t,t->detached?TH_FREE:TH_DONE);
 LIFT_DIAG_PRINTF("LIFT_THREAD done slot=%d result=0x%llx\n",slot,(unsigned long long)result);
 if(thread_cond_ready)lift_cond_broadcast(&thread_changed);
 lift_mutex_unlock(&thread_lock);for(;;) me1_yield();
}

void me1_yield(void) {
 lift_sync_assert_unlocked();
 extern void lift_pm4_resume(void) __attribute__((weak));
 /* Native mode: no scheduler pumps PM4 on yield; guest spin-waits on EOP labels must still drain the queue. */
 if (lift_preemptive_mode) {if(lift_pm4_resume) lift_pm4_resume();native_owner_yield();return;}
 if(lift_pm4_resume) lift_pm4_resume();
 lift_mutex_lock(&thread_lock);
 if(!g_started) {lift_mutex_unlock(&thread_lock);return;}
 int cur=__atomic_load_n(&g_current_idx,__ATOMIC_RELAXED),next=-2;
 if(!has_runnable_locked(cur)) {thread_event("yield_no_runnable",cur,-1);lift_mutex_unlock(&thread_lock);return;}
 for(int k=1;k<=THREAD_MAX+1;k++) {
  int c=((cur+1+k)%(THREAD_MAX+1))-1;if(c==cur)continue;
  if(c==-1?g_main_state==TH_RUNNABLE:g_threads[c].state==TH_RUNNABLE){next=c;break;}
 }
 if(next==-2){thread_event("yield_no_runnable",cur,-1);lift_mutex_unlock(&thread_lock);return;}
 if(cur==-1)g_main_state=TH_RUNNABLE;else if(g_threads[cur].state==TH_RUNNING)state_set(&g_threads[cur],TH_RUNNABLE);
 if(next==-1)g_main_state=TH_RUNNING;else state_set(&g_threads[next],TH_RUNNING);
 __atomic_store_n(&g_current_idx,next,__ATOMIC_RELEASE);__atomic_add_fetch(&lift_thread_switches,1,__ATOMIC_RELAXED);
 thread_event("yield",cur,next);ThreadCtx *from=slot_ctx(cur),*to=slot_ctx(next);LiftGuestContext *cpu=next<0?&g_main_cpu:&g_threads[next].cpu;
 lift_mutex_unlock(&thread_lock);lift_sync_assert_unlocked();lift_guest_context_activate(cpu);ctx_switch(from,to);
}

/* The worker is fully published by me1_thread_create before this call.  Switch now, as bare
 * does, but never expose a partially initialized context to the worker. */
void me1_switch_to(int idx) {
 if (lift_preemptive_mode) return;
 lift_sync_assert_unlocked();lift_mutex_lock(&thread_lock);int cur=__atomic_load_n(&g_current_idx,__ATOMIC_RELAXED);
 if(!g_started || idx<0 || idx>=THREAD_MAX || g_threads[idx].state!=TH_RUNNABLE){lift_mutex_unlock(&thread_lock);return;}
 if(cur==-1)g_main_state=TH_RUNNABLE;else if(g_threads[cur].state==TH_RUNNING)state_set(&g_threads[cur],TH_RUNNABLE);
 state_set(&g_threads[idx],TH_RUNNING);__atomic_store_n(&g_current_idx,idx,__ATOMIC_RELEASE);
 thread_event("switch_to",cur,idx);__atomic_add_fetch(&lift_thread_switches,1,__ATOMIC_RELAXED);
 ThreadCtx *from=slot_ctx(cur),*to=&g_threads[idx].ctx;LiftGuestContext *cpu=&g_threads[idx].cpu;
 lift_mutex_unlock(&thread_lock);lift_sync_assert_unlocked();lift_guest_context_activate(cpu);ctx_switch(from,to);
}

#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
static int me1_thread_create_partial(uint64_t fn, uint64_t arg);
int me1_thread_create(uint64_t fn, uint64_t arg) {
 if(!lift_partial_enter())lift_partial_park();
 int rc=me1_thread_create_partial(fn,arg);lift_partial_leave();return rc;
}
static int me1_thread_create_partial(uint64_t fn, uint64_t arg)
#else
int me1_thread_create(uint64_t fn, uint64_t arg)
#endif
{
#ifdef LIFT_PROFILE_ME2
 {
  extern void me2_rlog_line(const char *s) __attribute__((weak));
  if (me2_rlog_line) {
   char tbuf[128];
   snprintf(tbuf, sizeof tbuf, "ME2_THREAD_CREATE_ENTER fn=0x%llx arg=0x%llx",
            (unsigned long long)fn, (unsigned long long)arg);
   me2_rlog_line(tbuf);
  }
 }
#endif
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 if(lift_partial_stopped())lift_partial_park();
#endif
    if(native_enabled)native_reap_detached();
    lift_mutex_lock(&thread_lock);
    if(!g_started){lift_mutex_unlock(&thread_lock);return -1;}
    for (int i = 0; i < THREAD_MAX; i++) {
        LiftGuestThread *t = &g_threads[i];
        if (t->state != TH_FREE) continue;
        uint64_t gsp = GUEST_STACK_BASE + (uint64_t)i * GUEST_STACK_SIZE + GUEST_STACK_SIZE - 0x200;
        uint64_t tls;
#ifdef LIFT_PROFILE_ME2
        uint64_t tls_delta = (uint64_t)(i + 1) * TLS_BLOCK;
        if (gsp + 0x1000 > LIFT_GUEST_SIZE || g_tls_base < tls_delta ||
            g_tls_base - tls_delta < TLS_BLOCK) { lift_mutex_unlock(&thread_lock); return -1; }
        tls = g_tls_base - tls_delta;
        memset(guest + tls - TLS_BLOCK, 0, TLS_BLOCK);
        for (size_t module = 0; module < lift_tls_module_count; ++module) {
            const LiftTlsModule *m = &lift_tls_modules[module];
            if (m->init_size && m->image_offset + m->init_size <= LIFT_GUEST_SIZE &&
                m->tls_offset >= m->init_size && m->tls_offset + m->total_size <= TLS_BLOCK)
                memcpy(guest + tls - m->tls_offset, guest + m->image_offset,
                       (size_t)m->init_size);
        }
#else
        tls = g_tls_base + (uint64_t)(i + 1) * TLS_BLOCK;
        if(gsp+0x1000>LIFT_GUEST_SIZE || tls+0x400>LIFT_GUEST_SIZE){lift_mutex_unlock(&thread_lock);return -1;}
        memset(guest + tls, 0, TLS_BLOCK);
#endif
        *(uint64_t *)(void *)(guest + tls) = tls;             /* FS:[0] TCB self pointer */
#ifdef LIFT_PROFILE_ME2
        *(uint64_t *)(void *)(guest + tls + 0x70) = (uint64_t)(uintptr_t)&t->cpu;
#else
        *(uint64_t *)(void *)(guest + tls + 0x70) = tls;
#endif
        memset(&t->ctx, 0, sizeof t->ctx);
        /* Previous owner has retired before TH_FREE. Clear the entire row
         * before state_set(TH_RUNNABLE)'s release / thread_lock publication.
         * Binding/launch takes thread_lock before installing this slot in TLS. */
        for(int key=0;key<KEY_MAX;key++)
            __atomic_store_n(&g_tls_values[i][key],0,__ATOMIC_RELAXED);
        lift_guest_context_reset(&t->cpu);
#ifdef LIFT_STACK_PROBE
        memset(t->host_stack, 0xA5, sizeof t->host_stack);
#endif
        __atomic_store_n(&t->guest_fn,fn,__ATOMIC_RELEASE); t->generation=++thread_epoch; t->guest_arg = arg; t->guest_sp = gsp; t->tls_off = tls; t->result = 0; t->detached = 0; t->native_bound=0;
        t->native_created=t->native_ready=t->native_launching=t->native_joining=0;
        t->ps4_priority=700;t->ps4_affinity=UINT64_MAX;t->ps4_attr=0;
        t->run_count = 0;
        t->ctx.gpr[11] = (uint64_t)(uintptr_t)thread_start;
        t->ctx.sp = (uint64_t)(uintptr_t)(t->host_stack + HOST_STACK_SIZE - 16);
        t->ctx.gpr[8] = tls;
        t->ctx.gpr[9] = (uint64_t)(uintptr_t)guest;
#ifdef LIFT_HLE_OBSERVER
        lift_hle_observer_reset(i);
#endif
        __atomic_store_n(&g_hle_depth[i+1],0,__ATOMIC_RELAXED);
        state_set(t,TH_RUNNABLE);
        LIFT_DIAG_PRINTF("LIFT_THREAD created slot=%d fn=0x%llx\n", i, (unsigned long long)fn);
        thread_event("created", i, (int)(fn & 0x7fffffff));
        lift_mutex_unlock(&thread_lock);
        return i;
    }
    fprintf(stderr, "LIFT_THREAD create_failed no free slot\n");
    lift_mutex_unlock(&thread_lock);
    return -1;
}

int me1_thread_join(int idx) {
 lift_sync_assert_unlocked();if(lift_preemptive_mode)return me1_thread_join_ns(idx,UINT64_MAX);if(idx<0 || idx>=THREAD_MAX)return -1;
 lift_mutex_lock(&thread_lock);LiftGuestThread *t=&g_threads[idx];uint64_t gen=t->generation;
 if(t->state==TH_FREE){lift_mutex_unlock(&thread_lock);return -1;}
 for(int guard=0;t->state!=TH_DONE && guard<100000;guard++) {
  if(lift_leaving()){lift_mutex_unlock(&thread_lock);return -1;}
  lift_mutex_unlock(&thread_lock);me1_yield();lift_mutex_lock(&thread_lock);
  if(t->state==TH_FREE || t->generation!=gen){lift_mutex_unlock(&thread_lock);return -1;}
 }
 int rc=(int)t->result;state_set(t,TH_FREE);lift_mutex_unlock(&thread_lock);return rc;
}
int me1_thread_detach(int idx) {
 if(idx<0 || idx>=THREAD_MAX)return -1;lift_mutex_lock(&thread_lock);
 if(g_threads[idx].state==TH_DONE && !g_threads[idx].native_created)state_set(&g_threads[idx],TH_FREE);else g_threads[idx].detached=1;
 if(thread_cond_ready)lift_cond_broadcast(&thread_changed);
 lift_mutex_unlock(&thread_lock);return 0;
}
int me1_current_slot(void) { return __atomic_load_n(&g_current_idx,__ATOMIC_RELAXED); }
/* T4051: remember which slot/KThread tag holds sema_lock so a mutex_recovered
 * event names the thread that exited without unlocking. The hooks live in
 * lift_mutex_failure.c and are weak for host links that omit that unit. */
extern void lift_mutex_watch_acquire(const void*,int,uint32_t) __attribute__((weak));
extern void lift_mutex_watch_release(const void*,uint32_t) __attribute__((weak));
static inline uint32_t sema_thread_tag(void) {
#ifdef __SWITCH__
 return (uint32_t)threadGetCurHandle();
#else
 return (uint32_t)(uintptr_t)pthread_self();
#endif
}
static inline void sema_lock_touch(void) {
 if(lift_mutex_watch_acquire)lift_mutex_watch_acquire(&sema_lock,me1_current_slot(),sema_thread_tag());
}
static inline void sema_lock_acquire(void) {
 lift_mutex_lock(&sema_lock);
 sema_lock_touch();
}
static inline void sema_lock_release(void) {
 /* T4065/T4067: only the thread the kernel attributes sema_lock to may unlock
  * it; T4067 emits sema_lock_foreign_release to the terminal sink on refusal. */
 lift_sema_lock_release(&sema_lock,sema_thread_tag(),me1_current_slot());
}
uint64_t me1_threads_current_guest_fn(void) { int s=me1_current_slot();return s<0?UINT64_C(0x80):__atomic_load_n(&g_threads[s].guest_fn,__ATOMIC_ACQUIRE); }
int me1_thread_count(void) { int n=0;for(int i=0;i<THREAD_MAX;i++)n+=__atomic_load_n(&g_threads[i].state,__ATOMIC_ACQUIRE)!=TH_FREE;return n; }

/* Host and NRO cooperative equivalent of the bare timer preemption around
 * tight time-poll loops.  Yield periodically even when CNTVCT advances, and
 * immediately after a few unchanged reads. */
void me1_time_yield(uint64_t value) {
 if (lift_preemptive_mode) {
  if((++native_time_ticks&63u)==0)native_owner_yield();
#if defined(__aarch64__)
  else __asm__ volatile("isb" ::: "memory");
#endif
  return;
 }
 lift_mutex_lock(&thread_lock);int yield=0;
 if(has_runnable_locked(g_current_idx)) {
  if(value==g_last_time_value)g_time_same++;else g_time_same=0;
  g_last_time_value=value;g_time_calls++;
  if((g_time_calls&63u)==0 || g_time_same>=4u) {
   yield=1;if(g_time_yields<16u)LIFT_DIAG_PRINTF("HOST_TIME_YIELD n=%u slot=%d value=0x%llx same=%u\n",++g_time_yields,me1_current_slot(),(unsigned long long)value,g_time_same);
  }
 }
 lift_mutex_unlock(&thread_lock);if(yield){lift_sync_assert_unlocked();me1_yield();}
}

/* TLS keys */

/* Exactly one guest owner uses each row (main = THREAD_MAX). Native owners
 * have OS TLS g_current_idx; cooperative fibers switch that index serially.
 * Key creation never clears live rows: never-issued columns are already zero,
 * and set/get reject unissued keys. A shared key must be passed by the caller's
 * usual synchronization; TLS values are not a cross-thread publication channel.
 * Relaxed value atomics also avoid C data races for accidental multiple main
 * attachments, without promising isolation for that unsupported usage. */
int me1_key_create(void) {
    int key=__atomic_load_n(&g_key_next,__ATOMIC_RELAXED);
    while(key<KEY_MAX) {
        if(__atomic_compare_exchange_n(&g_key_next,&key,key+1,0,
                                       __ATOMIC_RELAXED,__ATOMIC_RELAXED))return key;
    }
    return -1; /* Saturates: no overflow even after repeated exhaustion. */
}
static int key_row(int key) {
    if(key<=0 || key>=KEY_MAX || key>=__atomic_load_n(&g_key_next,__ATOMIC_RELAXED))return -1;
    int s=me1_current_slot();
    return s==-1?THREAD_MAX:s>=0 && s<THREAD_MAX?s:-1;
}
void me1_key_set(int key,uint64_t v) {
    int row=key_row(key);
    if(row>=0)__atomic_store_n(&g_tls_values[row][key],v,__ATOMIC_RELAXED);
}
uint64_t me1_key_get(int key) {
    int row=key_row(key);
    return row>=0?__atomic_load_n(&g_tls_values[row][key],__ATOMIC_RELAXED):0;
}

/* Semaphores: PS4 kernel semantics adapted from shadPS4 f952
 * src/core/libraries/kernel/threads/semaphore.cpp (OrbisSem, GPL-2.0-or-later,
 * Copyright 2024 shadPS4 Emulator Project): need/signal counts, max_count,
 * immediate take when tokens suffice, FIFO (attr==1) or priority-ordered waiter
 * list, Signal grants in list order skipping waiters whose need exceeds the
 * tokens, Cancel (ECANCELED, count=setCount or init when negative), Delete
 * (EACCES), Poll (EBUSY). Each waiter owns its result, so delete/recreate of the
 * slot can never hand a stale waiter the new object's tokens.
 * Kept cooperative deviations (not needed for C1/C2): cooperative waits poll with
 * at most `tries` yields and then time out, ignore the timeout value and never
 * write back the remaining time; handles stay small slot integers. */
#define SEMA_MAX 512
#define SEMA_PENDING 1
#define SCE_SEMA_OK 0
#define SCE_SEMA_ESRCH ((int)0x80020003)
#define SCE_SEMA_EACCES ((int)0x8002000d)
#define SCE_SEMA_EBUSY ((int)0x80020010)
#define SCE_SEMA_EINVAL ((int)0x80020016)
#define SCE_SEMA_ETIMEDOUT ((int)0x8002003c)
#define SCE_SEMA_ECANCELED ((int)0x80020055)
typedef struct SemaWaiter { struct SemaWaiter *next; int need, priority, result;
 LiftCond cond; int cond_ready;
#ifdef LIFT_WG_ENABLED
 int diag_slot; uint64_t diag_deadline;
#endif
} SemaWaiter;
static struct { int count, used, max, init, fifo; uint64_t generation; SemaWaiter *waiters; } g_semas[SEMA_MAX];
static uint64_t sema_epoch;
static int main_ps4_priority = 700;
static int sema_valid(int id) { return id>0 && id<SEMA_MAX && g_semas[id].used; }
static void sema_wake_waiter(SemaWaiter *w) { if(w && w->cond_ready)lift_cond_signal(&w->cond); }
static void sema_wake_all(void) {
 for(int id=1;id<SEMA_MAX;id++)if(g_semas[id].used)
  for(SemaWaiter *w=g_semas[id].waiters;w;w=w->next)sema_wake_waiter(w);
}
/* Snapshot at entry, before sema_lock: setters own thread_lock. Never nest
 * the thread/service locks or re-sort an already queued waiter on Setprio. */
static int sema_snapshot_priority(void) {
 lift_mutex_lock(&thread_lock);
 int s=me1_current_slot();
 int priority=s>=0 && s<THREAD_MAX ? g_threads[s].ps4_priority : main_ps4_priority;
 lift_mutex_unlock(&thread_lock);
 return priority;
}
/* AddWaiter: FIFO appends; priority inserts before the first lower-priority (greater number) waiter. */
static void sema_add_waiter(int id,SemaWaiter *w) {
 SemaWaiter **p=&g_semas[id].waiters;
 if(g_semas[id].fifo)while(*p)p=&(*p)->next;
 else while(*p && (*p)->priority<=w->priority)p=&(*p)->next;
 w->next=*p;*p=w;
}
static void sema_remove_waiter(int id,SemaWaiter *w) {
 for(SemaWaiter **p=&g_semas[id].waiters;*p;p=&(*p)->next)if(*p==w){*p=w->next;return;}
}
/* Resolve every waiter of a slot with `result` (Cancel/Delete). Returns how many there were. */
static int sema_release_all(int id,int result) {
 int n=0;for(SemaWaiter *w=g_semas[id].waiters,*next;w;w=next){next=w->next;w->next=NULL;w->result=result;sema_wake_waiter(w);n++;}
 g_semas[id].waiters=NULL;return n;
}
int me1_sema_create_ex(int initial,int max,int fifo) {
 sema_lock_acquire();for(int i=1;i<SEMA_MAX;i++)if(!g_semas[i].used) {
  g_semas[i].used=1;g_semas[i].count=initial;g_semas[i].init=initial;g_semas[i].max=max;g_semas[i].fifo=fifo;
  g_semas[i].waiters=NULL;g_semas[i].generation=++sema_epoch;
  thread_event("sema_create",me1_current_slot(),i);sema_lock_release();return i;
 }
 sema_lock_release();return -1;
}
/* Legacy runtime entry: unbounded maximum, FIFO grant order. */
int me1_sema_create(int initial) { return me1_sema_create_ex(initial,0x7fffffff,1); }
int me1_sema_signal_n(int id,int n) {
 sema_lock_acquire();if(!sema_valid(id)){sema_lock_release();return SCE_SEMA_ESRCH;}
 if((int64_t)g_semas[id].count+n>(int64_t)g_semas[id].max){sema_lock_release();return SCE_SEMA_EINVAL;}
 g_semas[id].count+=n;int granted=0;
 for(SemaWaiter **p=&g_semas[id].waiters;*p;) {
  SemaWaiter *w=*p;if(w->need>g_semas[id].count){p=&w->next;continue;}
  *p=w->next;w->next=NULL;g_semas[id].count-=w->need;w->result=SCE_SEMA_OK;sema_wake_waiter(w);granted++;
 }
 (void)granted;
 thread_event("sema_signal",me1_current_slot(),id);sema_lock_release();return SCE_SEMA_OK;
}
int me1_sema_signal(int id) { return me1_sema_signal_n(id,1)==SCE_SEMA_OK?0:-1; }
int me1_sema_cancel(int id,int set_count,int *num_waiters) {
 sema_lock_acquire();if(!sema_valid(id)){sema_lock_release();return SCE_SEMA_ESRCH;}
 int n=sema_release_all(id,SCE_SEMA_ECANCELED);if(num_waiters)*num_waiters=n;
 g_semas[id].count=set_count<0?g_semas[id].init:set_count;
 sema_lock_release();return SCE_SEMA_OK;
}
/* sceKernelDeleteSema used to be an unhandled stub: handles were never recycled, the table filled up,
 * sceKernelCreateSema failed and the guest spun on sceKernelWaitSema(-1) (long2: slot 29 starved).
 * Delete now also resolves parked waiters with EACCES, as OrbisSem::Delete. */
int me1_sema_delete(int id) {
 sema_lock_acquire();if(!sema_valid(id)){sema_lock_release();return -1;}
 sema_release_all(id,SCE_SEMA_EACCES);g_semas[id].used=0;g_semas[id].count=0;g_semas[id].generation=++sema_epoch;
 sema_lock_release();return 0;
}
/* Core wait. ns: native relative timeout (UINT64_MAX infinite, 0 immediate). coop_tries: cooperative yield
 * bound. *elapsed_ns (optional) receives the native wait time for the timeout write-back. */
static int sema_wait_core_impl(int id,int need,int can_block,uint64_t ns,int coop_tries,uint64_t *elapsed_ns) {
 lift_sync_assert_unlocked();
 int priority=sema_snapshot_priority();
 uint64_t start=wait_now_ns(),until=wait_deadline(ns);
 if(elapsed_ns)*elapsed_ns=0;
 sema_lock_acquire();
 if(!sema_valid(id)){sema_lock_release();return SCE_SEMA_ESRCH;}
 if(g_semas[id].count>=need){g_semas[id].count-=need;thread_event("sema_wait_ok",me1_current_slot(),id);sema_lock_release();return SCE_SEMA_OK;}
 if(!can_block){sema_lock_release();return SCE_SEMA_EBUSY;}
 if(lift_preemptive_mode && ns==0){sema_lock_release();return SCE_SEMA_ETIMEDOUT;}
 uint64_t sema_token=lf_enter_detail(LF_SEMAPHORE,(uint64_t)id);
 SemaWaiter w={NULL,need,g_semas[id].fifo?0:priority,SEMA_PENDING};
 w.cond_ready=0;
#ifdef LIFT_WG_ENABLED
 w.diag_slot=me1_current_slot();w.diag_deadline=until;
#endif
 sema_add_waiter(id,&w);
 if(lift_preemptive_mode) {
  LiftCond *cond=lift_cond_ensure(&w.cond,&w.cond_ready);
  while(w.result==SEMA_PENDING) {
   if(lift_leaving())break;
   uint64_t left=wait_left(until);if(!left)break;
   uint64_t audio_wait_start=g_current_idx==18?wait_now_ns():0;
   int rc=lift_cond_wait_ns(cond,&sema_lock,left);
   sema_lock_touch(); /* condvar re-acquired sema_lock for this owner */
   if(audio_wait_start)audio_observed_wait_ns+=wait_now_ns()-audio_wait_start;
   if(rc && rc!=ETIMEDOUT)break;
  }
 } else {
  for(int k=0;k<coop_tries && w.result==SEMA_PENDING;k++) {
   if(lift_leaving())break;
   thread_event("sema_wait_yield",me1_current_slot(),id);sema_lock_release();me1_yield();sema_lock_acquire();
  }
 }
 /* Still pending means still linked in this slot's list: Cancel/Delete would have resolved it. */
 if(w.result==SEMA_PENDING){sema_remove_waiter(id,&w);w.result=SCE_SEMA_ETIMEDOUT;thread_event("sema_wait_timeout",me1_current_slot(),id);}
 if(w.cond_ready)lift_cond_destroy(&w.cond);
 if(elapsed_ns)*elapsed_ns=wait_now_ns()-start;
 sema_lock_release();lf_leave(sema_token);return w.result;
}
static int sema_wait_core(int id,int need,int can_block,uint64_t ns,int coop_tries,uint64_t *elapsed_ns) {return sema_wait_core_impl(id,need,can_block,ns,coop_tries,elapsed_ns);}
/* sceKernelWaitSema: timeout_us NULL = infinite; remaining time written back like OrbisSem::WaitingThread::Wait. */
int me1_sema_wait_full(int id,int need,uint32_t *timeout_us,int coop_tries) {
 if(!lift_preemptive_mode)return sema_wait_core(id,need,1,UINT64_MAX,coop_tries,NULL);
 if(timeout_us && *timeout_us==0) {
  int rc=sema_wait_core(id,need,0,0,0,NULL);return rc==SCE_SEMA_EBUSY?SCE_SEMA_ETIMEDOUT:rc;
 }
 uint64_t elapsed=0;
 int rc=sema_wait_core(id,need,1,timeout_us?(uint64_t)*timeout_us*1000ull:UINT64_MAX,0,&elapsed);
 if(timeout_us) {
  uint64_t us=elapsed/1000ull;
  *timeout_us=rc==SCE_SEMA_OK ? (us>=*timeout_us?0:*timeout_us-(uint32_t)us) : 0;
 }
 return rc;
}
int me1_sema_poll(int id,int need) { return sema_wait_core(id,need,0,0,0,NULL); }
int me1_sema_wait(int id,int tries) {
 if(lift_preemptive_mode)return me1_sema_wait_ns(id,tries>0?(uint64_t)tries*1000000ull:0);
 /* Legacy runtime API: deletion (ESRCH/EACCES) keeps its old -1; HLE callers use me1_sema_wait_full. */
 int rc=sema_wait_core(id,1,1,UINT64_MAX,tries,NULL);return rc==SCE_SEMA_ESRCH||rc==SCE_SEMA_EACCES?-1:rc;
}
int me1_sema_wait_ns(int id,uint64_t ns) {
 int rc=sema_wait_core(id,1,1,ns,0,NULL);return rc==SCE_SEMA_ESRCH||rc==SCE_SEMA_EACCES?-1:rc;
}

/* Generic read-loop backedges share the indirect-dispatch quota and HLE guard. */
void lift_spin_yield_c(const uint8_t *g, uint64_t rsp, uint64_t site, uint64_t rdi) {
    if(lift_preemptive_mode){native_backoff();return;}
    (void)g; (void)rsp; (void)site; (void)rdi;
#ifdef LIFT_SPIN_BENCH_COUNTERS
    if (lift_quota_left > 1u) lift_spin_fast_hits++;
    else lift_spin_slow_calls++;
#endif
    lift_quota_tick();
}

/* scePthreadExit/pthread_exit never return in the guest; the bare stub returned 0 and the guest ran off the end of the
 * thread function into garbage (HOST_INDIRECT_UNMAPPED ... last_shim=scePthreadExit).  Finish the fiber like thread_start
 * does when the entry function returns.  Main (slot -1) cannot exit this way: ignore. */
void me1_thread_exit(uint64_t result) {
 lift_terminal_values("scePthreadExit",result,(uintptr_t)__builtin_return_address(0),0,0);
 lift_sync_assert_unlocked();
 if(lift_preemptive_mode && g_current_idx>=0) {
  me1_threads_complete_current(result);
#ifdef __SWITCH__
  threadExit();
#else
  pthread_exit(NULL);
#endif
 }
 lift_mutex_lock(&thread_lock);int slot=me1_current_slot();
 if(slot<0 || !g_started){lift_mutex_unlock(&thread_lock);return;}
 LiftGuestThread *t=&g_threads[slot];t->result=result;state_set(t,t->detached?TH_FREE:TH_DONE);
 LIFT_DIAG_PRINTF("LIFT_THREAD exit slot=%d result=0x%llx\n",slot,(unsigned long long)result);
 if(thread_cond_ready)lift_cond_broadcast(&thread_changed);
 lift_mutex_unlock(&thread_lock);
#ifdef LIFT_HLE_OBSERVER
 lift_hle_observer_retire(slot);
#endif
 for(;;)me1_yield();
}

/* Native platform launch, derived from the existing cooperative entry contract. */
static void native_entry_body(void *opaque) {
 LiftGuestThread *t=opaque;int slot=(int)(t-g_threads);
 lift_mutex_lock(&thread_lock);
 while(!t->native_ready) {
  LiftCond *ready=lift_cond_ensure(&thread_changed,&thread_cond_ready);
  if(lift_cond_wait_ns(ready,&thread_lock,UINT64_MAX))abort();
 }
#ifdef __SWITCH__
 if(native_verify_affinity(slot,t->native_core,t->generation))abort();
#endif
 lift_mutex_unlock(&thread_lock);
 if(me1_threads_bind_current(slot))abort();
 uint64_t fn=t->guest_fn,arg=t->guest_arg,gsp=t->guest_sp,fs=t->tls_off;
 fprintf(stderr,"LIFT_NATIVE_START slot=%d fn=0x%llx fs=0x%llx\n",slot,(unsigned long long)fn,(unsigned long long)fs);
 uint64_t result=0;void *entry=recomp_lookup_guest(fn);
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 if(!lift_partial_enter())lift_partial_park();
#endif
 if(entry && !lift_leaving()) {
  jmp_buf leave_env;
  if(setjmp(leave_env)==0){lift_leave_set_unwind_target(&leave_env);result=pf_call_guest_thread((uint64_t)(uintptr_t)entry,(uint64_t)(uintptr_t)guest,gsp,fs,arg);}
  lift_leave_set_unwind_target(NULL);
 }
 else if(!entry) {lift_terminal_values("native_no_entry",fn,slot,0,0);fprintf(stderr,"LIFT_NATIVE_NO_ENTRY slot=%d fn=0x%llx\n",slot,(unsigned long long)fn);abort();}
 lift_partial_leave();
 lift_terminal_values("worker_return",result,fn,(uintptr_t)__builtin_return_address(0),0);
 me1_threads_complete_current(result);
}
#ifndef __SWITCH__
static void *native_pthread_entry(void *opaque){native_entry_body(opaque);return NULL;}
#endif
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
static int me1_thread_launch_partial(int idx);
int me1_thread_launch(int idx) {
 if(!lift_partial_enter())lift_partial_park();
 int rc=me1_thread_launch_partial(idx);lift_partial_leave();return rc;
}
static int me1_thread_launch_partial(int idx)
#else
int me1_thread_launch(int idx)
#endif
{
#ifdef LIFT_PROFILE_ME2
 {
  extern void me2_rlog_line(const char *s) __attribute__((weak));
  if (me2_rlog_line) {
   char tbuf[128];
   snprintf(tbuf, sizeof tbuf, "ME2_THREAD_LAUNCH_ENTER slot=%d native_enabled=%d", idx, native_enabled);
   me2_rlog_line(tbuf);
  }
 }
#endif
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 if(lift_partial_stopped())lift_partial_park();
#endif
 if(!native_enabled)return 0;
 lift_sync_assert_unlocked();if(idx<0 || idx>=THREAD_MAX)return -1;
 lift_mutex_lock(&thread_lock);LiftGuestThread *t=&g_threads[idx];
 if(t->state!=TH_RUNNABLE || t->native_created || t->native_launching){lift_mutex_unlock(&thread_lock);return -1;}
 t->native_launching=1;
#ifdef __SWITCH__
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 int pref=-1;uint64_t guest_mask=0;s32 prio=0x2e;
 if(idx==21 && lift_affinity_six_available(native_authorized_mask)) {
  guest_mask=lift_affinity_nth(native_authorized_mask,1);
  pref=(int)__builtin_ctzll(guest_mask);
  prio=0x2b;
 } else {
  uint32_t mask=native_core_mask;
  for(unsigned k=0;k<32;k++){unsigned core=(native_core_next+k)%32;if(mask&(1u<<core)){pref=(int)core;native_core_next=(core+1)%32;break;}}
  guest_mask=(uint64_t)mask;
 }
#else
 uint32_t mask=native_core_mask;int pref=-1;
 for(unsigned k=0;k<32;k++){unsigned core=(native_core_next+k)%32;if(mask&(1u<<core)){pref=(int)core;native_core_next=(core+1)%32;break;}}
 pref=lift_affinity_ps4_to_ideal(mask,t->ps4_affinity,pref);
#endif
#endif
 lift_mutex_unlock(&thread_lock);
#ifdef __SWITCH__
 t->native_core=pref;
#if !(defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
 uint64_t guest_mask=pref<0?0:lift_affinity_guest_mask(native_authorized_mask,1ull<<pref);
 s32 prio=0x2c;
#endif
 Result rc=pref<0?1:threadCreate(&t->os_thread,native_entry_body,t,NULL,NATIVE_STACK_SIZE,prio,pref);
 int created=!rc;
#ifdef LIFT_PROFILE_ME2
 {
  extern void me2_rlog_line(const char *s) __attribute__((weak));
  if (me2_rlog_line) {
   char tbuf[192];
   snprintf(tbuf, sizeof tbuf, "ME2_THREAD_CREATE slot=%d rc=0x%x core=%d mask=0x%llx fn=0x%llx",
            idx, (unsigned)rc, pref, (unsigned long long)guest_mask, (unsigned long long)t->guest_fn);
   me2_rlog_line(tbuf);
  }
 }
#endif
 if(!rc)rc=svcSetThreadCoreMask(t->os_thread.handle,pref,guest_mask);
 if(!rc)__atomic_store_n(&g_thread_os_handles[idx],(uint32_t)t->os_thread.handle,__ATOMIC_RELEASE);
 if(!rc){lift_frame_lifetime(0,idx,t->generation,(uint32_t)t->os_thread.handle);rc=threadStart(&t->os_thread);}
#ifdef LIFT_PROFILE_ME2
 {
  extern void me2_rlog_line(const char *s) __attribute__((weak));
  if (me2_rlog_line) {
   char tbuf[160];
   snprintf(tbuf, sizeof tbuf, "ME2_THREAD_STARTED slot=%d rc=0x%x created=%d",
            idx, (unsigned)rc, created);
   me2_rlog_line(tbuf);
  }
 }
#endif
 if(rc && created){lift_frame_lifetime(2,idx,t->generation,(uint32_t)t->os_thread.handle);__atomic_store_n(&g_thread_os_handles[idx],0u,__ATOMIC_RELEASE);threadClose(&t->os_thread);}
 fprintf(stderr,"LIFT_NATIVE_LAUNCH slot=%d generation=%llu core=%d mask=0x%llx rc=0x%x created=%d\n",idx,(unsigned long long)t->generation,pref,(unsigned long long)guest_mask,rc,created);
#else
 pthread_attr_t attr;int rc=pthread_attr_init(&attr);
 if(!rc){rc=pthread_attr_setstacksize(&attr,NATIVE_STACK_SIZE);if(!rc)rc=pthread_create(&t->os_thread,&attr,native_pthread_entry,t);pthread_attr_destroy(&attr);}
#endif
 lift_mutex_lock(&thread_lock);t->native_launching=0;
 if(rc){__atomic_store_n(&t->state,TH_FREE,__ATOMIC_RELEASE);if(thread_cond_ready)lift_cond_broadcast(&thread_changed);lift_mutex_unlock(&thread_lock);return -1;}
 t->native_created=1;t->native_ready=1;
 if(thread_cond_ready)lift_cond_broadcast(&thread_changed);
 lift_mutex_unlock(&thread_lock);return 0;
}
static void native_reap_detached(void) {
 for(int i=0;i<THREAD_MAX;i++) {
  lift_mutex_lock(&thread_lock);LiftGuestThread *t=&g_threads[i];
  if(t->state!=TH_DONE || !t->detached || !t->native_created || t->native_joining){lift_mutex_unlock(&thread_lock);continue;}
  t->native_joining=1;lift_mutex_unlock(&thread_lock);
#ifdef __SWITCH__
  Result rc=lift_frame_join_os(&t->os_thread,(int)(t-g_threads),t->generation);if(!rc)__atomic_store_n(&g_thread_os_handles[i],0u,__ATOMIC_RELEASE);
#else
  int rc=pthread_join(t->os_thread,NULL);
#endif
  lift_mutex_lock(&thread_lock);t->native_joining=0;
  if(!rc){t->native_created=t->native_ready=0;__atomic_store_n(&t->state,TH_FREE,__ATOMIC_RELEASE);}
  lift_mutex_unlock(&thread_lock);
 }
}

/* Metadata-only PS4 scheduling policy. Default700 matches shadPS4's FIFO default
 * (kernel/threads/pthread_attr.cpp); OS launch policy is deliberately independent. */
typedef struct { uint64_t address,affinity;int priority,detached; } GuestThreadAttr;
static GuestThreadAttr native_attrs[64];
static uint64_t main_ps4_affinity=UINT64_MAX;
static int meta_range(uint64_t p,uint64_t n){return p && p<LIFT_GUEST_SIZE && n<=LIFT_GUEST_SIZE-p;}
void me1_thread_apply_attr(int idx,uint64_t attr) {
 if(!native_enabled || idx<0 || idx>=THREAD_MAX)return;
 lift_mutex_lock(&thread_lock);g_threads[idx].ps4_attr=attr;
 for(unsigned i=0;i<64;i++)if(native_attrs[i].address==attr && attr){g_threads[idx].ps4_priority=native_attrs[i].priority;g_threads[idx].ps4_affinity=native_attrs[i].affinity;g_threads[idx].detached=native_attrs[i].detached;break;}
 lift_mutex_unlock(&thread_lock);
}
int me1_thread_metadata(const char *name,const uint64_t *a,uint64_t *out) {
 if(!native_enabled || !name)return 0;
 if(strncmp(name,"scePthread",10) && strncmp(name,"pthread_",8))return 0;
 int attr=!strncmp(name,"scePthreadAttr",14) || !strncmp(name,"pthread_attr_",13);
 const char *op=attr?name+(!strncmp(name,"sce",3)?14:13):NULL;
 int init=op && (!strcmp(op,"Init") || !strcmp(op,"init"));
 int destroy=op && (!strcmp(op,"Destroy") || !strcmp(op,"destroy"));
 int setdetach=op && (!strcmp(op,"Setdetachstate") || !strcmp(op,"setdetachstate"));
 int getdetach=op && (!strcmp(op,"Getdetachstate") || !strcmp(op,"getdetachstate"));
 int setparam=op && (!strcmp(op,"Setschedparam") || !strcmp(op,"setschedparam"));
 int getparam=op && (!strcmp(op,"Getschedparam") || !strcmp(op,"getschedparam"));
 int setaff=op && !strcmp(op,"Setaffinity"),getaff=op && !strcmp(op,"Getaffinity");
 int setprio=!strcmp(name,"scePthreadSetprio"),getprio=!strcmp(name,"scePthreadGetprio");
 if(!attr){setaff=!strcmp(name,"scePthreadSetaffinity");getaff=!strcmp(name,"scePthreadGetaffinity");}
 int setsched=!strcmp(name,"scePthreadSetschedparam") || !strcmp(name,"pthread_setschedparam");
 int getsched=!strcmp(name,"scePthreadGetschedparam") || !strcmp(name,"pthread_getschedparam");
 if(!(init||destroy||setdetach||getdetach||setparam||getparam||setaff||getaff||setprio||getprio||setsched||getsched))return 0;
 uint64_t rdi=a[5],rsi=a[4],rdx=a[3],error=name[0]=='p'?22u:0x80020016u;
 lift_mutex_lock(&thread_lock);int *priority=NULL;uint64_t *affinity=NULL;
#if defined(__SWITCH__) && (defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES))
 Handle aff_handle=0;int aff_ideal=-1;uint64_t aff_mask=0;
#endif
 if(attr) {
  if(!meta_range(rdi,8)){*out=error;goto done;}
  GuestThreadAttr *slot=NULL,*free_slot=NULL;
  for(unsigned i=0;i<64;i++){if(native_attrs[i].address==rdi)slot=&native_attrs[i];if(!native_attrs[i].address)free_slot=&native_attrs[i];}
  if(init){if(!slot)slot=free_slot;if(!slot){*out=error;goto done;}*slot=(GuestThreadAttr){rdi,UINT64_MAX,700,0};*out=0;goto done;}
  if(!slot){*out=error;goto done;}
  if(destroy){slot->address=0;*out=0;goto done;}
  if(setdetach){if(rsi>1){*out=error;goto done;}slot->detached=(int)rsi;*out=0;goto done;}
  if(getdetach){if(!meta_range(rsi,4)){*out=error;goto done;}memcpy(guest+rsi,&slot->detached,4);*out=0;goto done;}
  priority=&slot->priority;affinity=&slot->affinity;
 } else if(rdi==0x100){priority=&main_ps4_priority;affinity=&main_ps4_affinity;}
 else {
  int idx=(int)rdi-1;if(idx<0 || idx>=THREAD_MAX || g_threads[idx].state==TH_FREE){*out=error;goto done;}
  priority=&g_threads[idx].ps4_priority;affinity=&g_threads[idx].ps4_affinity;
 }
 if(setprio)*priority=(int)rsi;
 if(setaff){
  *affinity=rsi;
#if defined(__SWITCH__) && (defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES))
  if(!attr && native_enabled && native_core_mask) {
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
   if(rdi!=0x100) {
    int idx=(int)rdi-1;
    if(idx>=0 && idx<THREAD_MAX && idx!=21 && g_threads[idx].native_created) {
     aff_ideal=lift_affinity_ps4_to_ideal(native_core_mask,rsi,g_threads[idx].native_core);
     g_threads[idx].native_core=aff_ideal;
     aff_handle=(Handle)__atomic_load_n(&g_thread_os_handles[idx],__ATOMIC_ACQUIRE);
     aff_mask=(uint64_t)native_core_mask;
    }
   }
#else
   uint64_t g4=lift_affinity_guest_mask(native_authorized_mask,1ull<<__builtin_ctz(native_core_mask));
   if(rdi==0x100) {
    int cur_pref=__builtin_ctz(native_core_mask);
    aff_ideal=lift_affinity_ps4_to_ideal(native_core_mask,rsi,cur_pref);
    aff_handle=(Handle)__atomic_load_n(&g_main_os_handle,__ATOMIC_ACQUIRE);
    aff_mask=g4;
   } else {
    int idx=(int)rdi-1;
    if(idx>=0 && idx<THREAD_MAX && g_threads[idx].native_created) {
     aff_ideal=lift_affinity_ps4_to_ideal(native_core_mask,rsi,g_threads[idx].native_core);
     g_threads[idx].native_core=aff_ideal;
     aff_handle=(Handle)__atomic_load_n(&g_thread_os_handles[idx],__ATOMIC_ACQUIRE);
     aff_mask=g4;
    }
   }
#endif
  }
#endif
 }
 if(setparam || setsched){uint64_t ptr=setsched?rdx:rsi;if(!meta_range(ptr,4)){*out=error;goto done;}memcpy(priority,guest+ptr,4);}
 if(getparam || getsched || getprio){uint64_t ptr=getsched?rdx:rsi;if(!meta_range(ptr,4)){*out=error;goto done;}memcpy(guest+ptr,priority,4);}
 if(getsched && meta_range(rsi,4)){uint32_t policy=1;memcpy(guest+rsi,&policy,4);}
 if(getaff){if(!meta_range(rsi,8)){*out=error;goto done;}memcpy(guest+rsi,affinity,8);}
 *out=0;
done:
#if defined(__SWITCH__) && (defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES))
 if(aff_handle && aff_ideal>=0 && aff_mask)(void)svcSetThreadCoreMask(aff_handle,aff_ideal,aff_mask);
#endif
 lift_mutex_unlock(&thread_lock);
 return 1;
}

int me1_native_main_start(void) {
 me1_threads_activate_main();
 if(!native_enabled)return 0;
#ifdef __SWITCH__
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 uint64_t main_mask=lift_affinity_six_available(native_authorized_mask)?lift_affinity_nth(native_authorized_mask,0):0;
 int pref=main_mask?(int)__builtin_ctzll(main_mask):-1;
 if(pref<0)return -1;
 { Thread *self=threadGetSelf(); if(self && self->handle) __atomic_store_n(&g_main_os_handle,(uint32_t)self->handle,__ATOMIC_RELEASE); }
 Result rc=svcSetThreadPriority(CUR_THREAD_HANDLE,0x2b);
 if(rc)return -1;
 lift_2c0_bind("guest-native",1);
 rc=svcSetThreadCoreMask(CUR_THREAD_HANDLE,pref,main_mask);
 if(rc)return -1;
 if(native_verify_affinity(-1,pref,0))return -1;
#else
 /* Main keeps the validated 09 guest role. Other owners rotate over the
  * selected effective bits, starting at the second bit after main. */
 int pref=native_core_mask?__builtin_ctz(native_core_mask):-1;
 if(pref<0)return -1;
 lift_mutex_lock(&thread_lock);native_core_next=(unsigned)(pref+1)%32;lift_mutex_unlock(&thread_lock);
 { Thread *self=threadGetSelf(); if(self && self->handle) __atomic_store_n(&g_main_os_handle,(uint32_t)self->handle,__ATOMIC_RELEASE); }
 Result rc=svcSetThreadPriority(CUR_THREAD_HANDLE,0x2c);
 if(rc)return -1;
 lift_2c0_bind("guest-native",1);
#ifdef LIFT_T73_SIX_CORE
 rc=svcSetThreadCoreMask(CUR_THREAD_HANDLE,pref,lift_affinity_guest_mask(native_authorized_mask,1ull<<pref));
 if(rc)return -1;
#endif
 if(native_verify_affinity(-1,pref,0))return -1;
#endif
#endif
 return 0;
}

#ifdef LIFT_WG_ENABLED
#include <unistd.h>
void me1_wg_dump_threads(void){
 if(lift_mutex_try_lock(&thread_lock)){
  dprintf(1,"WG_STATE slot=-1 state=%d native_main=1\n",g_main_state);
  for(int i=0;i<THREAD_MAX;i++)if(g_threads[i].state!=TH_FREE)dprintf(1,"WG_STATE slot=%d state=%d generation=%llu native_created=%d fn=0x%llx\n",i,g_threads[i].state,(unsigned long long)g_threads[i].generation,g_threads[i].native_created,(unsigned long long)g_threads[i].guest_fn);
  lift_mutex_unlock(&thread_lock);
 }else dprintf(1,"WG_DOMAIN name=thread snapshot=busy native_owner_tid=%llu\n",(unsigned long long)lift_wg_owner(&thread_lock));
 if(lift_mutex_try_lock(&sema_lock)){
  sema_lock_touch();
  for(int i=1;i<SEMA_MAX;i++)if(g_semas[i].used && g_semas[i].waiters){
   dprintf(1,"WG_SEMA id=%d count=%d max=%d generation=%llu fifo=%d owner=none\n",i,g_semas[i].count,g_semas[i].max,(unsigned long long)g_semas[i].generation,g_semas[i].fifo);
   for(SemaWaiter *q=g_semas[i].waiters;q;q=q->next)dprintf(1,"WG_SEMA_WAIT slot=%d id=%d need=%d count=%d predicate_count_ge_need=%d priority_snapshot=%d result=%d deadline_ns=%llu\n",q->diag_slot,i,q->need,g_semas[i].count,g_semas[i].count>=q->need,q->priority,q->result,(unsigned long long)q->diag_deadline);
  }sema_lock_release();
 }else dprintf(1,"WG_DOMAIN name=sema snapshot=busy native_owner_tid=%llu\n",(unsigned long long)lift_wg_owner(&sema_lock));
}
#endif

/* Independent absolute reading: never touches SAMPLER prev_main. */
#include "lift_joint_capture.h"
int lift_threads_main_absolute(LiftMainAbsolute* out) {
 if(!out)return 0;
 memset(out,0,sizeof(*out));out->rc=-1;
#ifdef __SWITCH__
 const uint32_t h=__atomic_load_n(&g_main_os_handle,__ATOMIC_ACQUIRE);
 out->handle=h;out->frequency=armGetSystemTickFreq();u64 ticks=0;
 out->rc=h?(int32_t)svcGetInfo(&ticks,InfoType_ThreadTickCount,(Handle)h,TickCountInfo_Total):-1;
 out->ticks=ticks;out->wall_ns=armTicksToNs(armGetSystemTick());
 if(h!=__atomic_load_n(&g_main_os_handle,__ATOMIC_ACQUIRE))out->rc=-2;
#endif
 return out->rc==0 && out->handle && out->frequency;
}

#include "lift_frame_accounting.h"
#include "t3192_registry.h"
int lift_threads_frame_one(uint32_t h,int32_t slot,int32_t role,uint64_t generation,LiftFrameThread* out){
 memset(out,0,sizeof(*out));out->handle=h;out->slot=slot;out->role=role;out->generation=generation;out->rc=-1;out->diagnostic=lift_frame_aux_class(h);out->binding_role=-1;for(unsigned r=1;r<LIFT_2C0_ROLES;r++)if(lift_2c0_role_handle((Lift2c0Role)r)==h&&h)out->binding_role=(int32_t)r;
#ifdef __SWITCH__
 out->wall_begin=armTicksToNs(armGetSystemTick());out->frequency=armGetSystemTickFreq();u64 ticks=0,tid=0;
 out->rc=h?(int32_t)svcGetInfo(&ticks,InfoType_ThreadTickCount,(Handle)h,TickCountInfo_Total):-1;
 if(!out->rc)out->rc=(int32_t)svcGetThreadId(&tid,(Handle)h);out->ticks=ticks;out->tid=tid;if(!generation&&role!=0)out->generation=tid;if(slot>=0&&!generation)out->rc=-6;out->wall_end=armTicksToNs(armGetSystemTick());
#endif
 return out->rc==0;
}
int lift_threads_frame_main(LiftFrameThread* out,int require_self){
#ifdef __SWITCH__
 uint32_t h=__atomic_load_n(&g_main_os_handle,__ATOMIC_ACQUIRE);if(require_self){Thread* self=threadGetSelf();if(!self||self->handle!=h)return 0;}
 return lift_threads_frame_one(h,-1,0,1,out)?1:-1;
#else
 (void)out;(void)require_self;return 0;
#endif
}
int lift_threads_frame_all(LiftFrameThread* out,size_t cap){
#ifdef __SWITCH__
 if(cap<1)return -1;size_t n=0;uint32_t handles[THREAD_MAX];uint64_t generations[THREAD_MAX];int states[THREAD_MAX];
 #ifdef LIFT_SYNC_CHECKS
 if(lift_sync_depth&&lift_sync_stack[lift_sync_depth-1]->rank>=thread_lock.rank)return -5;
#endif
 if(!lift_mutex_try_lock(&thread_lock))return -2;
 for(int i=0;i<THREAD_MAX;i++){handles[i]=__atomic_load_n(&g_thread_os_handles[i],__ATOMIC_ACQUIRE);generations[i]=g_threads[i].generation;states[i]=g_threads[i].state;}
 lift_mutex_unlock(&thread_lock);lift_threads_frame_main(&out[n++],0);
 for(int i=0;i<THREAD_MAX;i++)if(handles[i]){if(n==cap)return -3;lift_threads_frame_one(handles[i],i,0,generations[i],&out[n++]);}
 for(int i=0;i<THREAD_MAX;i++)if(!handles[i]&&(states[i]==TH_RUNNABLE||states[i]==TH_RUNNING)){if(n==cap)return -3;lift_threads_frame_one(0,i,0,generations[i],&out[n]);out[n++].rc=-4;}
 int extra=lift_frame_aux_snapshot(out+n,cap-n);if(extra<0)return extra;n+=(size_t)extra;
 for(unsigned role=1;role<LIFT_2C0_ROLES;role++){uint32_t h=lift_2c0_role_handle((Lift2c0Role)role);if(!h)continue;int seen=0;for(size_t i=0;i<n;i++)if(out[i].handle==h)seen=1;if(seen)continue;if(n==cap)return -3;lift_threads_frame_one(h,-2,(int32_t)role,0,&out[n++]);}
 return (int)n;
#else
 (void)out;(void)cap;return -1;
#endif
}

/* T466 step (c): per-thread CPU tick delta sampler (called only from SAMPLER thread,
 * zero locks on guest/GPU hot paths). */
int lift_threads_sample_cpu(char *buf, size_t cap, int final) {
#ifdef __SWITCH__
 static LiftThreadTickPrev prev_main, prev_cp, prev_pend, prev_guest[THREAD_MAX];
 static uint64_t last_cp, last_pend;
 uint64_t freq = armGetSystemTickFreq();
 if (!freq) freq = UINT64_C(19200000);
 u64 ticks = 0;
 uint32_t h_main = __atomic_load_n(&g_main_os_handle, __ATOMIC_ACQUIRE);
 uint64_t d_main = (h_main && R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, (Handle)h_main, TickCountInfo_Total)))
                   ? lift_thread_tick_delta(&prev_main, h_main, ticks) : 0;
 uint32_t h_cp = lift_2c0_role_handle(LIFT_2C0_CP);
 int cp_valid = h_cp && R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, (Handle)h_cp, TickCountInfo_Total));
 uint64_t d_cp = lift_thread_sample_retained(&prev_cp, &last_cp, h_cp, ticks, cp_valid, final);
 uint32_t h_pend = lift_2c0_role_handle(LIFT_2C0_PENDING_OPS);
 int pend_valid = h_pend && R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, (Handle)h_pend, TickCountInfo_Total));
 uint64_t d_pend = lift_thread_sample_retained(&prev_pend, &last_pend, h_pend, ticks, pend_valid, final);
 LiftThreadCpuDelta guests[THREAD_MAX];
 size_t n_guests = 0;
 for (int i = 0; i < THREAD_MAX; i++) {
  uint32_t h = __atomic_load_n(&g_thread_os_handles[i], __ATOMIC_ACQUIRE);
  if (!h) {
   prev_guest[i].prev_handle = 0;
   prev_guest[i].prev_ticks = 0;
   continue;
  }
  if (R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, (Handle)h, TickCountInfo_Total))) {
   uint64_t dt = lift_thread_tick_delta(&prev_guest[i], h, ticks);
   if (dt) {
    guests[n_guests].slot = i;
    guests[n_guests].delta_ticks = dt;
    guests[n_guests].delta_ms = lift_thread_ticks_to_ms(dt, freq);
    n_guests++;
   }
  }
 }
 static uint64_t prev_wait[LIFT_WAIT_COUNT],prev_finish,prev_active;
 uint64_t delta[LIFT_WAIT_COUNT]; for(unsigned i=0;i<LIFT_WAIT_COUNT;i++) { uint64_t v=__atomic_load_n(&lift_wait_ns[i],__ATOMIC_RELAXED); delta[i]=v-prev_wait[i]; prev_wait[i]=v; }
 uint64_t finish=__atomic_load_n(&lift_wait_finish_ns,__ATOMIC_RELAXED), fd=finish>=prev_finish?finish-prev_finish:0;prev_finish=finish;
 uint64_t active=__atomic_load_n(&lift_wait_active_ns,__ATOMIC_RELAXED), active_delta=active-prev_active;prev_active=active;
 uint64_t main_ms=lift_thread_ticks_to_ms(d_main,freq), spin=delta[LIFT_WAIT_SPIN]/1000000u;
 uint64_t gpu=(delta[LIFT_WAIT_VBLANK]+delta[LIFT_WAIT_SUBMIT_FLIP]+delta[LIFT_WAIT_EQUEUE_FLIP]+fd)/1000000u;
 uint64_t sleep=delta[LIFT_WAIT_SLEEP]/1000000u, game=main_ms>active_delta/1000000u?main_ms-active_delta/1000000u:0;
 uint64_t vals[4]={gpu,spin,sleep,game};for(unsigned i=0;i<4;i++)__atomic_store_n(&lift_wait_latest[i],vals[i],__ATOMIC_RELAXED);
 int n=lift_thread_cpu_format(buf, cap,
                               main_ms,
                               lift_thread_ticks_to_ms(d_cp, freq),
                               lift_thread_ticks_to_ms(d_pend, freq),
                               guests, n_guests);
 if(n<=0 || (size_t)n>=cap)return n;
 int extra=snprintf(buf+n,cap-(size_t)n," gpu_wait_ms=%llu spin_wait_ms=%llu sleep_wait_ms=%llu game_cpu_ms=%llu",(unsigned long long)gpu,(unsigned long long)spin,(unsigned long long)sleep,(unsigned long long)game);
 return extra>=0 && (size_t)extra<cap-(size_t)n ? n+extra : 0;
#else
 (void)buf; (void)cap; (void)final;
 return 0;
#endif
}

/* Cooperative leave / drain / force unwind (T4229, adapted from bloodborne-ounce
 * bb_leave.h / main.c, GPL-2.0-or-later, Ignasi Casula / shadPS4 contributors). */
static int g_leave_state;
static _Thread_local jmp_buf *g_leave_env;
#define LEAVE_WAKER_MAX 16u
static void (*g_leave_wakers[LEAVE_WAKER_MAX])(void);
static unsigned g_leave_waker_count;

int lift_leaving(void) {
 return __atomic_load_n(&g_leave_state, __ATOMIC_ACQUIRE);
}

void lift_leave_add_waker(void (*fn)(void)) {
 if(!fn)return;
 lift_mutex_lock(&thread_lock);
 for(unsigned i=0;i<g_leave_waker_count;i++)if(g_leave_wakers[i]==fn){lift_mutex_unlock(&thread_lock);return;}
 if(g_leave_waker_count<LEAVE_WAKER_MAX)g_leave_wakers[g_leave_waker_count++]=fn;
 lift_mutex_unlock(&thread_lock);
}

void lift_leave_wake_all(void) {
 void (*wakers[LEAVE_WAKER_MAX])(void);
 unsigned nw=0;
 lift_mutex_lock(&thread_lock);
 if(thread_cond_ready)lift_cond_broadcast(&thread_changed);
 nw=g_leave_waker_count;
 for(unsigned i=0;i<nw;i++)wakers[i]=g_leave_wakers[i];
 lift_mutex_unlock(&thread_lock);
 sema_lock_acquire();
 sema_wake_all();
 sema_lock_release();
 for(unsigned i=0;i<nw;i++)if(wakers[i])wakers[i]();
}

void lift_leave_request(int level) {
 int cur=__atomic_load_n(&g_leave_state,__ATOMIC_RELAXED);
 while(cur<level && !__atomic_compare_exchange_n(&g_leave_state,&cur,level,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)){}
 lift_leave_wake_all();
}

void lift_leave_request_lockfree(int level) {
 int cur=__atomic_load_n(&g_leave_state,__ATOMIC_RELAXED);
 while(cur<level && !__atomic_compare_exchange_n(&g_leave_state,&cur,level,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)){}
}

void lift_leave_set_unwind_target(jmp_buf *env) {
 g_leave_env=env;
}

void lift_leave_at_boundary(void) {
 int lv=lift_leaving();
 if(!lv || !g_leave_env)return;
 if(me1_current_slot()<0 && !lift_preemptive_mode && lv<LIFT_LEAVE_FORCE && lift_threads_unfinished()>0){
  me1_yield();
  return;
 }
 jmp_buf *env=g_leave_env;
 g_leave_env=NULL;
 longjmp(*env,lv);
}

int lift_threads_unfinished(void) {
 int count=0;
 lift_mutex_lock(&thread_lock);
 for(int i=0;i<THREAD_MAX;i++){
  int st=__atomic_load_n(&g_threads[i].state,__ATOMIC_ACQUIRE);
  if(st!=TH_FREE && st!=TH_DONE)count++;
 }
 lift_mutex_unlock(&thread_lock);
 return count;
}

static void leave_reap_done_native(void) {
 for(int i=0;i<THREAD_MAX;i++){
  lift_mutex_lock(&thread_lock);
  LiftGuestThread *t=&g_threads[i];
  int st=__atomic_load_n(&t->state,__ATOMIC_ACQUIRE);
  if(st!=TH_DONE || !t->native_created || t->native_joining){lift_mutex_unlock(&thread_lock);continue;}
  t->native_joining=1;
  lift_mutex_unlock(&thread_lock);
#ifdef __SWITCH__
  Result rc=threadWaitForExit(&t->os_thread);
  __atomic_store_n(&g_thread_os_handles[i],0u,__ATOMIC_RELEASE);
  if(!rc)(void)threadClose(&t->os_thread);
#else
  (void)pthread_join(t->os_thread,NULL);
#endif
  lift_mutex_lock(&thread_lock);
  t->native_created=0;t->native_joining=0;state_set(t,TH_FREE);
  lift_mutex_unlock(&thread_lock);
 }
}

static void leave_sleep_10ms(void) {
#ifdef __SWITCH__
 svcSleepThread(10000000ll);
#else
 struct timespec ts={0,10000000};
 nanosleep(&ts,NULL);
#endif
}

int lift_threads_leave_game(uint32_t drain_ms, uint32_t force_ms) {
 lift_leave_request(LIFT_LEAVE_DRAIN);
 uint64_t deadline=wait_deadline((uint64_t)drain_ms*1000000ull),tick=0;
 while(lift_threads_unfinished()>0 && wait_left(deadline)>0){
  if((++tick%10u)==0)lift_leave_wake_all();
  leave_sleep_10ms();
 }
 if(lift_threads_unfinished()>0){
  lift_leave_request(LIFT_LEAVE_FORCE);
  deadline=wait_deadline((uint64_t)force_ms*1000000ull);tick=0;
  while(lift_threads_unfinished()>0 && wait_left(deadline)>0){
   if((++tick%10u)==0)lift_leave_wake_all();
   leave_sleep_10ms();
  }
 }
 leave_reap_done_native();
 return lift_threads_unfinished();
}

/* Expose OS thread handles for main (-1) and worker slot 21 without locking. */
void lift_threads_get_os_handles(uint32_t *main_handle, uint32_t *slot21_handle) {
#ifdef __SWITCH__
 if (main_handle) *main_handle = __atomic_load_n(&g_main_os_handle, __ATOMIC_ACQUIRE);
 if (slot21_handle) {
  *slot21_handle = (21 < THREAD_MAX)
                   ? __atomic_load_n(&g_thread_os_handles[21], __ATOMIC_ACQUIRE)
                   : 0u;
 }
#else
 if (main_handle) *main_handle = 0u;
 if (slot21_handle) *slot21_handle = 0u;
#endif
}

/* Lock-free snapshot of main and all worker OS handles for watchdog thread dumps. */
size_t lift_threads_snapshot_os_handles(uint32_t *main_handle, uint32_t *slot_handles, size_t cap) {
#ifdef __SWITCH__
 if (main_handle) *main_handle = __atomic_load_n(&g_main_os_handle, __ATOMIC_ACQUIRE);
 size_t n = (slot_handles && cap > 0u) ? ((cap < (size_t)THREAD_MAX) ? cap : (size_t)THREAD_MAX) : 0u;
 for (size_t i = 0; i < n; i++) {
  slot_handles[i] = __atomic_load_n(&g_thread_os_handles[i], __ATOMIC_ACQUIRE);
 }
 return n;
#else
 if (main_handle) *main_handle = 0u;
 (void)slot_handles;
 (void)cap;
 return 0u;
#endif
}
