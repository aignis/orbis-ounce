#include "lift_hle_route.h"
#include "partial-mode.h"
#include "lift_terminal_runtime.h"
#include "lift_videocore_invalidate.h"
#ifdef LIFT_VIDEOCORE
#include "lift_videocore_bridge.h"
#endif
#include "lift_diag.h"
#include "hle_call.h"
#ifdef ME1_AUDIO
#include "lift_audio_diag.h"
#include "lift_audio_timing.h"
#endif
#include "lift_wait_graph.h"
#include "lift_thread_state.h"
#include "lift_hle_observer_impl.h"
#include "lift_diag_main_cpu.inc"
/* Dispatch layer for the lifted corpus, shared by the NRO and the host bench.
 * Replaces what runtime/bare/pd3_entry.c does around trampoline.S (not edited):
 *   host_shim_hit  : name resolution + hle_dispatch + visible HOST_HLE_CALL trace
 *   me1_dispatch_external_c : indirect call to an address with no lifted code (visible)
 *   lift_patch_imports      : GOT slots -> PLT identity / shim, object cells, stack guard
 *   Incomplete CPU helpers terminate through lift_cpu_fault.c (independent of DIAG).
 * recomp_lookup_guest (binary search over the sorted corpus table) comes from the
 * generated dispatch_gen.c. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>
#include "lift_guest_arena.h"
#include "import_map.h"
#ifdef ME1_FAST_TRAMP_LEAF
#include "guest_context.h"
#endif
#ifdef LIFT_SHEPARD_TRACE
#include "lift_hle_io.h"
#endif

typedef struct { uint64_t vaddr; uint32_t type; void (*fn)(void); const char *name; } import_slot;
extern const import_slot import_slots[];
extern const unsigned import_slots_len;
typedef struct { const char *name; void *fn; } shim_entry;
extern const shim_entry shim_table[];
extern const unsigned shim_table_len;
typedef struct { uint64_t vaddr; const char *name; } obj_slot;
extern const obj_slot me1_object_slots[];
extern const unsigned me1_object_slot_count;
extern const char *me1_name_for(uint64_t site);
extern uint64_t me1_identity_for(uint64_t slot_vaddr);
extern uint64_t hle_dispatch(const char *name, const uint64_t *a);
extern int me1_current_slot(void);

extern void lift_trace(const char *kind, const char *name, uint64_t a, uint64_t b);
extern void lift_trace_hle(const char *name, uint64_t site, const uint64_t *a, uint64_t ret);
#define LIFT_DATA_CELLS_OFF 0x03000000u
#ifndef LIFT_TRACE_MAX
#define LIFT_TRACE_MAX 48u
#endif

/* Cached once on first use; the SD marker is sampled without adding file I/O to
 * each polling sleep after initialization. */
static int g_exp1_skip_usleep_yield = -1;
static int exp1_skip_usleep_yield(void) {
    int value = __atomic_load_n(&g_exp1_skip_usleep_yield, __ATOMIC_ACQUIRE);
    if (value >= 0) return value;
    int detected = access("sdmc:/switch/me1-no-usleep-yield.enable", F_OK) == 0;
    int expected = -1;
    __atomic_compare_exchange_n(&g_exp1_skip_usleep_yield, &expected, detected, 0,
                                __ATOMIC_RELEASE, __ATOMIC_ACQUIRE);
    return __atomic_load_n(&g_exp1_skip_usleep_yield, __ATOMIC_ACQUIRE);
}
int me1_exp1_skip_usleep_yield_enabled(void) { return exp1_skip_usleep_yield(); }
static uint64_t exp1_usleep_wait_ns, exp1_usleep_wait_calls;

_Thread_local unsigned lift_hle_calls;           /* crossings through hle_dispatch */
_Thread_local const char *lift_last_shim;        /* last shim name (diagnostics) */
_Thread_local uint64_t lift_last_site;
unsigned lift_fast_trace_left = LIFT_TRACE_MAX;
static unsigned g_sync_trace_count;
static unsigned g_wait_trace_count;

#ifdef ME1_HLE_HISTORY
#define HOST_HLE_HISTORY_CAP 128u
typedef struct {
    volatile uint64_t seq;
    uint64_t site, a0, a1, a2, ret;
    int slot;
    const char *name;
} HostHleHistory;
static HostHleHistory g_host_hle_history[HOST_HLE_HISTORY_CAP];
static volatile uint64_t g_host_hle_history_seq;

static void host_hle_history_record(const char *name, uint64_t site, const uint64_t *a, uint64_t ret) {
    uint64_t seq = __atomic_add_fetch(&g_host_hle_history_seq, 1, __ATOMIC_RELAXED);
    HostHleHistory *r = &g_host_hle_history[(seq - 1u) % HOST_HLE_HISTORY_CAP];
    __atomic_store_n(&r->seq, 0, __ATOMIC_RELAXED);
    r->site = site; r->a0 = a[5]; r->a1 = a[4]; r->a2 = a[3];
    r->ret = ret; r->slot = me1_current_slot(); r->name = name;
    __atomic_store_n(&r->seq, seq, __ATOMIC_RELEASE);
}

void lift_host_hle_history_dump(void) {
    uint64_t end = __atomic_load_n(&g_host_hle_history_seq, __ATOMIC_ACQUIRE);
    uint64_t start = end > HOST_HLE_HISTORY_CAP ? end - HOST_HLE_HISTORY_CAP + 1u : 1u;
    for (uint64_t seq = start; seq <= end; ++seq) {
        HostHleHistory *r = &g_host_hle_history[(seq - 1u) % HOST_HLE_HISTORY_CAP];
        if (__atomic_load_n(&r->seq, __ATOMIC_ACQUIRE) != seq) continue;
        uint64_t site = r->site, a0 = r->a0, a1 = r->a1, a2 = r->a2, ret = r->ret;
        int slot = r->slot;
        const char *name = r->name;
        if (__atomic_load_n(&r->seq, __ATOMIC_ACQUIRE) == seq)
            printf("HOST_HLE_HISTORY seq=%llu slot=%d name=%s site=0x%llx a0=0x%llx a1=0x%llx a2=0x%llx ret=0x%llx\n",
                   (unsigned long long)seq, slot, name ? name : "?", (unsigned long long)site,
                   (unsigned long long)a0, (unsigned long long)a1, (unsigned long long)a2,
                   (unsigned long long)ret);
    }
    fflush(stdout);
}
#endif

static const char *last_shim_load(void) {
    return __atomic_load_n(&lift_last_shim, __ATOMIC_RELAXED);
}

extern void lift_quota_tick(void);
#ifdef LIFT_SHEPARD_TRACE
/* Only the guest scheduler thread writes this state. Sample the polling fiber's
 * indirect targets after each press and release; other fibers can run between them. */
extern uint64_t lift_render_flips(void) __attribute__((weak));
enum { SHEPARD_PATH_LIMIT = 64 };
static unsigned shepard_poll, shepard_edge, shepard_left;
static int shepard_slot;
static uint32_t shepard_buttons;
static uint64_t shepard_path[8];

static uint64_t shepard_flip(void) {
    return lift_render_flips ? lift_render_flips() : 0;
}

static void shepard_path_note(uint64_t block) {
    unsigned index = (SHEPARD_PATH_LIMIT - shepard_left--) % 8;
    shepard_path[index] = block;
    if (index == 7) {
        LIFT_DIAG_PRINTF("SHEPARD_PATH edge=%u first=%u rip=%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx\n",
               shepard_edge, SHEPARD_PATH_LIMIT - shepard_left - 8,
               (unsigned long long)shepard_path[0], (unsigned long long)shepard_path[1],
               (unsigned long long)shepard_path[2], (unsigned long long)shepard_path[3],
               (unsigned long long)shepard_path[4], (unsigned long long)shepard_path[5],
               (unsigned long long)shepard_path[6], (unsigned long long)shepard_path[7]);
    }
}

static uint64_t shepard_guest_return(uint64_t sp) {
    uint64_t rip = 0;
    if (sp && sp <= LIFT_GUEST_SIZE - sizeof rip) memcpy(&rip, guest + sp, sizeof rip);
    return rip;
}

static void shepard_pad_note(const char *name, const uint64_t *a, uint64_t ret) {
    static unsigned errors;
    uint64_t dst = a[4];
    unsigned poll = ++shepard_poll;
    if (ret != (strcmp(name, "scePadRead") == 0 ? 1u : 0u) ||
        !dst || dst > LIFT_GUEST_SIZE - 88) {
        if (++errors <= 16)
            fprintf(stderr, "SHEPARD_READ_ERROR poll=%u api=%s ret=0x%llx caller=0x%llx\n",
                   poll, name, (unsigned long long)ret, (unsigned long long)shepard_guest_return(a[7]));
        return;
    }
    uint32_t buttons;
    memcpy(&buttons, guest + dst, sizeof buttons);
    if (shepard_edge && buttons == shepard_buttons) return;
    /* The shared OrbisPadData HLE writes connected@76 and timestamp@80. */
    uint64_t usec;
    memcpy(&usec, guest + dst + 80, sizeof usec);
    shepard_slot = me1_current_slot();
    LIFT_DIAG_PRINTF("SHEPARD_READ edge=%u poll=%u us=%llu flip=%llu slot=%d api=%s caller=0x%llx from=0x%x to=0x%x connected=%u\n",
           ++shepard_edge, poll, (unsigned long long)usec, (unsigned long long)shepard_flip(),
           shepard_slot, name, (unsigned long long)shepard_guest_return(a[7]), shepard_buttons,
           buttons, (unsigned)guest[dst + 76]);
    shepard_left = ((buttons ^ shepard_buttons) & (ME1_PAD_CROSS | ME1_PAD_CIRCLE)) ? SHEPARD_PATH_LIMIT : 0;
    shepard_buttons = buttons;
}
#endif
/* Returns its argument: the host bench's unpatched dispatch_guest.S feeds x0 straight to recomp_lookup_guest after this call
 * (the NRO copy reloads x0 itself), and lift_quota_tick may yield and clobber it. */
#ifdef LIFT_SHEPARD_TRACE
uint64_t me1_diag_block(uint64_t block) {
    if (shepard_left && me1_current_slot() == shepard_slot) shepard_path_note(block);
    lift_quota_tick();
    return block;
}
#else
uint64_t me1_diag_block(uint64_t block) { lift_quota_tick(); return block; }
#endif
void recomp_note_target(uint64_t rip, unsigned long calls) { (void)rip; (void)calls; }

/* Bench controls (host main sets them): stop at the first placeholder / after N HLE crossings. */
int lift_stop_on_placeholder;
unsigned lift_hle_limit;
/* Process-wide budget is touched only when the explicit HLE limit is enabled.
 * Diagnostic counters are OS-thread local and zero-initialized by native TLS. */
static unsigned lift_hle_budget_calls;
#ifdef LIFT_PROFILE_ME2
static unsigned me2_hle_calls;
volatile unsigned me2_post_close11;
volatile unsigned me2_post_wwise;
volatile unsigned me2_post_rsc;
static volatile unsigned me2_post20_trace;
static volatile unsigned me2_post20_lookup_count;
#endif
void lift_placeholder_hit(const char *what) {
    const char *last = last_shim_load();
    fprintf(stderr, "LIFT_PLACEHOLDER_HIT %s last_shim=%s\n", what, last ? last : "-");
    fflush(stdout);
    if (lift_stop_on_placeholder) { lift_terminal_values("placeholder_exit_requested",40,0,0,0); printf("HOST_STOP_AT_PLACEHOLDER %s\n", what); fflush(stdout); _exit(40); }
}

static const char *resolve_name(const void *shim, uint64_t site, const char **nid) {
    const char *name = NULL;
    for (unsigned i = 0; i < import_slots_len; i++)
        if ((const void *)import_slots[i].fn == shim) { name = import_slots[i].name; break; }
    for (unsigned i = 0; !name && i < shim_table_len; i++)
        if (shim_table[i].fn == shim) name = shim_table[i].name;
    const Me1Import *imp = me1_import_by_entry(site);
    if (imp) { *nid = imp->nid; if (imp->resolved_name) name = imp->resolved_name; }
    const char *t = me1_name_for(site);
    if (t) name = t;
    return name;
}

extern void lift_hle_enter(void);
extern void lift_hle_leave(void);
#if LIFT_DIAG_MAIN_CPU
static void host_shim_hit_inner(const void *shim, uint64_t site, LiftHleCall *call,
                                const char **out_name, LiftDiagSubsys *out_subsys);
#else
static void host_shim_hit_inner(const void *shim, uint64_t site, LiftHleCall *call);
#endif
/* Called from trampoline.S (_recomp_call_shim): x0 = shim, x1 = guest site.  The depth counter tells the dispatch
 * quota (lift_threads.c) that this fiber is inside an HLE and must not be preempted by it. */
void host_shim_hit(const void *shim, uint64_t site, LiftHleCall *call) {
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
    if(!lift_partial_enter())lift_partial_park();
#endif
#ifdef LIFT_WG_ENABLED
    LiftWgFrame wg_bridge;uint64_t wg_ret=0,sp=call->args[7];if(sp<LIFT_GUEST_SIZE-8)memcpy(&wg_ret,guest+sp,8);lift_wg_enter("bridge",call->args,wg_ret,&wg_bridge);
#endif
#ifdef LIFT_HLE_OBSERVER
    LiftHleFrame observed;
    lift_hle_observer_enter(me1_current_slot(), (uint64_t)(uintptr_t)shim, site, &observed);
#endif
    lift_hle_enter();
#if LIFT_DIAG_MAIN_CPU
    LiftDiagHleFrame diag_frame;
    const char *diag_name = NULL;
    LiftDiagSubsys diag_subsys = LIFT_DIAG_SUBSYS_REST;
    lift_diag_main_cpu_hle_enter(&diag_frame);
    host_shim_hit_inner(shim, site, call, &diag_name, &diag_subsys);
    lift_diag_main_cpu_hle_leave(&diag_frame, site, diag_name, diag_subsys);
#else
    host_shim_hit_inner(shim, site, call);
#endif
    lift_hle_leave();
    lift_partial_leave();
#ifdef LIFT_WG_ENABLED
    lift_wg_leave(&wg_bridge);
#endif
#ifdef LIFT_HLE_OBSERVER
    /* Captured slot + stack-local previous frame survive yields and callbacks. */
    lift_hle_observer_leave(&observed);
#endif
    {
        extern void lift_leave_at_boundary(void) __attribute__((weak));
        if (lift_leave_at_boundary) lift_leave_at_boundary();
    }
}
#if LIFT_DIAG_MAIN_CPU
static void host_shim_hit_inner(const void *shim, uint64_t site, LiftHleCall *call,
                                const char **out_name, LiftDiagSubsys *out_subsys) {
#else
static void host_shim_hit_inner(const void *shim, uint64_t site, LiftHleCall *call) {
#endif
    const uint64_t *A = call->args;
    const char *nid = "?";
    static _Thread_local uint64_t nc_site[4096];
    static _Thread_local const void *nc_shim[4096];
    static _Thread_local const char *nc_name[4096], *nc_nid[4096];
    /* perf1: everything that depends only on the name is decided once per call site (cache miss) instead of
     * strcmp/strstr chains on every HLE crossing. */
    enum { F_STK = 1, F_PEXIT = 2, F_SEMADEL = 4, F_USLEEP = 8, F_WAIT = 16, F_SYNC = 32,
           F_MEMCPY = 64, F_MEMSET = 128, F_MEMMOVE = 256, F_PAD_READ = 512, F_IME = 1024,
           F_AUDIO_EVENT = 2048, F_MATH = 4096
#ifdef LIFT_PROFILE_ME2
           , F_ASAN_ENABLED = 8192
#endif
    };
    static _Thread_local unsigned short nc_flags[4096];
    static _Thread_local LiftHleRoute nc_route[4096];
#if LIFT_DIAG_MAIN_CPU
    static _Thread_local unsigned char nc_subsys[4096];
#endif
#ifdef ME1_AUDIO
    static _Thread_local unsigned short nc_audio[4096];
    static _Thread_local unsigned char nc_audio_timing[4096];
#endif
    unsigned h = (unsigned)((site >> 4) ^ (site >> 16)) & 4095u;
    const char *name;
    unsigned fl;
    LiftHleRoute route;
    if (nc_site[h] == site && nc_shim[h] == shim) { name = nc_name[h]; nid = nc_nid[h]; fl = nc_flags[h]; route=nc_route[h]; }
    else {
        name = resolve_name(shim, site, &nid);
#ifdef LIFT_PROFILE_ME2
        extern const char *me2_name_for(uint64_t);
        /* ME2 exports are keyed by lifted guest function entry, not by a PLT
         * slot or by the host shim address. Resolve the real imported name by
         * guest site before the shared HLE routing below. */
        if (!name) name = me2_name_for(site);
        /* Q3VBxCXhUHs is libc.prx's memcpy import. Bind its exact lifted
         * entry to the shared, range-checked libc HLE path if name metadata
         * is unavailable. */
        if (site == UINT64_C(0x2942410)) name = "memcpy";
        /* These six boot imports lose their names in the stripped ME2
         * inventory. Preserve their SDK names for the shared HLE router. */
        switch (site) {
            case UINT64_C(0x29000d8): name = "_sceKernelSetThreadDtors"; break;
            case UINT64_C(0x29000b8): name = "_sceKernelSetThreadAtexitCount"; break;
            case UINT64_C(0x29000c8): name = "_sceKernelSetThreadAtexitReport"; break;
            case UINT64_C(0x29004b8): name = "_sceKernelRtldSetApplicationHeapAPI"; break;
            case UINT64_C(0x29006e8): name = "sceKernelGetSanitizerNewReplaceExternal"; break;
            case UINT64_C(0x2900538): name = "sceLibcHeapGetTraceInfo"; break;
            default: break;
        }
        /* libc.prx's obfuscated exports are present in guest_modules.c as
         * NID#E#A names. Route the libc string/memory/guard routines that have
         * shared HLE handlers by their exact ME2 entry points. */
        switch (site) {
            case UINT64_C(0x291f190): name = "__cxa_guard_acquire"; break;
            case UINT64_C(0x291f240): name = "__cxa_guard_release"; break;
            case UINT64_C(0x291f2b0): name = "__cxa_guard_abort"; break;
            case UINT64_C(0x2942300): name = "memchr"; break;
            case UINT64_C(0x29423d0): name = "memmove"; break;
            case UINT64_C(0x2942c90): name = "memset"; break;
            case UINT64_C(0x2942e40): name = "strchr"; break;
            case UINT64_C(0x2942ec0): name = "strlen"; break;
            case UINT64_C(0x2942f20): name = "strncmp"; break;
            case UINT64_C(0x2942ff0): name = "strncpy"; break;
            case UINT64_C(0x29420a0): name = "strtok_r"; break;
            case UINT64_C(0x29a7600): name = "exit"; break;
            case UINT64_C(0x29b0320): name = "strcmp"; break;
            case UINT64_C(0x29b03b0): name = "strcpy"; break;
            default: break;
        }
        /* These libc.prx imports are emitted as guest entry points in the
         * lifted corpus (code_474.s), but are absent from its address-backed
         * import-name inventory. Keep the exact site mapping local to the ME2
         * profile so the shared HLE resolver can route them to the normal
         * pthread/kernel/libc handlers. */
        if (!name) {
            switch (site) {
                case UINT64_C(0x2900108): name = "__stack_chk_fail"; break;
                case UINT64_C(0x2900118): name = "__tls_get_addr"; break;
                case UINT64_C(0x2900128): name = "pthread_cond_broadcast"; break;
                case UINT64_C(0x2900138): name = "pthread_cond_wait"; break;
                case UINT64_C(0x2900148): name = "pthread_mutex_lock"; break;
                case UINT64_C(0x2900158): name = "pthread_mutex_unlock"; break;
                case UINT64_C(0x29001a8): name = "scePthreadEqual"; break;
                case UINT64_C(0x29001b8): name = "scePthreadGetname"; break;
                case UINT64_C(0x29001c8): name = "scePthreadMutexInit"; break;
                case UINT64_C(0x29001d8): name = "scePthreadMutexLock"; break;
                case UINT64_C(0x29001e8): name = "scePthreadMutexUnlock"; break;
                case UINT64_C(0x29001f8): name = "scePthreadSelf"; break;
                case UINT64_C(0x2900218): name = "pthread_rwlock_rdlock"; break;
                case UINT64_C(0x2900228): name = "pthread_rwlock_unlock"; break;
                case UINT64_C(0x2900238): name = "pthread_rwlock_wrlock"; break;
                case UINT64_C(0x2900278): name = "scePthreadOnce"; break;
                case UINT64_C(0x2900288): name = "scePthreadGetspecific"; break;
                case UINT64_C(0x2900298): name = "scePthreadKeyCreate"; break;
                case UINT64_C(0x29002a8): name = "scePthreadKeyDelete"; break;
                case UINT64_C(0x29002b8): name = "scePthreadSetspecific"; break;
                case UINT64_C(0x29002c8): name = "gettimeofday"; break;
                case UINT64_C(0x29002e8): name = "scePthreadMutexDestroy"; break;
                case UINT64_C(0x29002f8): name = "scePthreadMutexattrDestroy"; break;
                case UINT64_C(0x2900308): name = "scePthreadMutexattrInit"; break;
                case UINT64_C(0x2900318): name = "scePthreadMutexattrSettype"; break;
                case UINT64_C(0x2900338): name = "scePthreadCondBroadcast"; break;
                case UINT64_C(0x2900348): name = "scePthreadCondDestroy"; break;
                case UINT64_C(0x2900358): name = "scePthreadCondInit"; break;
                case UINT64_C(0x2900368): name = "scePthreadCondSignal"; break;
                case UINT64_C(0x2900378): name = "scePthreadCondTimedwait"; break;
                case UINT64_C(0x2900388): name = "scePthreadCondWait"; break;
                case UINT64_C(0x2900398): name = "nanosleep"; break;
                case UINT64_C(0x29003b8): name = "scePthreadAttrDestroy"; break;
                case UINT64_C(0x29003c8): name = "scePthreadAttrGetdetachstate"; break;
                case UINT64_C(0x27700c8): name = "__stack_chk_fail"; break;
                case UINT64_C(0x27700f8): name = "__tls_get_addr"; break;
                case UINT64_C(0x2770128): name = "memset"; break;
                case UINT64_C(0x2770138): name = "memcpy"; break;
                case UINT64_C(0x27701a8): name = "sceKernelClockGettime"; break;
                case UINT64_C(0x27701b8): name = "sceKernelGettimeofday"; break;
                case UINT64_C(0x27701d8): name = "__error"; break;
                case UINT64_C(0x27701e8): name = "sceKernelClose"; break;
                case UINT64_C(0x2770258): name = "sceKernelOpen"; break;
                case UINT64_C(0x2770288): name = "sceKernelRead"; break;
                case UINT64_C(0x27702b8): name = "sceKernelStat"; break;
                case UINT64_C(0x27702d8): name = "unlink"; break;
                case UINT64_C(0x27702e8): name = "sceKernelWrite"; break;
                case UINT64_C(0x2770308): name = "sceSysmoduleUnloadModule"; break;
                case UINT64_C(0x2770318): name = "scePthreadCondBroadcast"; break;
                case UINT64_C(0x2770328): name = "scePthreadCondDestroy"; break;
                case UINT64_C(0x2770338): name = "scePthreadCondInit"; break;
                case UINT64_C(0x2770348): name = "scePthreadCondSignal"; break;
                case UINT64_C(0x2770358): name = "scePthreadCondTimedwait"; break;
                case UINT64_C(0x2770368): name = "scePthreadCondWait"; break;
                case UINT64_C(0x2770378): name = "scePthreadMutexDestroy"; break;
                case UINT64_C(0x2770388): name = "scePthreadMutexInit"; break;
                case UINT64_C(0x2770398): name = "scePthreadMutexLock"; break;
                case UINT64_C(0x27703b8): name = "scePthreadMutexUnlock"; break;
                case UINT64_C(0x27703c8): name = "scePthreadMutexattrDestroy"; break;
                case UINT64_C(0x27703d8): name = "scePthreadMutexattrInit"; break;
                case UINT64_C(0x27703e8): name = "scePthreadMutexattrSetprotocol"; break;
                case UINT64_C(0x27703f8): name = "scePthreadMutexattrSettype"; break;
                case UINT64_C(0x2770478): name = "sceKernelUsleep"; break;
                case UINT64_C(0x2770488): name = "scePthreadAttrDestroy"; break;
                case UINT64_C(0x2770498): name = "scePthreadAttrInit"; break;
                case UINT64_C(0x27704a8): name = "scePthreadAttrSetaffinity"; break;
                case UINT64_C(0x27704b8): name = "scePthreadAttrSetdetachstate"; break;
                case UINT64_C(0x27704c8): name = "scePthreadAttrSetinheritsched"; break;
                case UINT64_C(0x27704d8): name = "scePthreadAttrSetschedparam"; break;
                case UINT64_C(0x27704e8): name = "scePthreadAttrSetstacksize"; break;
                case UINT64_C(0x27704f8): name = "scePthreadCreate"; break;
                case UINT64_C(0x2770508): name = "scePthreadEqual"; break;
                case UINT64_C(0x2770538): name = "scePthreadJoin"; break;
                case UINT64_C(0x2770548): name = "scePthreadSelf"; break;
                case UINT64_C(0x29003d8): name = "scePthreadAttrInit"; break;
                case UINT64_C(0x29003e8): name = "scePthreadAttrSetstacksize"; break;
                case UINT64_C(0x29003f8): name = "scePthreadCreate"; break;
                case UINT64_C(0x2900408): name = "scePthreadDetach"; break;
                case UINT64_C(0x2900418): name = "scePthreadExit"; break;
                case UINT64_C(0x2900428): name = "scePthreadJoin"; break;
                case UINT64_C(0x2900438): name = "scePthreadYield"; break;
                case UINT64_C(0x2900448): name = "scePthreadMutexTimedlock"; break;
                case UINT64_C(0x2900458): name = "scePthreadMutexTrylock"; break;
                case UINT64_C(0x29004a8): name = "nanosleep"; break;
                case UINT64_C(0x2900518): name = "munmap"; break;
                case UINT64_C(0x29005d8): name = "sceKernelLseek"; break;
                case UINT64_C(0x29005e8): name = "scePthreadAttrGet"; break;
                case UINT64_C(0x29005f8): name = "scePthreadAttrGetaffinity"; break;
                case UINT64_C(0x2900628): name = "sceKernelClose"; break;
                case UINT64_C(0x2900638): name = "getdents"; break;
                case UINT64_C(0x2900648): name = "mkdir"; break;
                case UINT64_C(0x2900658): name = "sceKernelOpen"; break;
                case UINT64_C(0x2900668): name = "rename"; break;
                case UINT64_C(0x2900678): name = "sceKernelStat"; break;
                case UINT64_C(0x2900688): name = "truncate"; break;
                case UINT64_C(0x2900698): name = "unlink"; break;
                case UINT64_C(0x29006a8): name = "utimes"; break;
                case UINT64_C(0x29006b8): name = "scePthreadAttrGetschedparam"; break;
                case UINT64_C(0x29006c8): name = "scePthreadAttrSetinheritsched"; break;
                case UINT64_C(0x29006d8): name = "scePthreadAttrSetschedparam"; break;
                case UINT64_C(0x2900718): name = "exit"; break;
                case UINT64_C(0x2900738): name = "sceKernelGetProcessTime"; break;
                case UINT64_C(0x2900748): name = "clock_gettime"; break;
                case UINT64_C(0x2900758): name = "sigprocmask"; break;
                default: break;
            }
        }
        /* This libc.prx/kernel alias collides with an opaque export name in
         * guest_modules.c, so the exact site must override that fallback. */
        if (site == UINT64_C(0x29004e8)) name = "sceKernelIsAddressSanitizerEnabled";
        if (site == UINT64_C(0x29005f8)) name = "scePthreadAttrGetaffinity";
#endif
#ifdef ME1_AUDIO
        nc_audio[h] = (unsigned short)lift_audio_import_index(name);
        nc_audio_timing[h] = (unsigned char)lift_audio_timing_op(name);
#endif
        fl = 0;
#ifdef ME1_AUDIO
        if(name && (!strcmp(name,"sceAudio3dInitialize") || !strcmp(name,"sceAudioOutInit") || !strcmp(name,"sceAudioOutClose") || !strcmp(name,"sceAudioOutSetVolume"))) fl |= F_AUDIO_EVENT;
#endif
        if (name) {
            if (!strcmp(name, "__stack_chk_fail")) fl |= F_STK;
            if (!strcmp(name, "scePthreadExit") || !strcmp(name, "pthread_exit")) fl |= F_PEXIT;
            if (!strcmp(name, "sceKernelDeleteSema")) fl |= F_SEMADEL;
            if (!strcmp(name, "sceKernelUsleep")) fl |= F_USLEEP;
            if (strstr(name, "Usleep") || strstr(name, "Sleep") || strstr(name, "str_eq")) fl |= F_WAIT;
            if (strstr(name, "Pthread") || strstr(name, "pthread") || strstr(name, "Sema") || strstr(name, "Futex") ||
                strstr(name, "futex") || strstr(name, "Cond") || strstr(name, "cond") || strstr(name, "Usleep") ||
                strstr(name, "Sleep")) fl |= F_SYNC;
            if (!strcmp(name, "memcpy")) fl |= F_MEMCPY;
            if (!strcmp(name, "memset")) fl |= F_MEMSET;
            if (!strcmp(name, "memmove")) fl |= F_MEMMOVE;
#ifdef LIFT_PROFILE_ME2
            if (!strcmp(name, "sceKernelIsAddressSanitizerEnabled")) fl |= F_ASAN_ENABLED;
#endif
#ifdef LIFT_SHEPARD_TRACE
            if (!strcmp(name, "scePadReadState") || !strcmp(name, "scePadRead")) fl |= F_PAD_READ;
            if (!strncmp(name, "sceIme", 6)) fl |= F_IME;
#endif
        }
        hle_resolve_route(name,&route);
        extern unsigned lift_heap_resolve(const char *) __attribute__((weak));
        extern int lift_heap_dispatch_op(unsigned,const char *,const uint64_t *,uint64_t *) __attribute__((weak));
        extern unsigned me1_math_resolve(const char *) __attribute__((weak));
        extern int me1_math_dispatch_op(unsigned,const uint64_t *,uint64_t *,uint64_t,LiftHleResult *) __attribute__((weak));
        unsigned operation;
        if(lift_heap_resolve && lift_heap_dispatch_op && (operation=lift_heap_resolve(name))) route.provider=lift_heap_dispatch_op;
        else if((operation=lift_videoout_resolve(name))) route.provider=lift_videoout_dispatch_op;
        else if((operation=lift_equeue_resolve(name))) route.provider=lift_equeue_dispatch_op;
        else if(me1_math_resolve && me1_math_dispatch_op && me1_math_resolve(name)) fl |= F_MATH;
        /* All resolvers share the immutable operation namespace. */
        nc_route[h]=route;
#if LIFT_DIAG_MAIN_CPU
        nc_subsys[h] = (unsigned char)lift_diag_main_cpu_classify(name);
#endif
        nc_site[h] = site; nc_shim[h] = shim; nc_name[h] = name; nc_nid[h] = nid; nc_flags[h] = (unsigned short)fl;
    }
#ifdef LIFT_PROFILE_ME2
    unsigned me2_call = __atomic_add_fetch(&me2_hle_calls, 1u, __ATOMIC_RELAXED);
    extern void me2_rlog_line(const char *s) __attribute__((weak));
    int me2_log_sd = 0;
    int me2_want_ra = 0;
    if (__atomic_load_n(&me2_post_rsc, __ATOMIC_ACQUIRE)) {
        static unsigned me2_rsc_cnt;
        unsigned rc = __atomic_add_fetch(&me2_rsc_cnt, 1u, __ATOMIC_RELAXED);
        if (rc <= 80u) { me2_log_sd = 1; me2_want_ra = 1; }
    }
    if (!name || me2_call <= 16u || (me2_call % 1000000u) == 0u) {
        me2_log_sd = 1;
    } else if (me2_call >= 1900000u && me2_call < 28500000u &&
               (!strncmp(name, "sceGnm", 6) || !strncmp(name, "sceVideoOut", 11) ||
                !strcmp(name, "sceKernelOpen") || !strcmp(name, "sceKernelClose") ||
                !strcmp(name, "sceAudioOutOpen"))) {
        static unsigned me2_win_cnt;
        unsigned wc = __atomic_add_fetch(&me2_win_cnt, 1u, __ATOMIC_RELAXED);
        if (wc <= 200u) { me2_log_sd = 1; me2_want_ra = 1; }
    } else if (me2_call >= 28500000u &&
               (!strcmp(name, "sceKernelOpen") || !strcmp(name, "sceKernelStat") || !strcmp(name, "sceKernelClose") ||
                !strncmp(name, "sceGnm", 6) || !strncmp(name, "sceVideoOut", 11))) {
        me2_log_sd = 1;
        me2_want_ra = 1;
    } else if (!strncmp(name, "sceVideoOut", 11)) {
        static unsigned me2_vo_cnt;
        unsigned c = __atomic_add_fetch(&me2_vo_cnt, 1u, __ATOMIC_RELAXED);
        if (c <= 20u || (c % 60u) == 0u) me2_log_sd = 1;
    } else if (!strncmp(name, "sceGnmSubmit", 12)) {
        static unsigned me2_gnm_sub_cnt;
        unsigned c = __atomic_add_fetch(&me2_gnm_sub_cnt, 1u, __ATOMIC_RELAXED);
        if (c <= 20u || (c % 60u) == 0u) me2_log_sd = 1;
    }
    if (name && (!strcmp(name, "exit") || !strcmp(name, "_exit") || !strcmp(name, "abort"))) {
        char ebuf[192];
        uint64_t rsp = A[7];
        uint64_t ra0 = (rsp && rsp <= LIFT_GUEST_SIZE - 8u) ? *(const uint64_t *)(const void *)(guest + rsp) : 0;
        snprintf(ebuf, sizeof ebuf, "[ME2_ATEXIT_TRIGGER] hle=%s count=%u site=0x%llx ra=0x%llx arg0=0x%llx",
                 name, me2_call, (unsigned long long)site, (unsigned long long)ra0, (unsigned long long)A[5]);
        if (me2_rlog_line) me2_rlog_line(ebuf);
    }
    if (me2_log_sd) {
        uint64_t rsp = A[7];
        uint64_t ra0 = ((me2_want_ra || me2_call >= 28500000u) && rsp && rsp <= LIFT_GUEST_SIZE - 8u)
            ? *(const uint64_t *)(const void *)(guest + rsp) : 0;
        if (name && !strcmp(name, "sceKernelReadTsc") && ra0 == UINT64_C(0x15441a)) {
            static unsigned me2_spin_lock_logs;
            unsigned sc = __atomic_add_fetch(&me2_spin_lock_logs, 1u, __ATOMIC_RELAXED);
            if (sc <= 8u) {
                uint64_t rbx = A[1];
                char sbuf[192];
                snprintf(sbuf, sizeof sbuf,
                         "ME2_SPINLOCK n=%u caller=0x%llx rbx=0x%llx word=0x%llx",
                         sc, (unsigned long long)ra0, (unsigned long long)rbx,
                         (unsigned long long)(rbx + 0x5cu));
                fprintf(stderr, "%s\n", sbuf);
                fflush(stderr);
                if (me2_rlog_line) me2_rlog_line(sbuf);
            }
        }
        char hbuf[288];
        if (ra0)
            snprintf(hbuf, sizeof hbuf, "ME2_HLE_CALL count=%u site=0x%llx ra=0x%llx name=%s",
                     me2_call, (unsigned long long)site, (unsigned long long)ra0, name ? name : "(unresolved)");
        else
            snprintf(hbuf, sizeof hbuf, "ME2_HLE_CALL count=%u site=0x%llx name=%s",
                     me2_call, (unsigned long long)site, name ? name : "(unresolved)");
        fprintf(stderr, "%s\n", hbuf);
        fflush(stderr);
        if (me2_rlog_line) me2_rlog_line(hbuf);
    }
    if (me2_call == 20u && site == UINT64_C(0x2942410) && name && !strcmp(name, "memcpy")) {
        uint64_t dst=A[5], src=A[4], n=A[3], rsp=A[7];
        fprintf(stderr, "ME2_CALL20_COPY dst=0x%llx src=0x%llx size=0x%llx data=",
                (unsigned long long)dst, (unsigned long long)src, (unsigned long long)n);
        if (src <= LIFT_GUEST_SIZE && n <= LIFT_GUEST_SIZE-src && n <= 64u) {
            for (uint64_t i=0; i<n; ++i) fprintf(stderr, "%02x", guest[src+i]);
        } else fprintf(stderr, "<invalid>");
        fprintf(stderr, " rsp=0x%llx chain=", (unsigned long long)rsp);
        for (unsigned i=0; i<12u && rsp <= LIFT_GUEST_SIZE-8u*(i+1u); ++i) {
            uint64_t ra=0; memcpy(&ra, guest+rsp+8u*i, sizeof ra);
            fprintf(stderr, "%s0x%llx", i ? "," : "", (unsigned long long)ra);
        }
        fputc('\n', stderr);
        fflush(stderr);
        __atomic_store_n(&me2_post20_trace, 1u, __ATOMIC_RELEASE);
    }
#endif
#if LIFT_DIAG_MAIN_CPU
    if (out_name) *out_name = name;
    if (out_subsys) *out_subsys = (LiftDiagSubsys)nc_subsys[h];
#endif
#ifdef ME1_AUDIO
    const unsigned audio_index = nc_audio[h];
    const unsigned audio_timing_op = nc_audio_timing[h];
#endif
#ifdef LIFT_HLE_OBSERVER
    lift_hle_observer_resolve(me1_current_slot(), !name ? LIFT_HLE_UNRESOLVED :
        (fl & F_MEMCPY) ? LIFT_HLE_MEMCPY : (fl & F_MEMMOVE) ? LIFT_HLE_MEMMOVE :
        (fl & F_MEMSET) ? LIFT_HLE_MEMSET : LIFT_HLE_GENERIC);
#endif
#ifdef LIFT_WG_ENABLED
    lift_wg_name(name);
#endif
    unsigned calls = 0;
    if (lift_hle_limit)
        calls = __atomic_add_fetch(&lift_hle_budget_calls, 1, __ATOMIC_RELAXED);
#ifdef LIFT_CALL_DIAGNOSTICS
    ++lift_hle_calls;
    lift_terminal_hle_enter(name,site,A,guest,LIFT_GUEST_SIZE);
    lift_last_shim = name;
    lift_last_site = site;
#endif
    lift_trace("HLE", name ? name : "(unresolved)", site, A[5]);   /* before the call: last line = culprit */
    if (fl & F_STK) {
        /* The corpus uses an imported global guard, not FS:0x28.  Capture
         * both sides of the comparison while x25/RBP and x26/RSP are still
         * the guest registers from the failing frame. */
        uint64_t rbp = A[6], rsp = A[7], fs = A[18], local = 0, guardp = 0, guard = 0, ret = 0;
        if (rbp >= 0x30 && rbp - 0x30 + 8 <= LIFT_GUEST_SIZE) local = *(uint64_t *)(void *)(guest + rbp - 0x30);
#ifndef LIFT_PROFILE_ME2
        if (UINT64_C(0x259ab00) + 8 <= LIFT_GUEST_SIZE) guardp = *(uint64_t *)(void *)(guest + 0x259ab00);
        if (guardp + 8 <= LIFT_GUEST_SIZE) guard = *(uint64_t *)(void *)(guest + guardp);
#endif
        if (rsp + 8 <= LIFT_GUEST_SIZE) ret = *(uint64_t *)(void *)(guest + rsp);
        fprintf(stderr, "LIFT_STACK_CHK site=0x%llx rbp=0x%llx rsp=0x%llx x27=0x%llx local=0x%llx guardp=0x%llx guard=0x%llx ret=0x%llx slot=%d\n",
               (unsigned long long)site, (unsigned long long)rbp, (unsigned long long)rsp,
               (unsigned long long)fs, (unsigned long long)local, (unsigned long long)guardp,
               (unsigned long long)guard, (unsigned long long)ret, me1_current_slot());
        fflush(stdout);
#ifdef ME1_HLE_HISTORY
        /* This is a controlled guest termination, not necessarily a host signal.
         * Dump here as well as from host_fault(), while the 128 records still
         * describe the code immediately preceding the failed frame. */
        lift_host_hle_history_dump();
#endif
    }
    if (!name) {
        fprintf(stderr, "HOST_HLE_UNRESOLVED site=0x%llx shim=%p\n", (unsigned long long)site, shim);
        fflush(stdout);
        lift_placeholder_hit("HLE_UNRESOLVED");
        call->result.value = 0;
        return;
    }
    if (lift_hle_limit && calls > lift_hle_limit) {
#ifdef ME1_HLE_HISTORY
        lift_host_hle_history_dump();
#endif
        lift_terminal_values("hle_limit",calls,lift_hle_limit,site,0);
        printf("HOST_HLE_LIMIT calls=%u last_shim=%s\n", calls, name); fflush(stdout); _exit(41);
    }
    if (fl & F_PEXIT) {
        extern void me1_thread_exit(uint64_t);
        me1_thread_exit(A[5]);   /* returns only on the main thread */
    }
#ifdef LIFT_VIDEOCORE
    int vc_capture = lift_vc_bridge_capture_submit(name, A, guest, LIFT_GUEST_SIZE);
    if (vc_capture < 0) { fprintf(stderr, "LIFT_VC_CAPTURE_FAILED %s\n", name); call->result.value = (uint64_t)-1; return; }
#endif
#ifdef ME1_AUDIO
    LiftAudioTiming audio_timing;
    if(audio_timing_op)lift_audio_timing_dispatch_begin(&audio_timing,(unsigned)A[5],audio_timing_op,site);
#endif
#ifdef LIFT_PROFILE_ME2
    if (fl & F_ASAN_ENABLED) {
        /* ME2 does not run with the PS4 address sanitizer. The API is a
         * boolean query; returning an errno sentinel makes libc startup
         * treat sanitizer mode as enabled and abandon normal initialization. */
        call->result.value = 0;
    } else if (name && !strcmp(name, "sceKernelGetSanitizerNewReplaceExternal")) {
        /* ME2 does not use ASan replacement allocators. */
        call->result.value = 0;
    } else if (name && !strcmp(name, "__tls_get_addr")) {
        /* Real per-thread PS4 x86-64 static TLS lookup using lift_tls_modules[]
         * laid out below each thread's FS base (A[18]). */
        uint64_t idx_ptr = A[5];
        uint64_t fs = A[18];
        uint64_t mod_id = 0, off = 0, addr = 0;
        if (idx_ptr && idx_ptr <= LIFT_GUEST_SIZE - 16u) {
            memcpy(&mod_id, guest + idx_ptr, 8u);
            memcpy(&off, guest + idx_ptr + 8u, 8u);
        }
        for (size_t i = 0; i < lift_tls_module_count; ++i) {
            if (lift_tls_modules[i].module_id == mod_id) {
                addr = fs - lift_tls_modules[i].tls_offset + off;
                break;
            }
        }
        fprintf(stderr, "[ME2_TLS] site=0x%llx mod=%llu off=0x%llx fs=0x%llx -> 0x%llx\n",
                (unsigned long long)site, (unsigned long long)mod_id,
                (unsigned long long)off, (unsigned long long)fs, (unsigned long long)addr);
        fflush(stderr);
        call->result.value = addr;
    } else if (name && !strcmp(name, "sceLibcHeapGetTraceInfo")) {
        /* The two observed callers provide a 32-byte stack-local
         * SceLibcHeapTraceInfo. Clear only that structure, after validating
         * the full guest range, and report success. */
        uint64_t info = A[5];
        if (info && info <= LIFT_GUEST_SIZE - 32u)
            memset(guest + info, 0, 32u);
        call->result.value = 0;
    } else
#endif
    if (fl & (F_MEMCPY | F_MEMSET | F_MEMMOVE)) {
        /* same semantics as the bare shims (range check on both sides, then the native ARM64 routine) without
         * walking the name chains of heap/videoout/equeue/libm/libc first */
        uint64_t d = A[5], n = A[3];
        if (d >= LIFT_GUEST_SIZE || n > LIFT_GUEST_SIZE - d) call->result.value = 0;
        else if (fl & F_MEMSET) { memset(guest + d, (int)(uint8_t)A[4], (size_t)n); call->result.value = d; }
        else {
            uint64_t sr = A[4];
            if (sr >= LIFT_GUEST_SIZE || n > LIFT_GUEST_SIZE - sr) call->result.value = 0;
            else { memmove(guest + d, guest + sr, (size_t)n); call->result.value = d; }
        }
    } else
    {   /* libSceVideoOut + sceGnmInsertWaitFlipDone (lift_videoout.c) and the kernel equeues /
         * VideoOut events (lift_equeue.c), outside runtime/bare */
        extern int lift_videoout_dispatch(const char *, const uint64_t *, uint64_t *);
        extern int lift_equeue_dispatch(const char *, const uint64_t *, uint64_t *);
        extern int lift_heap_dispatch(const char *, const uint64_t *, uint64_t *) __attribute__((weak));
        uint64_t vo_ret;
        /* malloc family: lift_heap.c (split/coalescing allocator) in front of bare's bump+first-fit heap */
        extern int me1_sema_delete(int);
        extern int me1_math_dispatch_op(unsigned,const uint64_t *,uint64_t *,uint64_t,LiftHleResult *) __attribute__((weak));
#ifdef LIFT_PROFILE_ME2
        /* libc.prx's _malloc_init asks this kernel import for the process
         * parameter before it calls the game's malloc_replace initializer.
         * ME2's SceKernelProcessParam is statically linked at 0x2600000; leaving
         * this import unresolved makes _malloc_init return early and malloc
         * subsequently returns NULL. */
        if (site == 0x29003a8ULL) call->result.value = 0x2600000ULL;
        else
#endif
        if (fl & F_SEMADEL) call->result.value = me1_sema_delete((int)A[5]) ? 0x80020003u : 0;
        else if ((fl & F_MATH) && me1_math_dispatch_op && me1_math_dispatch_op(route.operation, A, &vo_ret, LIFT_GUEST_SIZE, &call->result)) call->result.value = vo_ret;
        else if (route.provider && route.provider(route.operation,name,A,&vo_ret)) call->result.value=vo_ret;
        else call->result.value = hle_dispatch_route(name,A,&call->result,&route);
    }
#ifdef LIFT_PROFILE_ME2
    if (name && !strcmp(name, "sceLibcMspaceCreate")) {
        fprintf(stderr, "ME2_MSPACE_CREATE ret=0x%llx arg0=0x%llx arg1=0x%llx arg2=0x%llx arg3=0x%llx%s\n",
                (unsigned long long)call->result.value,
                (unsigned long long)A[5], (unsigned long long)A[4],
                (unsigned long long)A[3], (unsigned long long)A[2],
                call->result.value ? "" : " reason=handler-returned-NULL");
        fflush(stderr);
    }
#endif
#ifdef ME1_AUDIO
    if(audio_timing_op)lift_audio_timing_dispatch_end(&audio_timing);
    if (audio_index) lift_audio_import_record(audio_index,call->result.value);
    if(fl & F_AUDIO_EVENT) lift_audio_diag_lifecycle(name,site,A,call->result.value);
#endif
#ifdef LIFT_VIDEOCORE
    if (vc_capture && call->result.value) lift_vc_bridge_submit_failed();
    if ((fl & (F_MEMCPY | F_MEMMOVE | F_MEMSET)) && call->result.value == A[5] &&
        A[5] < LIFT_GUEST_SIZE && A[3] <= LIFT_GUEST_SIZE - A[5] &&
        ((fl & F_MEMSET) || (A[4] < LIFT_GUEST_SIZE && A[3] <= LIFT_GUEST_SIZE - A[4])))
        lift_vc_invalidate_checked(A[5], A[3]);
    lift_vc_note_hle_result(name, A, call->result.value);
#endif
#ifdef LIFT_SHEPARD_TRACE
    if ((fl & F_PAD_READ) && lift_diag_enabled()) shepard_pad_note(name, A, call->result.value);
    if (fl & F_IME)
        LIFT_DIAG_PRINTF("SHEPARD_IME edge=%u poll=%u flip=%llu slot=%d api=%s caller=0x%llx ret=0x%llx\n",
               shepard_edge, shepard_poll, (unsigned long long)shepard_flip(), me1_current_slot(), name,
               (unsigned long long)shepard_guest_return(A[7]), (unsigned long long)call->result.value);
#endif
    {   /* malloc-family diagnostics (lift_heap.c, weak: absent unless linked) */
        extern int lift_heap_stats_on __attribute__((weak));
        extern void lift_heap_observe(const char *, const uint64_t *, uint64_t) __attribute__((weak));
        if (&lift_heap_stats_on && lift_heap_observe && lift_heap_stats_on) lift_heap_observe(name, A, call->result.value);
    }
    {   /* polling sleeps: after yielding to the other fibers, really sleep 100 us (NRO only) */
        extern void lift_usleep_pause(void) __attribute__((weak));
        if (lift_usleep_pause && (fl & F_USLEEP) && A[5] <= 1000u) {
            extern void me1_yield(void);
            struct timespec exp1_t0, exp1_t1;
            clock_gettime(CLOCK_MONOTONIC, &exp1_t0);
            /* Return state belongs to this activation even across a yield. */
#if defined(ME1_OCCL_WAKE) && ME1_OCCL_WAKE
            if (!lift_preemptive_mode || !exp1_skip_usleep_yield())
                me1_yield();        /* usleep(0) has a zero-tick deadline in bare and never yielded */
#else
            if (!lift_preemptive_mode || !exp1_skip_usleep_yield())
                me1_yield();        /* usleep(0) has a zero-tick deadline in bare and never yielded */
#endif
#if defined(ME1_OCCL_NO_WAIT) && ME1_OCCL_NO_WAIT
            extern int lift_c2_is_flip_thread(void) __attribute__((weak));
            extern void lift_c2_record_usleep_caller(uint64_t rip, uint64_t dt_ns) __attribute__((weak));
            if (lift_c2_is_flip_thread && lift_c2_is_flip_thread() && lift_c2_record_usleep_caller) {
                struct timespec nw_t0, nw_t1;
                clock_gettime(CLOCK_MONOTONIC, &nw_t0);
                lift_usleep_pause();
                clock_gettime(CLOCK_MONOTONIC, &nw_t1);
                uint64_t nw_dt = (uint64_t)(nw_t1.tv_sec - nw_t0.tv_sec) * 1000000000ull +
                                 (uint64_t)(nw_t1.tv_nsec - nw_t0.tv_nsec);
                uint64_t nw_rip = 0;
                if (A[7] && A[7] <= LIFT_GUEST_SIZE - sizeof nw_rip)
                    memcpy(&nw_rip, guest + A[7], sizeof nw_rip);
                lift_c2_record_usleep_caller(nw_rip, nw_dt);
            } else {
                lift_usleep_pause();
            }
#else
            lift_usleep_pause();
#endif
            clock_gettime(CLOCK_MONOTONIC, &exp1_t1);
            uint64_t exp1_dt = (uint64_t)(exp1_t1.tv_sec - exp1_t0.tv_sec) * 1000000000ull +
                               (uint64_t)(exp1_t1.tv_nsec - exp1_t0.tv_nsec);
            uint64_t exp1_total = __atomic_add_fetch(&exp1_usleep_wait_ns, exp1_dt, __ATOMIC_RELAXED);
            uint64_t exp1_calls = __atomic_add_fetch(&exp1_usleep_wait_calls, 1, __ATOMIC_RELAXED);
            if ((exp1_calls & 1023u) == 0)
                fprintf(stderr, "ME1_USLEEP_YIELD_WAIT exp1_skip_usleep_yield=%d calls=%llu total_ns=%llu last_ns=%llu\n",
                        exp1_skip_usleep_yield(), (unsigned long long)exp1_calls,
                        (unsigned long long)exp1_total, (unsigned long long)exp1_dt);
        }
    }
#ifdef LIFT_CALL_DIAGNOSTICS
    lift_terminal_hle_leave(name,site,A,call->result.value,guest,LIFT_GUEST_SIZE);
#endif
    lift_trace_hle(name, site, A, call->result.value);
#ifdef ME1_HLE_HISTORY
    host_hle_history_record(name, site, A, call->result.value);
#endif
    if ((fl & F_WAIT) && lift_diag_enabled()) {
        unsigned n = __atomic_add_fetch(&g_wait_trace_count, 1, __ATOMIC_RELAXED);
        if (n <= 64u || (n & 4095u) == 0) {
            uint64_t sp = A[7], ret = 0;
            if (sp + 8u <= LIFT_GUEST_SIZE) ret = *(uint64_t *)(void *)(guest + sp);
            LIFT_DIAG_PRINTF("HOST_WAIT_TRACE n=%u name=%s site=0x%llx slot=%d guest_sp=0x%llx guest_ret=0x%llx arg0=0x%llx ret=0x%llx\n",
                   n, name, (unsigned long long)site, me1_current_slot(),
                   (unsigned long long)sp, (unsigned long long)ret,
                   (unsigned long long)A[5], (unsigned long long)call->result.value);
            fflush(stdout);
        }
    }
    if ((fl & F_SYNC) && lift_diag_enabled()) {
        unsigned n = __atomic_add_fetch(&g_sync_trace_count, 1, __ATOMIC_RELAXED);
        if (n <= 64u || (n & 4095u) == 0) {
            LIFT_DIAG_PRINTF("HOST_SYNC_HLE n=%u slot=%d name=%s ret=0x%llx\n", n, me1_current_slot(), name,
                   (unsigned long long)call->result.value);
            fflush(stdout);
        }
    }
    unsigned remaining = __atomic_load_n(&lift_fast_trace_left, __ATOMIC_RELAXED);
    while (remaining && !__atomic_compare_exchange_n(&lift_fast_trace_left, &remaining, remaining - 1,
                                                      0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) { }
#ifdef ME1_F2A_CALL_SHIM
    if (remaining == 1u) {
        extern void lift_fast_gate_refresh(void);
        lift_fast_gate_refresh();
    }
#endif
    if (remaining && lift_diag_enabled()) {
        LIFT_DIAG_PRINTF("HOST_HLE_CALL %s nid=%s site=0x%llx rdi=0x%llx rsi=0x%llx rdx=0x%llx -> 0x%llx\n",
               name, nid, (unsigned long long)site, (unsigned long long)A[5], (unsigned long long)A[4],
               (unsigned long long)A[3], (unsigned long long)call->result.value);
        fflush(stdout);
    }
}

/* Indirect branch to a guest RIP that has no lifted function (trampoline.S). */
void me1_dispatch_external_c(uint64_t rip, uint64_t gsp, LiftHleCall *call) {
#ifdef ME1_HLE_HISTORY
    lift_host_hle_history_dump();
#endif
    unsigned origin_valid = gsp <= LIFT_GUEST_SIZE && LIFT_GUEST_SIZE - gsp >= 8;
    uint64_t from = 0; if (origin_valid) memcpy(&from, guest + gsp, 8);
    const char *last = last_shim_load();
    lift_terminal_indirect("indirect_unmapped",rip,from,gsp,origin_valid,!!lift_stop_on_placeholder,last);
    fprintf(stderr, "HOST_INDIRECT_UNMAPPED rip=0x%llx from=0x%llx last_shim=%s\n", (unsigned long long)rip,
           (unsigned long long)from, last ? last : "-");
    fflush(stdout);
    lift_placeholder_hit("INDIRECT_UNMAPPED");
    call->result.value = 0;
    lift_terminal_indirect("indirect_return_zero",rip,from,gsp,origin_valid,0,last);
}

typedef uint64_t (*FastHleFn)(uint8_t *, uint64_t, uint64_t, uint64_t);
extern uint64_t lift_fast_memcpy(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_memmove(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_memset(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_wcscmp(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_heap_malloc(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_heap_free(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern int lift_heap_stats_on __attribute__((weak));
extern uint64_t lift_fast_threadid(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_timecounter(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_memcmp(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_strlen(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_wcslen(uint8_t *,uint64_t,uint64_t,uint64_t);
extern uint64_t lift_fast_heap_realloc(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_heap_calloc(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_towctrans(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_towlower(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_towupper(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_pthread_mutex_lock(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_pthread_mutex_unlock(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_pthread_mutex_trylock(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_sce_mutex_lock(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_sce_mutex_unlock(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern uint64_t lift_fast_sce_mutex_trylock(uint8_t *,uint64_t,uint64_t,uint64_t) __attribute__((weak));
#define FAST_TABLE_SIZE 8192u
uintptr_t lift_fast_tbl[FAST_TABLE_SIZE];
uint64_t lift_fast_plt_base, lift_fast_tbl_count;
unsigned lift_fast_hle_enabled, lift_fast_diag_block;
_Thread_local unsigned lift_fast_hle_calls;
#ifdef LIFT_CALL_DIAGNOSTICS
void lift_fast_count_local(void) { ++lift_fast_hle_calls; }
#endif
int *lift_fast_heap_stats_ptr;
#ifdef ME1_F2A_CALL_SHIM
uint32_t lift_fast_gate;
uint64_t lift_fast_plt_bounds[2] __attribute__((aligned(16)));
void lift_fast_gate_refresh(void) {
    unsigned enabled = __atomic_load_n(&lift_fast_hle_enabled, __ATOMIC_RELAXED);
    unsigned limit = __atomic_load_n(&lift_hle_limit, __ATOMIC_RELAXED);
    unsigned trace = __atomic_load_n(&lift_fast_trace_left, __ATOMIC_RELAXED);
    unsigned diag = __atomic_load_n(&lift_fast_diag_block, __ATOMIC_RELAXED);
    int *hs_ptr = __atomic_load_n(&lift_fast_heap_stats_ptr, __ATOMIC_RELAXED);
    int hs = hs_ptr ? __atomic_load_n(hs_ptr, __ATOMIC_RELAXED) : 0;
    uint32_t gate = (enabled && !limit && !trace && !diag && !hs) ? 1u : 0u;
    __atomic_store_n(&lift_fast_gate, gate, __ATOMIC_RELEASE);
}
#endif
static void lift_fast_init(void) {
    memset(lift_fast_tbl,0,sizeof lift_fast_tbl);
#if defined(__SWITCH__)
    lift_fast_diag_block=lift_diag_enabled();
#else
    lift_fast_diag_block=0;
#endif
    lift_fast_tbl_count=0; lift_fast_plt_base=UINT64_MAX;
    for (size_t i=0;i<me1_import_map_count;i++)
        if (me1_import_map[i].guest_entry < lift_fast_plt_base)
            lift_fast_plt_base=me1_import_map[i].guest_entry;
    if (lift_fast_plt_base == UINT64_MAX || (lift_fast_plt_base & 15)) {
#ifdef ME1_F2A_CALL_SHIM
        lift_fast_plt_bounds[0] = lift_fast_plt_base;
        lift_fast_plt_bounds[1] = lift_fast_tbl_count;
        lift_fast_gate_refresh();
#endif
        return;
    }
    /* Tier 2 is the production default; keep an explicit diagnostic opt-out. */
    const char *tier2_env=getenv("ME1_FAST_TIER2");
    int tier2=!(tier2_env && tier2_env[0]=='0' && !tier2_env[1]);
    for (size_t i=0;i<me1_import_map_count;i++) {
        const Me1Import *m=&me1_import_map[i];
        if (m->guest_entry < lift_fast_plt_base || ((m->guest_entry-lift_fast_plt_base)&15)) continue;
        uint64_t index=(m->guest_entry-lift_fast_plt_base)>>4;
        if(index>=FAST_TABLE_SIZE || !m->resolved_name) continue;
        FastHleFn f=0; uintptr_t heap=0;
        if (!strcmp(m->resolved_name,"memcpy")) f=lift_fast_memcpy;
        else if (!strcmp(m->resolved_name,"memmove")) f=lift_fast_memmove;
        else if (!strcmp(m->resolved_name,"memset")) f=lift_fast_memset;
        else if (!strcmp(m->resolved_name,"wcscmp")) f=lift_fast_wcscmp;
        else if (!strcmp(m->resolved_name,"malloc")) {f=lift_fast_heap_malloc; heap=1;}
        else if (!strcmp(m->resolved_name,"free")) {f=lift_fast_heap_free; heap=1;}
        else if (tier2 && (!strcmp(m->resolved_name,"scePthreadGetthreadid") || !strcmp(m->resolved_name,"pthread_getthreadid_np"))) {f=lift_fast_threadid; heap=1;}
        else if (tier2 && !strcmp(m->resolved_name,"sceKernelGetProcessTimeCounter")) {f=lift_fast_timecounter; heap=1;}
        else if (tier2 && !strcmp(m->resolved_name,"realloc")) {f=lift_fast_heap_realloc; heap=1;}
        else if (tier2 && !strcmp(m->resolved_name,"calloc")) {f=lift_fast_heap_calloc; heap=1;}
        else if (tier2 && !strcmp(m->resolved_name,"memcmp")) f=lift_fast_memcmp;
        else if (tier2 && !strcmp(m->resolved_name,"strlen")) {f=lift_fast_strlen; heap=1;}
        else if (tier2 && !strcmp(m->resolved_name,"wcslen")) f=lift_fast_wcslen;
        else if (tier2 && (!strcmp(m->resolved_name,"_Towctrans") || !strcmp(m->resolved_name,"towctrans"))) f=lift_fast_towctrans;
        else if (tier2 && !strcmp(m->resolved_name,"towlower")) f=lift_fast_towlower;
        else if (tier2 && !strcmp(m->resolved_name,"towupper")) f=lift_fast_towupper;
        else if (tier2 && (!strcmp(m->resolved_name,"pthread_mutex_lock") || !strcmp(m->resolved_name,"pthread_MutexLock"))) {f=lift_fast_pthread_mutex_lock; heap=1;}
        else if (tier2 && (!strcmp(m->resolved_name,"pthread_mutex_unlock") || !strcmp(m->resolved_name,"pthread_MutexUnlock"))) {f=lift_fast_pthread_mutex_unlock; heap=1;}
        else if (tier2 && (!strcmp(m->resolved_name,"pthread_mutex_trylock") || !strcmp(m->resolved_name,"pthread_MutexTrylock"))) {f=lift_fast_pthread_mutex_trylock; heap=1;}
        else if (tier2 && (!strcmp(m->resolved_name,"scePthreadMutexLock") || !strcmp(m->resolved_name,"scePthreadmutex_lock"))) {f=lift_fast_sce_mutex_lock; heap=1;}
        else if (tier2 && (!strcmp(m->resolved_name,"scePthreadMutexUnlock") || !strcmp(m->resolved_name,"scePthreadmutex_unlock"))) {f=lift_fast_sce_mutex_unlock; heap=1;}
        else if (tier2 && (!strcmp(m->resolved_name,"scePthreadMutexTrylock") || !strcmp(m->resolved_name,"scePthreadmutex_trylock"))) {f=lift_fast_sce_mutex_trylock; heap=1;}
        if (f && !((uintptr_t)f & 3)) lift_fast_tbl[index]=(uintptr_t)f|heap;
#ifdef ME1_FAST_TRAMP_LEAF
        /* Bit 1 is free on aligned code pointers. Validate the PLT identity
         * before enabling an assembly leaf, and leave the Towctrans fallback. */
        const char *name = m->resolved_name;
        if ((index == 534 && !strcmp(name, "sceKernelReadTsc")) ||
            (index == 91 && !strcmp(name, "__isfinitef")) ||
            (index == 92 && !strcmp(name, "__isnanf")) ||
            (index == 191 && lift_fast_tbl[index] && !strcmp(name, "_Towctrans")))
            lift_fast_tbl[index] |= 2u;
#ifdef ME1_FAST_TRAMP_SYNC
        if (lift_fast_tbl[index] &&
            ((index == 4 && f == lift_fast_threadid && !strcmp(name, "scePthreadGetthreadid")) ||
             (index == 14 && f == lift_fast_sce_mutex_unlock) ||
             (index == 31 && f == lift_fast_sce_mutex_lock) ||
             (index == 105 && f == lift_fast_pthread_mutex_unlock) ||
             (index == 108 && f == lift_fast_pthread_mutex_lock)))
            lift_fast_tbl[index] |= 2u;
#endif
#endif
        if (index+1>lift_fast_tbl_count) lift_fast_tbl_count=index+1;
    }
    const char *enabled=getenv("ME1_FAST_HLE");
#if defined(__SWITCH__) && defined(ME1_FAST_HLE) && ME1_FAST_HLE
    if (!enabled) enabled="1";
#endif
    lift_fast_hle_enabled=enabled && *enabled=='1' && !enabled[1];
#if defined(ME1_HLE_HISTORY) || (defined(__SWITCH__) && (!defined(LIFT_NOLOG) || !defined(LIFT_TRACE_RING) || LIFT_TRACE_RING))
    /* The Switch return trace writes the ring even while the diagnostic UI is off. */
    lift_fast_hle_enabled=0;
#endif
    lift_fast_heap_stats_ptr = &lift_heap_stats_on;
    if (lift_fast_heap_stats_ptr && *lift_fast_heap_stats_ptr) lift_fast_hle_enabled=0;
#if defined(__SWITCH__)
    lift_fast_diag_block=lift_diag_enabled();
#else
    lift_fast_diag_block=0;
#endif
#ifdef ME1_F2A_CALL_SHIM
    lift_fast_plt_bounds[0] = lift_fast_plt_base;
    lift_fast_plt_bounds[1] = lift_fast_tbl_count;
    lift_fast_gate_refresh();
#endif
}

#ifdef ME1_TRAMP_BENCH
#include "lift_session.h"

extern void lift_tramp_bench_sample(unsigned path);

static inline uint64_t tramp_bench_ticks(void) {
    uint64_t ticks;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(ticks) :: "memory");
    return ticks;
}

void lift_tramp_bench(void) {
    static int ran;
    if (ran) return;
    ran = 1;

    uint64_t freq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (!freq) return;

    LiftGuestContext *ctx = lift_guest_context_current();
    uint64_t flags_prefix;
    memcpy(&flags_prefix, &ctx->cf, sizeof flags_prefix);
    uint64_t nzcv = ctx->arm_nzcv;

    enum { paths = 4, batch = 16, max_samples = 100000 };
    uint64_t ticks[paths] = {0};
    unsigned samples = 0;
    const uint64_t start = tramp_bench_ticks();
    /* Leave headroom for the last batch and context restoration. */
    const uint64_t budget = freq * 9 / 1000;
    while ((samples + batch) * paths <= max_samples) {
        uint64_t round[paths];
        unsigned path;
        for (path = 0; path < paths; ++path) {
            uint64_t t0 = tramp_bench_ticks();
            if (t0 - start >= budget) break;
            for (unsigned i = 0; i < batch; ++i) lift_tramp_bench_sample(path);
            round[path] = tramp_bench_ticks() - t0;
        }
        if (path != paths) break;
        for (path = 0; path < paths; ++path) ticks[path] += round[path];
        samples += batch;
    }
    memcpy(&ctx->cf, &flags_prefix, sizeof flags_prefix);
    ctx->arm_nzcv = nzcv;

    unsigned long long ns[paths];
    for (unsigned path = 0; path < paths; ++path)
        ns[path] = samples ? ticks[path] * 1000000000ull / (freq * samples) : 0;
    char line[192];
    int n = snprintf(line, sizeof line,
                     "TRAMP_BENCH iterations=%u empty_ns=%llu leaf_ns=%llu fast608_ns=%llu hle_save_ns=%llu",
                     samples, ns[0], ns[1], ns[2], ns[3]);
    if (n > 0 && (size_t)n < sizeof line) {
        puts(line);
        lift_session_log_line(line);
    }
}
#endif

/* Immutable 256K open-addressed read-only indirect-call hash table.
 * Populated once in lift_patch_imports() before any secondary game thread starts.
 * Hash must match runtime/bare/dispatch_guest.S bit-for-bit:
 *   idx = ((rip ^ (rip >> 16)) * 0x9E3779B97F4A7C15ULL) >> 46
 */
typedef struct { uint64_t guest_addr; void (*fn)(void); } recomp_dispatch_row_t;
extern const recomp_dispatch_row_t recomp_dispatch_rows[];
extern const size_t recomp_dispatch_count;

typedef struct RecompImmIcEntry {
    uint64_t guest_rip;   /* 0 == empty sentinel */
    uint64_t host_fn;
} RecompImmIcEntry;

#define RECOMP_IMM_IC_BITS 18u
#define RECOMP_IMM_IC_SIZE (1u << RECOMP_IMM_IC_BITS)
#define RECOMP_IMM_IC_MASK (RECOMP_IMM_IC_SIZE - 1u)
#define RECOMP_IMM_IC_MAX_PROBE 16u

RecompImmIcEntry recomp_imm_ic_tbl[RECOMP_IMM_IC_SIZE] __attribute__((visibility("hidden"), aligned(64)));
uint32_t recomp_imm_ic_ready __attribute__((visibility("hidden")));

static void recomp_imm_ic_init(void) {
    if (__atomic_load_n(&recomp_imm_ic_ready, __ATOMIC_ACQUIRE))
        return;
    memset(recomp_imm_ic_tbl, 0, sizeof(recomp_imm_ic_tbl));
    unsigned max_probe = 0;
#ifdef LIFT_PROFILE_ME2
    unsigned table_full = 0;
#endif
    for (size_t i = 0; i < recomp_dispatch_count; ++i) {
        uint64_t rip = recomp_dispatch_rows[i].guest_addr;
        uint64_t fn = (uint64_t)(uintptr_t)recomp_dispatch_rows[i].fn;
        if (!rip || !fn) continue;
        uint64_t h = ((rip ^ (rip >> 16)) * 0x9E3779B97F4A7C15ULL) >> (64u - RECOMP_IMM_IC_BITS);
        unsigned probe = 0;
        for (;;) {
            size_t idx = (size_t)((h + probe) & RECOMP_IMM_IC_MASK);
            uint64_t cur = recomp_imm_ic_tbl[idx].guest_rip;
            if (cur == 0) {
                recomp_imm_ic_tbl[idx].guest_rip = rip;
                recomp_imm_ic_tbl[idx].host_fn = fn;
                ++probe;
                if (probe > max_probe) max_probe = probe;
                break;
            }
            if (cur == rip) break; /* keep first entry (matches lower_bound binary search) */
            ++probe;
            if (probe >= RECOMP_IMM_IC_SIZE) {
#ifdef LIFT_PROFILE_ME2
                table_full = 1;
#else
                max_probe = RECOMP_IMM_IC_MAX_PROBE + 1u;
#endif
                break;
            }
        }
    }
#ifdef LIFT_PROFILE_ME2
    if (!table_full)
        __atomic_store_n(&recomp_imm_ic_ready, 1u, __ATOMIC_RELEASE);
#else
    if (max_probe <= RECOMP_IMM_IC_MAX_PROBE)
        __atomic_store_n(&recomp_imm_ic_ready, 1u, __ATOMIC_RELEASE);
#endif
}

#ifdef LIFT_PROFILE_ME2
/* The ME2 generated bridge exports recomp_dispatch_rows, while indirect-call
 * entry points in dispatch_guest.S reach this function to resolve guest VAs. */
__asm__(
    ".text\n"
    ".p2align 2\n"
    "me2_guest_ret0:\n"
    "    mov x19, xzr\n"
    "    add x26, x26, #8\n"
    "    ret\n"
);
extern void me2_guest_ret0(void);

void me2_branch_trace(uint64_t guest_rip, uint64_t rax) {
    fprintf(stderr, "ME2_BRANCH guest=0x%llx rax=0x%llx\n",
            (unsigned long long)guest_rip, (unsigned long long)rax);
    fflush(stderr);
}

void *recomp_lookup_guest(uint64_t rip) {
    uint64_t grsp = 0, grbp = 0;
    __asm__ volatile("mov %0, x26\nmov %1, x25\n" : "=r"(grsp), "=r"(grbp));
    uint64_t caller = (uint64_t)(uintptr_t)__builtin_return_address(0);
    if (__atomic_load_n(&me2_post20_trace, __ATOMIC_ACQUIRE)) {
        unsigned n=__atomic_add_fetch(&me2_post20_lookup_count, 1u, __ATOMIC_RELAXED);
        if (n <= 40u) {
            fprintf(stderr, "ME2_POST20_LOOKUP n=%u guest=0x%llx\n", n, (unsigned long long)rip);
            fflush(stderr);
        }
    }
    if (__atomic_load_n(&me2_post_rsc, __ATOMIC_ACQUIRE)) {
        static unsigned me2_ic_cnt;
        unsigned ic = __atomic_add_fetch(&me2_ic_cnt, 1u, __ATOMIC_RELAXED);
        extern void me2_rlog_line(const char *s) __attribute__((weak));
        if (ic <= 40u && me2_rlog_line) {
            char ibuf[160];
            snprintf(ibuf, sizeof ibuf, "ME2_IC_POST_RSC n=%u target=0x%llx caller=0x%llx",
                     ic, (unsigned long long)rip, (unsigned long long)caller);
            me2_rlog_line(ibuf);
        }
    }
    recomp_imm_ic_init();
    if (!__atomic_load_n(&recomp_imm_ic_ready, __ATOMIC_ACQUIRE)) {
        fprintf(stderr, "[ME2_MISS] target=0x%llx caller=0x%llx table_not_ready\n",
                (unsigned long long)rip, (unsigned long long)caller);
        fflush(stderr);
        __builtin_trap();
    }
    uint64_t h = ((rip ^ (rip >> 16)) * 0x9E3779B97F4A7C15ULL) >>
                 (64u - RECOMP_IMM_IC_BITS);
    for (unsigned probe = 0; probe < RECOMP_IMM_IC_SIZE; ++probe) {
        size_t idx = (size_t)((h + probe) & RECOMP_IMM_IC_MASK);
        if (recomp_imm_ic_tbl[idx].guest_rip == rip) {
            void *host_fn = (void *)(uintptr_t)recomp_imm_ic_tbl[idx].host_fn;
            if (!host_fn) {
                uint64_t ret_ip = 0;
                if (grsp && grsp <= LIFT_GUEST_SIZE - 8u)
                    memcpy(&ret_ip, guest + grsp, sizeof ret_ip);
                extern void me2_rlog_line(const char *s) __attribute__((weak));
                if (me2_rlog_line) {
                    char mbuf[256];
                    snprintf(mbuf, sizeof mbuf, "[ME2_MISS_NULL] target=0x%llx caller=0x%llx ret_ip=0x%llx",
                             (unsigned long long)rip, (unsigned long long)caller, (unsigned long long)ret_ip);
                    me2_rlog_line(mbuf);
                }
                fprintf(stderr, "[ME2_MISS] target=0x%llx caller=0x%llx ret_ip=0x%llx null_host_fn grsp=0x%llx grbp=0x%llx stack=",
                        (unsigned long long)rip, (unsigned long long)caller, (unsigned long long)ret_ip,
                        (unsigned long long)grsp, (unsigned long long)grbp);
                for (unsigned i = 0; i < 16u && grsp && grsp <= LIFT_GUEST_SIZE - 8u * (i + 1u); ++i) {
                    uint64_t val = 0;
                    memcpy(&val, guest + grsp + 8u * i, sizeof val);
                    fprintf(stderr, "%s0x%llx", i ? "," : "", (unsigned long long)val);
                }
                fputc('\n', stderr);
                fflush(stderr);
                __builtin_trap();
            }
            if (rip == UINT64_C(0x17c92e0)) {
                fprintf(stderr, "[ME2_STAGE] main_entered target=0x17c92e0 caller=0x%llx\n",
                        (unsigned long long)caller);
                fflush(stderr);
            }
            return host_fn;
        }
        if (recomp_imm_ic_tbl[idx].guest_rip == 0)
            break;
    }
    if (rip == UINT64_C(0x1d1be90)) {
        /* sceFiosIOFilterPsarcDearchiver (not emitted as a direct shim because
         * it is referenced via a reloc64 data pointer at 0x2556420). */
        fprintf(stderr, "[ME2_SHIM] target=0x1d1be90 name=sceFiosIOFilterPsarcDearchiver caller=0x%llx\n",
                (unsigned long long)caller);
        fflush(stderr);
        return (void *)(uintptr_t)me2_guest_ret0;
    }
    {
        extern void me2_rlog_line(const char *s) __attribute__((weak));
        char mbuf[512];
        snprintf(mbuf, sizeof mbuf, "[ME2_MISS] target=0x%llx caller=0x%llx grsp=0x%llx grbp=0x%llx",
                 (unsigned long long)rip, (unsigned long long)caller,
                 (unsigned long long)grsp, (unsigned long long)grbp);
        if (me2_rlog_line) me2_rlog_line(mbuf);
    }
    fprintf(stderr, "[ME2_MISS] target=0x%llx caller=0x%llx grsp=0x%llx grbp=0x%llx stack=",
            (unsigned long long)rip, (unsigned long long)caller,
            (unsigned long long)grsp, (unsigned long long)grbp);
    for (unsigned i = 0; i < 12u && grsp && grsp <= LIFT_GUEST_SIZE - 8u * (i + 1u); ++i) {
        uint64_t val = 0;
        memcpy(&val, guest + grsp + 8u * i, sizeof val);
        fprintf(stderr, "%s0x%llx", i ? "," : "", (unsigned long long)val);
    }
    fputc('\n', stderr);
    fflush(stderr);
    __builtin_trap();
}

#endif

/* GOT/slot patching, same policy as pd3_entry.c patch_imports(). */
int lift_patch_imports(void) {
    recomp_imm_ic_init();
    lift_fast_init();
#ifdef LIFT_PROFILE_ME2
    unsigned preserved = 0;
    uint64_t preserved_slot = 0, preserved_target = 0;
#endif
    for (unsigned i = 0; i < import_slots_len; i++) {
        if (import_slots[i].type != 7) continue;
        uint64_t v = import_slots[i].vaddr;
        if (v + 8 > LIFT_GUEST_SIZE) continue;
        uint64_t ident = me1_identity_for(v);
#ifdef LIFT_PROFILE_ME2
        uint64_t existing = *(uint64_t *)(void *)(guest + v);
        /* Pre-resolved PRX imports point directly into the lifted module.
         * Keep those targets intact: replacing them with their import
         * identity can make a call resolve back to its own PLT slot. */
        int in_lifted_prx =
            (existing >= UINT64_C(0x2770000) && existing < UINT64_C(0x28fe000)) ||
            (existing >= UINT64_C(0x2900000) && existing < UINT64_C(0x2a21000));
        if (existing != 0 && existing != ident && in_lifted_prx) {
            if (preserved == 0) {
                preserved_slot = v;
                preserved_target = existing;
            }
            ++preserved;
            continue;
        }
#endif
        *(uint64_t *)(void *)(guest + v) = ident ? ident : (uint64_t)(uintptr_t)import_slots[i].fn;
    }
    int rc = me1_apply_function_imports(guest, LIFT_GUEST_SIZE);
    for (unsigned i = 0; i < me1_object_slot_count; i++) {
#ifdef LIFT_PROFILE_ME2
        /* These relocations are already resolved to the real object exports
         * inside the lifted image. Preserve those addresses; a synthetic
         * 64-byte object cell hides the actual libc state from startup. */
        uint64_t target = *(uint64_t *)(void *)(guest + me1_object_slots[i].vaddr);
        if (target == 0 || target >= LIFT_EXPECTED_IMAGE_SIZE) {
            fprintf(stderr, "[ME2_OBJECT_MISS] name=%s slot=0x%llx target=0x%llx\n",
                    me1_object_slots[i].name,
                    (unsigned long long)me1_object_slots[i].vaddr,
                    (unsigned long long)target);
            fflush(stderr);
            __builtin_trap();
        }
        fprintf(stderr, "[ME2_OBJECT_BIND] name=%s slot=0x%llx target=0x%llx\n",
                me1_object_slots[i].name,
                (unsigned long long)me1_object_slots[i].vaddr,
                (unsigned long long)target);
#else
        uint64_t cell = LIFT_DATA_CELLS_OFF + (uint64_t)i * 64u;
        memset(guest + cell, 0, 64);
        *(uint64_t *)(void *)(guest + me1_object_slots[i].vaddr) = cell;
        if (strcmp(me1_object_slots[i].name, "__stack_chk_guard") == 0)
            *(uint64_t *)(void *)(guest + cell) = 0x5A5A5A5Aull;
#endif
    }
#ifdef LIFT_PROFILE_ME2
    fprintf(stderr, "ME2_IMPORT_PRESERVED count=%u sample=0x%llx->0x%llx\n",
            preserved, (unsigned long long)preserved_slot,
            (unsigned long long)preserved_target);
    fprintf(stderr, "ME2_IMPORT_POST slot=0x2556ab0 value=0x%llx\n",
            (unsigned long long)*(uint64_t *)(void *)(guest + UINT64_C(0x2556ab0)));
#endif
#ifdef ME1_TRAMP_BENCH
    if (!rc) lift_tramp_bench();
#endif
    return rc;
}

const char *lift_terminal_resolve_fast(uint64_t site) {const char *name=me1_name_for(site);if(name)return name;const Me1Import *imp=me1_import_by_entry(site);return imp?imp->resolved_name:NULL;}

#if LIFT_DIAG_MAIN_CPU
void lift_diag_main_cpu_fast_hle(uint64_t site, const void *fn_ptr,
                                 uint64_t t0, uint64_t t1) {
    const char *name = NULL;
    LiftDiagSubsys subsys = LIFT_DIAG_SUBSYS_REST;
    if (fn_ptr == (const void *)lift_fast_memcpy) { name = "memcpy"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_memmove) { name = "memmove"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_memset) { name = "memset"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_memcmp) { name = "memcmp"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_heap_malloc) { name = "malloc"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_heap_free) { name = "free"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_heap_realloc) { name = "realloc"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_heap_calloc) { name = "calloc"; subsys = LIFT_DIAG_SUBSYS_MEMORY; }
    else if (fn_ptr == (const void *)lift_fast_threadid) { name = "scePthreadGetthreadid"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else if (fn_ptr == (const void *)lift_fast_timecounter) { name = "sceKernelGetProcessTimeCounter"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_strlen) { name = "strlen"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_wcslen) { name = "wcslen"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_wcscmp) { name = "wcscmp"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_towctrans) { name = "_Towctrans"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_towlower) { name = "towlower"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_towupper) { name = "towupper"; subsys = LIFT_DIAG_SUBSYS_REST; }
    else if (fn_ptr == (const void *)lift_fast_pthread_mutex_lock) { name = "pthread_mutex_lock"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else if (fn_ptr == (const void *)lift_fast_pthread_mutex_unlock) { name = "pthread_mutex_unlock"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else if (fn_ptr == (const void *)lift_fast_pthread_mutex_trylock) { name = "pthread_mutex_trylock"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else if (fn_ptr == (const void *)lift_fast_sce_mutex_lock) { name = "scePthreadMutexLock"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else if (fn_ptr == (const void *)lift_fast_sce_mutex_unlock) { name = "scePthreadMutexUnlock"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else if (fn_ptr == (const void *)lift_fast_sce_mutex_trylock) { name = "scePthreadMutexTrylock"; subsys = LIFT_DIAG_SUBSYS_SYNC_THREADS; }
    else {
        name = lift_terminal_resolve_fast(site);
        subsys = lift_diag_main_cpu_classify(name);
    }
    lift_diag_record_fast_resolved(site, name, subsys, t0, t1);
}
#endif
