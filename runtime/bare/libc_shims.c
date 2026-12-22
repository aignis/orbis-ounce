/* Provisional HLE implementations for the imports the ARM64 trace actually reaches.
 *
 * This is the piece that makes shims *return* something meaningful instead of the default
 * zero. It is deliberately small and dependency-free: guest memory is addressed as
 * `base + guest_offset`, exactly like the lifted code does.
 *
 * Everything here is a stopgap except the string/memory primitives, which are honest
 * implementations over guest memory (and therefore testable).
 */

#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
#include "hle_call.h"

#if defined(ME1_FIOS_TEST)
#define GUEST_SIZE 4096u
#else
#define GUEST_SIZE (3584u * 1024u * 1024u) /* 3.5 GB window (r89: 2 GB in P-D36, 1 GB in P-D35) */
#endif
/* Guest layout (P-D35): heap and direct memory must NOT overlap each other, the thread
 * stacks (0x06000000+) or the game's direct mapping. Before this the heap started at
 * 0x03800000 with no upper bound and grew through both. */
#if defined(__aarch64__)
#define HEAP_OFF   0x10000000u /* malloc heap: 0x10000000..0x40000000 (768 MB) */
#define HEAP_END   0x40000000u
#define DIRECT_OFF 0x40000000u /* direct memory arena: 0x40000000..0xE0000000 (2.5 GB). r89: ME1 asks for a
                               * 2 GB GPU pool (guest 0x1630deb); on failure it keeps a phantom pool at base 0
                               * and its textures overwrite the malloc heap. shadPS4 exposes ~4.7 GB. */
#define DIRECT_END 0xE0000000ull
#else /* host build of tools/check_hle_libc.py: its guest buffer is 96 MiB */
#define HEAP_OFF   0x03800000u
#define HEAP_END   0x05000000u
#define DIRECT_OFF 0x05000000u
#define DIRECT_END 0x06000000ull
#endif
#define TLS_OFF_V 0x02FEF000u
#if defined(__aarch64__)
#define LIBC_TABLES_OFF 0x0C000000u /* ctype tables + scratch (P-D35); thread stacks end at 0x09000000 */
#else
#define LIBC_TABLES_OFF 0x05F00000u
#endif

extern uint8_t guest[];

/* Cooperative threads (runtime/bare/threads.c, threads.S). */
void me1_yield(void);
void me1_time_yield(uint64_t value);
#include "hle_service_locks.h"
int me1_current_slot(void);
void me1_log(const char *s, uint64_t v);
void me1_puts(const char *s);
int me1_thread_create(uint64_t fn, uint64_t arg);
int me1_thread_launch(int idx) __attribute__((weak));
int me1_native_threads_enabled(void) __attribute__((weak));
int me1_thread_join_value(int idx,uint64_t *result) __attribute__((weak));
void me1_thread_apply_attr(int idx,uint64_t attr) __attribute__((weak));
int me1_thread_metadata(const char*,const uint64_t*,uint64_t*) __attribute__((weak));
int me1_thread_join(int idx);
int me1_thread_detach(int idx);
void me1_switch_to(int idx);
int me1_current_slot(void);
int me1_key_create(void);
void me1_key_set(int key, uint64_t value);
uint64_t me1_key_get(int key);
int me1_sema_create(int initial);
int me1_sema_signal(int id);
int me1_sema_wait(int id, int tries);
int me1_sema_wait_ns(int id,uint64_t timeout_ns) __attribute__((weak));
/* Full PS4 semaphore API (lift_threads.c); absent in bare builds -> legacy fallback. */
int me1_sema_create_ex(int initial,int max,int fifo) __attribute__((weak));
int me1_sema_signal_n(int id,int n) __attribute__((weak));
int me1_sema_wait_full(int id,int need,uint32_t *timeout_us,int coop_tries) __attribute__((weak));
int me1_sema_poll(int id,int need) __attribute__((weak));
int me1_sema_cancel(int id,int set_count,int *num_waiters) __attribute__((weak));
int me1_sema_delete(int id) __attribute__((weak));

typedef struct heap_blk { uint64_t size; struct heap_blk *next; } heap_blk;
extern const uint8_t toc_blob_start[];
extern const uint8_t toc_blob_end[];
#if !defined(__aarch64__) && !defined(ME1_SERVICE_TEST)
/* Host build (tools/check_hle_libc.py): the runtime-side symbols do not exist there. */
const uint8_t toc_blob_start[1], toc_blob_end[1];
const char filelist_start[1], filelist_end[1];
void me1_log(const char *s, uint64_t v) { (void)s; (void)v; }
void me1_puts(const char *s) { (void)s; }
void me1_yield(void) {}
unsigned me1_trace_budget;
int me1_math_dispatch(const char *n, const uint64_t *a, uint64_t *r, uint64_t g) { (void)n; (void)a; (void)r; (void)g; return 0; }
int me1_current_slot(void) { return 0; }
int me1_thread_create(uint64_t fn, uint64_t arg) { (void)fn; (void)arg; return -1; }
int me1_thread_join(int idx) { (void)idx; return 0; }
int me1_thread_detach(int idx) { (void)idx; return 0; }
void me1_switch_to(int idx) { (void)idx; }
int me1_key_create(void) { return 0; }
void me1_key_set(int key, uint64_t value) { (void)key; (void)value; }
uint64_t me1_key_get(int key) { (void)key; return 0; }
int me1_sema_create(int initial) { (void)initial; return 0; }
int me1_sema_signal(int id) { (void)id; return 0; }
int me1_sema_wait(int id, int tries) { (void)id; (void)tries; return 0; }
#endif
static LiftMutex misc_service_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE,"misc_service");
static LiftMutex fios_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE,"fios");
static LiftMutex sync_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE,"sync");
static LiftMutex evf_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE,"evf");
static LiftMutex rng_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE,"rng");
static LiftMutex format_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_SERVICE,"format");
static LiftMutex bare_eq_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_EQ,"bare_eq");
static LiftMutex alloc_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_HEAP,"alloc");
static heap_blk *free_list;
static _Atomic uint64_t direct_next = DIRECT_OFF; /* direct-memory arena inside the guest window */
static _Atomic uint64_t heap_next = HEAP_OFF + 0x1000;
uint64_t me1_heap_top(void) { return heap_next; }
uint64_t me1_direct_top(void) { return direct_next; }

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int cached_import_name(const char *name,const char **slot,const char *literal) {
 const char *cached=__atomic_load_n(slot,__ATOMIC_ACQUIRE);
 if(name==cached)return 1;
 if(!cached && str_eq(name,literal)) {
  __atomic_compare_exchange_n(slot,&cached,name,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);return 1;
 }
 return 0;
}

static int str_pref(const char *a, const char *b) {
    while (*b) {
        if (*a++ != *b++) return 0;
    }
    return 1;
}

unsigned hle_guard_hits;

/* P-AUDIT: imports no handler claimed. Logs "UNIMPL_IMPORT <name> ret=0x.." once per name (names come from
 * the per-site cache, so the pointer is stable; a string compare covers duplicate sites).
 * me1_unimpl_count / me1_unimpl_last let the host harness (tools/audit_imports.py) see the fall-through. */
unsigned me1_unimpl_count;
const char *me1_unimpl_last;
static uint64_t unimpl_import_locked(const char *name) {
    static const char *seen[1024];
    static unsigned nseen;
    uint64_t ret = 0;
    if (str_pref(name, "scePthread") || str_pref(name, "pthread_")) ret = 0;       /* attr/sched/affinity: no-op success */
    else if (str_pref(name, "sceGnm") || str_pref(name, "sceVideoOut")) ret = 0;   /* gnm_driver "observed, not handled": 0 as before */
    else if (str_pref(name, "sce")) {
        /* closing/destroying something that could never be opened is a harmless no-op; anything else is ENOSYS */
        static const char *const cleanup[] = {"Terminate", "Destroy", "Close", "Delete", "Unreserve", "Unset", "Unload", "Free"};
        ret = 0x8002004Eull;                                                        /* SCE_KERNEL_ERROR_ENOSYS (0x80020000 | 78) */
        for (unsigned c = 0; c < sizeof cleanup / sizeof cleanup[0]; c++)
            for (const char *n = name; *n; n++)
                if (str_pref(n, cleanup[c])) ret = 0;
    }
    me1_unimpl_count++;
    me1_unimpl_last = name;
    unsigned i = 0;
    for (; i < nseen; i++) if (seen[i] == name) return ret;
    for (i = 0; i < nseen; i++) if (str_eq(seen[i], name)) return ret;
    if (nseen < 1024) seen[nseen++] = name;
    char buf[160];
    unsigned k = 0;
    const char *pre = "UNIMPL_IMPORT ";
    while (*pre) buf[k++] = *pre++;
    for (const char *n = name; *n && k < sizeof buf - 8; n++) buf[k++] = *n;
    const char *post = " ret=";
    while (*post) buf[k++] = *post++;
    buf[k] = 0;
    me1_log(buf, ret);
    return ret;
}


static LiftMutex unimpl_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_LOG);
static uint64_t unimpl_import(const char *name) {
 lift_mutex_lock(&unimpl_lock);uint64_t value=unimpl_import_locked(name);lift_mutex_unlock(&unimpl_lock);return value;
}

/* Every guest access goes through this check: the guest can (and does) hand us pointers
 * that are not guest offsets, e.g. when a data import has no valid storage yet. */
static int gok(uint64_t off, uint64_t len) {
    if (off >= GUEST_SIZE || len > GUEST_SIZE - off) {
        __atomic_fetch_add(&hle_guard_hits,1,__ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}

/* Generic timer. The host build of tools/check_hle_libc.py compiles this file for x86-64,
 * so the AArch64 system-register reads need a portable fallback. */
static uint64_t cnt_freq(void) {
#if defined(__aarch64__)
    uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); return f;
#else
    return 1000000000ull;
#endif
}
static uint64_t cnt_value(void) {
#if defined(__aarch64__)
    uint64_t c; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c)); return c;
#else
    static uint64_t fake; return __atomic_add_fetch(&fake,1000,__ATOMIC_RELAXED);
#endif
}

/* Block the calling cooperative thread for at least `ns` nanoseconds of HLE clock,
 * yielding until the deadline. Capped at 10 s per call so a bogus argument cannot
 * freeze the runtime. Host build: cnt_value() is a counter that advances 1 us per
 * read, so the wait is measured in reads there, not wall time. */
#define ME1_SLEEP_MAX_NS 10000000000ull
static void me1_sleep_ns(uint64_t ns) {
    lift_sync_assert_unlocked();
    if (ns > ME1_SLEEP_MAX_NS) ns = ME1_SLEEP_MAX_NS;
    uint64_t f = cnt_freq();
    /* ns * f overflows above ~2^64 / f; split into whole seconds and the rest */
    uint64_t ticks = (ns / 1000000000u) * f + ((ns % 1000000000u) * f) / 1000000000u;
    uint64_t t0 = cnt_value();
    while (cnt_value() - t0 < ticks) me1_yield();
}

static uint8_t *gmem(uint64_t off) {
    return (uint8_t *)(void *)(guest + off);
}

/* Number of 2-byte wchar_t units between guest offset p and the end of the window: the
 * wcs* shims stop there instead of walking past `guest` on an unterminated string. */
static uint64_t wmax(uint64_t p) {
    return p < GUEST_SIZE ? (GUEST_SIZE - p) / 2 : 0;
}

/* ---- cooperative event queues (P-D44) -------------------------------------------
 * sceKernelCreateEqueue hands out slot handles 0xE000 + i. sceVideoOutAddFlipEvent
 * attaches a flip source to a queue; sceVideoOutSubmitFlip (gnm/gnm_driver.c) calls
 * me1_equeue_signal_flip() after publishing the frame, which marks every queue with a
 * flip event for that VideoOut handle as pending. sceKernelWaitEqueue consumes the
 * pending flag (one SceKernelEvent) or yields until its timeout. */
#define EQ_SLOTS 8
#define EQ_BASE 0xE000ull
#define EQ_NONE 0xE0FFull
static struct {
    uint8_t used, flip_reg;
    volatile uint32_t pending;   /* flips since the last delivery */
    int32_t vo_handle;
    uint64_t udata, flip_arg;
} eq_tab[EQ_SLOTS];
static uint32_t eq_deliveries;
uint32_t me1_vo_flip_rate;   /* last sceVideoOutSetFlipRate value (0=60Hz) */

static int eq_slot(uint64_t h) {
    if (h < EQ_BASE || h >= EQ_BASE + EQ_SLOTS) return -1;
    int i = (int)(h - EQ_BASE);
    return eq_tab[i].used ? i : -1;
}

/* Mark the queue `eq` as having a pending event. */
static void equeue_signal_locked(uint64_t eq) {
    int i = eq_slot(eq);
    if (i >= 0) eq_tab[i].pending++;
}

/* A flip was submitted on VideoOut `handle` (flip_arg as passed to SubmitFlip). */
static void equeue_signal_flip_locked(int32_t handle, uint64_t flip_arg) {
    for (int i = 0; i < EQ_SLOTS; i++)
        if (eq_tab[i].used && eq_tab[i].flip_reg && eq_tab[i].vo_handle == handle) {
            eq_tab[i].flip_arg = flip_arg;
            equeue_signal_locked(EQ_BASE + (uint64_t)i);
        }
}

/* ---- virtual pad mailbox (P-D39) ------------------------------------------------
 * The bare runtime has no physical controller, so scePadRead/ReadState used to report a
 * permanently neutral pad. The button mask below lives at a fixed guest offset (in the
 * runtime's scratch area, outside the image, heap, direct arena and thread stacks) so a
 * debugger, a test harness or a future input driver can write it and simulate menu
 * presses. The host-side setters touch the same storage.
 * Values are ScePadButtonDataOffset bits, as stored in ScePadData.buttons. */
#define PAD_MAILBOX_OFF (LIBC_TABLES_OFF + 0x3000)
#define PAD_BUTTON_L3       0x00000002u
#define PAD_BUTTON_R3       0x00000004u
#define PAD_BUTTON_OPTIONS  0x00000008u
#define PAD_BUTTON_UP       0x00000010u
#define PAD_BUTTON_RIGHT    0x00000020u
#define PAD_BUTTON_DOWN     0x00000040u
#define PAD_BUTTON_LEFT     0x00000080u
#define PAD_BUTTON_L2       0x00000100u
#define PAD_BUTTON_R2       0x00000200u
#define PAD_BUTTON_L1       0x00000400u
#define PAD_BUTTON_R1       0x00000800u
#define PAD_BUTTON_TRIANGLE 0x00001000u
#define PAD_BUTTON_CIRCLE   0x00002000u
#define PAD_BUTTON_CROSS    0x00004000u
#define PAD_BUTTON_SQUARE   0x00008000u

static uint32_t pad_buttons(void) {
    if (!gok(PAD_MAILBOX_OFF, 4)) return 0;
    return *(const uint32_t *)(const void *)(guest + PAD_MAILBOX_OFF);
}

/* Log injected mask changes so a host-side writer (tools/send_pad_input.py over the
 * QEMU gdbstub) can be observed in out/run.txt without flooding the UART. */
static uint32_t pad_last_logged;

static uint32_t pad_buttons_logged(void) {
    uint32_t b = pad_buttons();
    if (b != pad_last_logged) {
        pad_last_logged = b;
        me1_log("[pad] buttons=", b);
    }
    return b;
}

void me1_pad_set_buttons(uint32_t mask) {
    if (gok(PAD_MAILBOX_OFF, 4)) *(uint32_t *)(void *)(guest + PAD_MAILBOX_OFF) = mask;
}

uint32_t me1_pad_get_buttons(void) {
    return pad_buttons();
}

/* ---- sceAudioOut ports (P-D39) --------------------------------------------------
 * There is no audio device in the bare runtime; these calls only need to succeed with
 * plausible values. Each open port remembers its parameters so Output can report the
 * requested sample count as consumed (a positive value, never an error). */
#define AUDIO_MAX_PORTS 16
#define AUDIO_PORT_BASE 0x10000ull
typedef struct {
    int used;
    int type, index;
    uint32_t len, freq, param;
} audio_port;
static audio_port audio_ports[AUDIO_MAX_PORTS];

static audio_port *audio_port_find(uint64_t handle) {
    if (handle < AUDIO_PORT_BASE || handle >= AUDIO_PORT_BASE + AUDIO_MAX_PORTS) return 0;
    audio_port *p = &audio_ports[handle - AUDIO_PORT_BASE];
    return p->used ? p : 0;
}

/* ---- sceSaveData / save-data dialog (P-D39) --------------------------------------
 * The bare runtime has no writable save storage and no interactive dialog. Returning
 * "success" with untouched output structures made UE3 parse garbage mount points and
 * left its `while (DialogUpdateStatus() != FINISHED)` loops spinning. These stubs report
 * a clean "no previous saves" state and auto-cancel the dialog, so the main-menu load
 * path finishes without waiting for I/O or user input. Error values follow the PS4
 * SaveData API (0x809f...., same convention as the reference headers). */
#define SCE_SAVE_DATA_ERROR_PARAMETER     0x809f0000u
#define SCE_SAVE_DATA_ERROR_NOT_FOUND     0x809f0008u
#define SCE_SAVE_DATA_ERROR_NO_SPACE_FS   0x809f0012u
#define SCE_COMMON_DIALOG_STATUS_NONE       0
#define SCE_COMMON_DIALOG_STATUS_INITIALIZED 1
#define SCE_COMMON_DIALOG_STATUS_RUNNING    2
#define SCE_COMMON_DIALOG_STATUS_FINISHED   3
#define SCE_COMMON_DIALOG_RESULT_USER_CANCELED 1
static int sd_dialog_status = SCE_COMMON_DIALOG_STATUS_NONE;
static int msg_dialog_status = SCE_COMMON_DIALOG_STATUS_NONE;   /* sceMsgDialog*, same state machine */
static int msg_dialog_mode = 1;                                  /* OrbisMsgDialogMode of the last Open */
static int sd_mount_created;                                     /* a save was "created" this run: later mounts succeed */
static int sd_dialog_mode = 1;   /* ORBIS_SAVE_DATA_DIALOG_MODE_LIST */

/* ---- network / PSN offline state (P-D39) -------------------------------------------
 * The bare runtime has no NIC and no PSN session. NetCtl always reports DISCONNECTED,
 * socket calls fail fast with ENETDOWN (so UE3 takes its offline path instead of opening
 * blocking sockets) and NP account calls return SIGNED_OUT. The errno cell lives in the
 * runtime scratch area and backs sceNetErrnoLoc(). */
#define SCE_NET_ERRNO_OFF       (LIBC_TABLES_OFF + 0x3100)
#define LIBC_ERRNO_OFF          (LIBC_TABLES_OFF + 0x3140)   /* int errno cell returned by __error() (P-AUDIT) */
#define SCE_NET_EINVAL          22
#define SCE_NET_EFAULT          14
#define SCE_NET_ENOSPC          28
#define SCE_NET_EAFNOSUPPORT    47
#define SCE_NET_ENETDOWN        50
#define SCE_NET_ENETUNREACH     51
#define SCE_NET_CTL_STATE_DISCONNECTED 0
#define SCE_NET_CTL_ERROR_INVALID_ADDR 0x80412107u
#define SCE_NP_ERROR_INVALID_ARGUMENT  0x80550003u
#define SCE_NP_ERROR_SIGNED_OUT        0x80550006u

/* ---- system services (P-D39) ----------------------------------------------------- */
#define SCE_SYSTEM_SERVICE_ERROR_PARAMETER 0x80a10003u
#define SCE_SYSTEM_SERVICE_ERROR_NO_EVENT  0x80a10004u

static uint64_t net_fail(uint32_t err) {
    if (gok(SCE_NET_ERRNO_OFF, 4)) *(uint32_t *)(void *)(guest + SCE_NET_ERRNO_OFF) = err;
    return (uint64_t)-1;
}

static uint64_t evf_bits[64];
static int evf_used[64];
static uint64_t evf_generation[64],evf_epoch;
#define EVF_MAX_YIELDS 500u   /* cap for sceKernelWaitEventFlag, P-D45 */
static uint32_t rand_state = 1;

/* ---- mutex / condvar objects (P-D36) ------------------------------------------ */
#define SYNC_MAX 8192
#define SYNC_TAG 0x5359000000000000ull     /* "SY" in the top bytes: never a guest pointer */
#define SYNC_FREE (-100)
static int sync_used[SYNC_MAX], sync_owner[SYNC_MAX], sync_count[SYNC_MAX];
static int sync_next;
static uint64_t sync_generation[SYNC_MAX],sync_epoch;
static int sync_alloc(int is_cond) {
    (void)is_cond;
    for (int k = 0; k < SYNC_MAX; k++) {
        int h = (sync_next + k) % SYNC_MAX;
        if (h == 0 || sync_used[h]) continue;
        sync_used[h] = 1;
        sync_generation[h]=++sync_epoch;
        sync_owner[h] = SYNC_FREE;
        sync_count[h] = 0;
        sync_next = h + 1;
        return h;
    }
    return -1;
}
/* handle stored in the guest word; 0 (static initializer) or junk creates one on demand */
static int sync_handle(uint64_t *slot, int is_cond, int create) {
    uint64_t v = *slot;
    if ((v & 0xffff000000000000ull) == SYNC_TAG) {
        int h = (int)(v & 0xffffu);
        if (h > 0 && h < SYNC_MAX && sync_used[h]) return h;
    }
    if (!create) return -1;
    int h = sync_alloc(is_cond);
    if (h > 0) *slot = SYNC_TAG | (uint64_t)h;
    return h;
}

/* Stable wake domains survive guest handle deletion/reuse; generations validate wakeups. */
static LiftCond sync_changed,evf_changed;
static int sync_cond_ready,evf_cond_ready;
static void sync_notify(void) { if(sync_cond_ready)lift_cond_broadcast(&sync_changed); }
static void evf_notify(void) { if(evf_cond_ready)lift_cond_broadcast(&evf_changed); }
static uint64_t native_until(uint64_t ns) {
 uint64_t now=lift_wait_clock_ns(0);return ns>UINT64_MAX-now?UINT64_MAX:now+ns;
}
static uint64_t native_left(uint64_t until) {
 uint64_t now=lift_wait_clock_ns(0);return until==UINT64_MAX?UINT64_MAX:until>now?until-now:0;
}
/* Sce timed pthread calls use relative microseconds; POSIX calls use absolute realtime timespecs. */
static uint64_t native_timeout_ns(int posix,uint64_t value,int *bad) {
 if(!posix)return value>UINT64_MAX/1000?UINT64_MAX:value*1000;
 if(!gok(value,16)){*bad=1;return 0;}
 int64_t sec,nsec;__builtin_memcpy(&sec,guest+value,8);__builtin_memcpy(&nsec,guest+value+8,8);
 if(sec<0 || nsec<0 || nsec>=1000000000){*bad=1;return 0;}
 uint64_t whole=(uint64_t)sec>UINT64_MAX/1000000000?UINT64_MAX:(uint64_t)sec*1000000000ull;
 uint64_t until=(uint64_t)nsec>UINT64_MAX-whole?UINT64_MAX:whole+(uint64_t)nsec;
 /* Match the guest clock_gettime(CLOCK_REALTIME) epoch, not host wall time. */
 uint64_t counter=cnt_value(),freq=cnt_freq();if(!freq)freq=1;
 uint64_t now=(1767225600ull+counter/freq)*1000000000ull+(counter%freq)*1000000000ull/freq;
 return until>now?until-now:0;
}

/* ---- wide printf for the guest (P-D35) -------------------------------------------
 * The engine builds file names and object paths with vsnwprintf_s; the stub that wrote
 * L"" made it ask Fios for "/app0/" + "" (observed). wchar_t is 2 bytes on this target
 * (the literal pool holds L"" followed by L"Engine" as UTF-16). Arguments come either
 * from a System V va_list (guest pointer to {u32 gp_offset, u32 fp_offset,
 * u64 overflow_arg_area, u64 reg_save_area}) or, for the variadic forms, from the
 * registers the shim captured plus the guest stack. */
typedef struct {
    int is_va;
    uint64_t va;                 /* guest address of the va_list struct */
    const uint64_t *regs;        /* variadic form: remaining integer registers */
    int nregs, ireg;
    uint64_t stack;              /* variadic form: guest address of the first stack arg */
} wpf_args;

static uint64_t wpf_gp(wpf_args *ap) {
    if (ap->is_va) {
        if (!gok(ap->va, 24)) return 0;
        uint32_t *gpo = (uint32_t *)(void *)(guest + ap->va);
        uint64_t *ovf = (uint64_t *)(void *)(guest + ap->va + 8);
        uint64_t rsa = *(uint64_t *)(void *)(guest + ap->va + 16);
        uint64_t v = 0;
        if (*gpo < 48) {
            if (gok(rsa + *gpo, 8)) v = *(uint64_t *)(void *)(guest + rsa + *gpo);
            *gpo += 8;
        } else {
            if (gok(*ovf, 8)) v = *(uint64_t *)(void *)(guest + *ovf);
            *ovf += 8;
        }
        return v;
    }
    if (ap->ireg < ap->nregs) return ap->regs[ap->ireg++];
    uint64_t v = gok(ap->stack, 8) ? *(uint64_t *)(void *)(guest + ap->stack) : 0;
    ap->stack += 8;
    return v;
}
static double wpf_fp(wpf_args *ap) {
    uint64_t bits = 0;
    if (ap->is_va) {
        if (!gok(ap->va, 24)) return 0;
        uint32_t *fpo = (uint32_t *)(void *)(guest + ap->va + 4);
        uint64_t *ovf = (uint64_t *)(void *)(guest + ap->va + 8);
        uint64_t rsa = *(uint64_t *)(void *)(guest + ap->va + 16);
        if (*fpo < 176) {
            if (gok(rsa + *fpo, 8)) bits = *(uint64_t *)(void *)(guest + rsa + *fpo);
            *fpo += 16;
        } else {
            if (gok(*ovf, 8)) bits = *(uint64_t *)(void *)(guest + *ovf);
            *ovf += 8;
        }
    } else {
        /* XMM registers are not captured by the shim trampoline; read as 0 and say so. */
        bits = 0;
    }
    double d;
    uint8_t *s = (uint8_t *)&bits, *t = (uint8_t *)&d;
    for (int i = 0; i < 8; i++) t[i] = s[i];
    return d;
}

typedef struct { uint8_t *out; uint64_t cap, len; int osz; } wpf_buf;
static void wpf_put(wpf_buf *b, uint32_t c) {
    if (b->len + 1 < b->cap) {
        if (b->osz == 2) ((uint16_t *)(void *)b->out)[b->len] = (uint16_t)c;
        else b->out[b->len] = (uint8_t)(c > 0xff ? '?' : c);
    }
    b->len++;
}
static void wpf_pad(wpf_buf *b, int n, uint32_t c) { while (n-- > 0) wpf_put(b, c); }

static int wpf_utoa(uint64_t v, unsigned base, int upper, char *tmp) {
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int n = 0;
    do { tmp[n++] = dg[v % base]; v /= base; } while (v);
    return n;   /* digits are reversed in tmp */
}

static void wpf_number(wpf_buf *b, uint64_t mag, int neg, unsigned base, int upper,
                       int width, int prec, int left, int zero, int plus, int space,
                       const char *prefix) {
    char tmp[32];
    int nd = (prec == 0 && mag == 0) ? 0 : wpf_utoa(mag, base, upper, tmp);
    int zeros = prec > nd ? prec - nd : 0;
    int sign = neg || plus || space;
    int npre = 0;
    while (prefix && prefix[npre]) npre++;
    int total = sign + npre + zeros + nd;
    if (!left && !(zero && prec < 0)) wpf_pad(b, width - total, ' ');
    if (sign) wpf_put(b, neg ? '-' : (plus ? '+' : ' '));
    for (int i = 0; i < npre; i++) wpf_put(b, (uint8_t)prefix[i]);
    if (!left && zero && prec < 0) wpf_pad(b, width - total, '0');
    wpf_pad(b, zeros, '0');
    while (nd) wpf_put(b, (uint8_t)tmp[--nd]);
    if (left) wpf_pad(b, width - total, ' ');
}

static void wpf_float(wpf_buf *b, double d, int width, int prec, int left, int zero,
                      int plus, int space) {
    char tmp[64];
    int n = 0, neg = 0;
    if (prec < 0) prec = 6;
    if (prec > 17) prec = 17;
    if (d != d) { const char *s = "nan"; while (*s) tmp[n++] = *s++; goto emit; }
    if (d < 0) { neg = 1; d = -d; }
    if (d > 1.8e19) { const char *s = "inf"; while (*s) tmp[n++] = *s++; goto emit; }
    {
        double r = 0.5;
        for (int i = 0; i < prec; i++) r /= 10.0;
        d += r;
        uint64_t ip = (uint64_t)d;
        double fp = d - (double)ip;
        char it[24];
        int ni = wpf_utoa(ip, 10, 0, it);
        while (ni) tmp[n++] = it[--ni];
        if (prec > 0) {
            tmp[n++] = '.';
            for (int i = 0; i < prec; i++) {
                fp *= 10.0;
                int dg = (int)fp;
                if (dg > 9) dg = 9;
                tmp[n++] = (char)('0' + dg);
                fp -= dg;
            }
        }
    }
emit:;
    int sign = neg || plus || space;
    int total = sign + n;
    if (!left && !zero) wpf_pad(b, width - total, ' ');
    if (sign) wpf_put(b, neg ? '-' : (plus ? '+' : ' '));
    if (!left && zero) wpf_pad(b, width - total, '0');
    for (int i = 0; i < n; i++) wpf_put(b, (uint8_t)tmp[i]);
    if (left) wpf_pad(b, width - total, ' ');
}

/* %s argument: UE3 passes TCHAR (wide) strings to %s; a few call sites pass narrow
 * strings. Decide per argument: ASCII stored as UTF-16 has a zero high byte. */
static void wpf_string(wpf_buf *b, uint64_t p, int force, int width, int prec, int left) {
    uint64_t n = 0;
    int wide;
    if (!p || !gok(p, 2)) { p = 0; }
    if (force) wide = force > 0;
    else wide = p && guest[p] != 0 && guest[p + 1] == 0;
    if (p) {
        if (wide) { while (gok(p + n * 2, 2) && *(uint16_t *)(void *)(guest + p + n * 2) && n < 65536) n++; }
        else { while (gok(p + n, 1) && guest[p + n] && n < 65536) n++; }
    } else {
        n = 6;   /* "(null)" */
    }
    if (prec >= 0 && (uint64_t)prec < n) n = (uint64_t)prec;
    if (!left) wpf_pad(b, width - (int)n, ' ');
    for (uint64_t i = 0; i < n; i++) {
        uint32_t c = !p ? (uint8_t)"(null)"[i]
                   : wide ? *(uint16_t *)(void *)(guest + p + i * 2) : guest[p + i];
        wpf_put(b, c);
    }
    if (left) wpf_pad(b, width - (int)n, ' ');
}

/* Returns the number of characters the full output needs (excluding the terminator);
 * writes at most cap-1 of them plus a terminator when cap > 0. isz/osz: bytes per
 * character of the format and of the output (1 = char, 2 = 16-bit wchar_t). */
static uint64_t wpf_format_x(uint64_t dst, uint64_t cap, uint64_t fmt, wpf_args *ap, int isz, int osz) {
    wpf_buf b;
    b.osz = osz;
    b.out = (dst && cap && gok(dst, cap * (uint64_t)osz)) ? gmem(dst) : 0;
    b.cap = b.out ? cap : 0;
    b.len = 0;
#define FCH(k) (isz == 2 ? (uint32_t)*(uint16_t *)(void *)(guest + fmt + (k) * 2) : (uint32_t)guest[fmt + (k)])
    if (!gok(fmt, (uint64_t)isz)) { if (b.out) { b.out[0] = 0; if (osz == 2) b.out[1] = 0; } return 0; }
    for (uint64_t i = 0; gok(fmt + i * (uint64_t)isz, (uint64_t)isz); i++) {
        uint32_t c = FCH(i);
        if (!c) break;
        if (c != '%') { wpf_put(&b, c); continue; }
#define WNEXT() (gok(fmt + (i + 1) * (uint64_t)isz, (uint64_t)isz) ? (++i, FCH(i)) : 0u)
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0, width = 0, prec = -1, lng = 0, shrt = 0;
        c = WNEXT();
        for (;; c = WNEXT()) {
            if (c == '-') left = 1; else if (c == '0') zero = 1; else if (c == '+') plus = 1;
            else if (c == ' ') space = 1; else if (c == '#') alt = 1; else break;
        }
        if (c == '*') { int64_t w = (int32_t)wpf_gp(ap); if (w < 0) { left = 1; w = -w; } width = (int)w; c = WNEXT(); }
        else while (c >= '0' && c <= '9') { width = width * 10 + (int)(c - '0'); c = WNEXT(); }
        if (c == '.') {
            c = WNEXT(); prec = 0;
            if (c == '*') { int64_t p = (int32_t)wpf_gp(ap); prec = p < 0 ? -1 : (int)p; c = WNEXT(); }
            else while (c >= '0' && c <= '9') { prec = prec * 10 + (int)(c - '0'); c = WNEXT(); }
        }
        for (;; c = WNEXT()) {
            if (c == 'l') lng++; else if (c == 'h') shrt++;
            else if (c == 'z' || c == 'j' || c == 't' || c == 'q') lng = 2;
            else if (c == 'L') lng = 2;
            else if (c == 'I') {   /* MS %I64 / %I32 */
                uint32_t c1 = WNEXT(), c2 = WNEXT();
                lng = (c1 == '6' && c2 == '4') ? 2 : 0;
            } else break;
        }
        switch (c) {
        case 'd': case 'i': {
            uint64_t v = wpf_gp(ap);
            int64_t s = lng >= 1 ? (int64_t)v : shrt == 1 ? (int16_t)v : shrt >= 2 ? (int8_t)v : (int32_t)v;
            uint64_t mag = s < 0 ? (uint64_t)0 - (uint64_t)s : (uint64_t)s;
            wpf_number(&b, mag, s < 0, 10, 0, width, prec, left, zero, plus, space, 0);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            uint64_t v = wpf_gp(ap);
            if (lng == 0) v = shrt == 1 ? (uint16_t)v : shrt >= 2 ? (uint8_t)v : (uint32_t)v;
            unsigned base = c == 'o' ? 8 : c == 'u' ? 10 : 16;
            const char *pre = (alt && v && base == 16) ? (c == 'X' ? "0X" : "0x") : (alt && base == 8 ? "0" : 0);
            wpf_number(&b, v, 0, base, c == 'X', width, prec, left, zero, 0, 0, pre);
            break;
        }
        case 'p':
            wpf_number(&b, wpf_gp(ap), 0, 16, 0, width, prec < 0 ? 16 : prec, left, 0, 0, 0, "0x");
            break;
        case 'c': case 'C':
            if (!left) wpf_pad(&b, width - 1, ' ');
            wpf_put(&b, (uint32_t)(wpf_gp(ap) & 0xffff));
            if (left) wpf_pad(&b, width - 1, ' ');
            break;
        case 's': case 'S':
            /* wide printf: UE3 passes TCHAR strings to %s (autodetect); narrow printf: %s is char* */
            wpf_string(&b, wpf_gp(ap), lng ? 1 : shrt ? -1 : (isz == 1 ? -1 : 0), width, prec, left);
            break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            wpf_float(&b, wpf_fp(ap), width, prec, left, zero, plus, space);
            break;
        case 'n': (void)wpf_gp(ap); break;
        case '%': wpf_put(&b, '%'); break;
        case 0: i--; break;
        default: wpf_put(&b, '%'); wpf_put(&b, c); break;
        }
#undef WNEXT
    }
    if (b.out) {
        uint64_t z = b.len < b.cap ? b.len : b.cap - 1;
        if (osz == 2) ((uint16_t *)(void *)b.out)[z] = 0; else b.out[z] = 0;
    }
#undef FCH
    return b.len;
}
static uint64_t wpf_format(uint64_t dst, uint64_t cap, uint64_t fmt, wpf_args *ap) {
    return wpf_format_x(dst, cap, fmt, ap, 2, 2);
}

/* Debug: the first N wide formats and their output, narrowed to ASCII. */
static unsigned wpf_traced;
static void wpf_put_w(uint64_t w) {
    char tmp[200];
    unsigned n = 0;
    for (uint64_t i = 0; n < sizeof tmp - 1 && gok(w + i * 2, 2); i++) {
        uint16_t c = *(uint16_t *)(void *)(guest + w + i * 2);
        if (!c) break;
        if (c >= 32 && c < 127) { tmp[n++] = (char)c; continue; }
        if (n + 6 >= sizeof tmp - 1) break;
        tmp[n++] = 0x5c; tmp[n++] = 'u';
        for (int sh = 12; sh >= 0; sh -= 4) tmp[n++] = "0123456789abcdef"[(c >> sh) & 15];
    }
    tmp[n] = 0;
    me1_puts(tmp);
}
static int wpf_has(uint64_t w, const char *k) {   /* ASCII substring in a guest UTF-16 string */
    for (uint64_t i = 0; i < 400 && gok(w + i * 2, 2); i++) {
        if (!*(uint16_t *)(void *)(guest + w + i * 2)) return 0;
        uint64_t j = 0;
        while (k[j] && gok(w + (i + j) * 2, 2) && *(uint16_t *)(void *)(guest + w + (i + j) * 2) == (uint8_t)k[j]) j++;
        if (!k[j]) return 1;
    }
    return 0;
}
static void wpf_trace(const char *fn, uint64_t fmt, uint64_t out) {
#if defined(__SWITCH__) && defined(LIFT_GFX)
    extern int lift_diag_enabled(void);
    if (!lift_diag_enabled()) return;
#endif
    static unsigned keyed;
    int key = wpf_has(out, "Shader") || wpf_has(out, "rror") || wpf_has(out, "ail") ||
              wpf_has(out, "arn") || wpf_has(out, "ssert") || wpf_has(out, "issing");
    if (key && keyed < 400) keyed++;
    else if (wpf_traced >= 80) return;
    else wpf_traced++;
    me1_puts("[wpf] ");
    me1_puts(fn);
    me1_puts(" fmt=\"");
    wpf_put_w(fmt);
    me1_puts("\" out=\"");
    wpf_put_w(out);
    me1_puts("\"\n");
}

/* ---- host files through Arm semihosting (P-D35) ----------------------------------
 * Development path for QEMU (-semihosting-config enable=on,target=native): the runtime
 * reads the game's files straight from the dump instead of a virtio-blk driver. On the
 * console the same four calls map onto the real file system (libkaihen/fsldr).
 * /app0/<p> -> ME1_HOST_ROOT/<p>, backslashes turned into slashes. */
#ifndef ME1_HOST_ROOT
#define ME1_HOST_ROOT "V:/masseffect/UP0006-CUSA19500_00-METR000000000000-A0100-V0100/ME1/"
#endif
static int64_t sh_call(uint64_t op, uint64_t *block) {
#if defined(__aarch64__)
    register uint64_t x0 __asm__("x0") = op;
    register uint64_t x1 __asm__("x1") = (uint64_t)block;
    __asm__ volatile("hlt #0xf000" : "+r"(x0) : "r"(x1) : "memory");
    return (int64_t)x0;
#else
    (void)op; (void)block;
    return -1;
#endif
}

/* ---- condvar debug log (P-D46) ---------------------------------------------------
 * Off by default. ME1_CONDLOG=1 in the host environment makes scripts/run-runtime.ps1
 * forward it on the semihosting command line (the bare-metal guest cannot read the host
 * environment); any value other than empty/0 turns it on. One line per CondWait/
 * CondTimedwait (entry and wake) and CondSignal/Broadcast with the condvar's guest
 * address, the calling cooperative thread and the running totals. Capped at
 * COND_LOG_MAX lines so a hot loop cannot flood the UART. */
#define COND_LOG_MAX 20000u
static int cond_log_state = -1;          /* -1 = not read yet, 0 = off, 1 = on */
static uint64_t cond_waits, cond_wakes, cond_timeouts, cond_signals;
static unsigned cond_log_lines;

static int cond_log_on(void) {
    if (cond_log_state >= 0) return cond_log_state;
    cond_log_state = 0;
    char cmd[512];
    static const char key[] = "ME1_CONDLOG=";
    uint64_t cb[2] = {(uint64_t)(uintptr_t)cmd, sizeof cmd - 1};
    if (sh_call(0x15, cb) != 0) return 0;                 /* SYS_GET_CMDLINE */
    uint64_t n = cb[1] < sizeof cmd ? cb[1] : sizeof cmd - 1;
    cmd[n] = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (i && cmd[i - 1] != ' ') continue;
        uint64_t j = 0;
        while (key[j] && cmd[i + j] == key[j]) j++;
        if (key[j]) continue;
        char v = cmd[i + j];
        cond_log_state = v && v != ' ' && !(v == '0' && (!cmd[i + j + 1] || cmd[i + j + 1] == ' '));
        break;
    }
    if (cond_log_state) me1_puts("[cond] debug log on (ME1_CONDLOG)\n");
    return cond_log_state;
}

static void cond_put_hex(uint64_t v) {
    char b[19]; int k = 18; b[k] = 0;
    do { b[--k] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v && k > 2);
    b[--k] = 'x'; b[--k] = '0';
    me1_puts(b + k);
}
static void cond_put_dec(uint64_t v) {
    char b[21]; int k = 20; b[k] = 0;
    do { b[--k] = (char)('0' + v % 10); v /= 10; } while (v && k);
    me1_puts(b + k);
}

/* what: "wait", "timedwait", "wake", "timeout", "signal", "broadcast" */
static void cond_log(const char *what, uint64_t cv, int thr, uint64_t extra) {
    if (!cond_log_on()) return;
    if (cond_log_lines >= COND_LOG_MAX) {
        if (cond_log_lines++ == COND_LOG_MAX) me1_puts("[cond] log line cap reached\n");
        return;
    }
    cond_log_lines++;
    me1_puts("[cond] "); me1_puts(what);
    me1_puts(" cv="); cond_put_hex(cv);
    me1_puts(" thr=");
    if (thr < 0) me1_puts("main"); else cond_put_dec((uint64_t)thr);
    me1_puts(" waits="); cond_put_dec(cond_waits);
    me1_puts(" wakes="); cond_put_dec(cond_wakes);
    me1_puts(" timeouts="); cond_put_dec(cond_timeouts);
    me1_puts(" signals="); cond_put_dec(cond_signals);
    if (extra != ~0ull) { me1_puts(" mutex="); cond_put_hex(extra); }
    me1_puts("\n");
}

/* Host path into the caller's buffer: a shared static buffer could be overwritten by
 * another cooperative thread that opens a file while this one is still using it. */
#define SH_PATH_MAX 1024
static const char *sh_hostpath(const char *p, char *buf, uint64_t cap) {
    const char *root = ME1_HOST_ROOT;
    uint64_t n = 0;
    while (*root && n < cap - 1) buf[n++] = *root++;
    if (p[0] == '/' && p[1] == 'a' && p[2] == 'p' && p[3] == 'p' && p[4] == '0') p += 5;
    while (*p == '/' || *p == 0x5c) p++;
    for (; *p && n < cap - 1; p++) buf[n++] = (*p == 0x5c) ? '/' : *p;
    buf[n] = 0;
    return buf;
}
/* returns a host handle >= 0 or -1 */
static int64_t sh_open(const char *guest_path) {
    char pathbuf[SH_PATH_MAX];
    const char *hp = sh_hostpath(guest_path, pathbuf, sizeof pathbuf);
    uint64_t len = 0;
    while (hp[len]) len++;
    uint64_t blk[3] = { (uint64_t)hp, 1 /* "rb" */, len };
    return sh_call(0x01, blk);
}
static int64_t sh_flen(int64_t fd) { uint64_t blk[1] = { (uint64_t)fd }; return sh_call(0x0c, blk); }
static void sh_close(int64_t fd) { uint64_t blk[1] = { (uint64_t)fd }; sh_call(0x02, blk); }
static int sh_seek(int64_t fd, uint64_t pos) { uint64_t blk[2] = { (uint64_t)fd, pos }; return (int)sh_call(0x0a, blk); }
/* returns bytes read */
static uint64_t sh_read(int64_t fd, uint8_t *dst, uint64_t len) {
    uint64_t blk[3] = { (uint64_t)fd, (uint64_t)dst, len };
    int64_t left = sh_call(0x06, blk);
    if (left < 0 || (uint64_t)left > len) return 0;
    return len - (uint64_t)left;
}

/* ---- Fios2 files: in-memory table first, then the host through semihosting (P-D35) */
typedef struct { const char *name; const uint8_t *data; uint64_t size; } fios_file;
typedef struct { int used, file; int64_t shfd; uint64_t pos, size; char tail[48]; } fios_handle;
static int64_t fl_file_size(const char *path);
static int fl_is_dir(const char *path);
static fios_file fios_files[4];
static int fios_nfiles;
static fios_handle fios_handles[64];
#define FIOS_MAXH 64
#define FIOS_MAX_OPS 256
/* FIOS directory tracing ([fiosd] lines, per-handle read counts): off by default.
 * Build with -DFIOS_TRACE=1 to enable. */
#ifndef FIOS_TRACE
#define FIOS_TRACE 0
#endif
/* Suppress temporary [fiosdir] instrumentation: its helper fsynced each field. */
#define fios_open_diag(stage, value) ((void)0)
/* FIOS is called from guest workers. Protect the shared handle table even when the
 * platform scheduler preempts between two HLE calls. */
/* Entire FIOS activation owns fios_lock, including helper table access. */

static uint64_t fios_path_error;
static uint64_t fios_path_length;

static void fios_init_table(void) {
    if (fios_nfiles) { return; }
    fios_files[0].name = "OrbisTOC.bin";  /* matched as a path suffix */
    fios_files[0].data = toc_blob_start;
#if defined(ME1_FIOS_TEST)
    fios_files[0].size = 7;
#else
    fios_files[0].size = (uint64_t)(toc_blob_end - toc_blob_start);
#endif
    fios_nfiles = 1;
}
static const char *fios_path(uint64_t off) {
    fios_path_error = 0;
    fios_path_length = 0;
    if (!off || off >= GUEST_SIZE) { fios_path_error = 0xffffffff80820006ull; fios_open_diag("fios_path error", fios_path_error); return 0; }
    uint64_t limit = GUEST_SIZE - off;
    if (limit > 1024) limit = 1024;
    for (uint64_t i = 0; i < limit; i++) {
        if (!gok(off + i, 1)) { fios_path_error = 0xffffffff80820006ull; fios_open_diag("fios_path error", fios_path_error); return 0; }
        if (!guest[off + i]) { fios_path_length = i; fios_open_diag("fios_path length", i); return (const char *)(void *)(guest + off); }
    }
    fios_path_error = limit == GUEST_SIZE - off ? 0xffffffff80820006ull : 0xffffffff80820018ull;
    fios_open_diag("fios_path error", fios_path_error);
    return 0;
}
static int fios_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int fios_suffix(const char *p, const char *suf) {
    if (!p) return 0;
    uint64_t lp = 0, ls = 0;
    while (lp < 1024 && p[lp]) lp++;
    while (suf[ls]) ls++;
    if (ls > lp) return 0;
    for (uint64_t i = 0; i < ls; i++)
        if (fios_lower(p[lp - ls + i]) != fios_lower(suf[i])) return 0;
    return lp == ls || p[lp - ls - 1] == '/' || p[lp - ls - 1] == 0x5c;
}
static int fios_find(const char *p) {
    if (!p) return -1;
    fios_init_table();
    for (int i = 0; i < fios_nfiles; i++)
        if (fios_suffix(p, fios_files[i].name)) { fios_open_diag("fios_find", (uint64_t)i); return i; }
    fios_open_diag("fios_find", ~0ull);
    return -1;
}
/* size of a file (table or host), or -1 */
static int64_t fios_size_of(const char *p) {
    int f = fios_find(p);
    if (f >= 0) return (int64_t)fios_files[f].size;
    int64_t z = fl_file_size(p);
    if (z >= 0) return z;
    int64_t fd = sh_open(p);
    if (fd < 0) return -1;
    int64_t n = sh_flen(fd);
    sh_close(fd);
    return n;
}
static int fios_is_dir(const char *p) { return fl_is_dir(p); }
static int fios_open_path(const char *p) {
    if (!p) return -1;
    int f = fios_find(p);
    fios_open_diag("fios_find result", (uint64_t)(int64_t)f);
    int64_t fd = -1, size;
    if (f >= 0) size = (int64_t)fios_files[f].size;
    else {
        fd = sh_open(p);
        fios_open_diag("sh_open", (uint64_t)fd);
        if (fd < 0) return -1;
        size = sh_flen(fd);
        fios_open_diag("sh_flen", (uint64_t)size);
        if (size < 0) { sh_close(fd); return -1; }
    }
    for (int h = 1; h < FIOS_MAXH; h++)
        if (!fios_handles[h].used) {
            fios_handles[h].used = 1;
            fios_handles[h].file = f;
            fios_handles[h].shfd = fd;
            fios_handles[h].pos = 0;
            fios_handles[h].size = (uint64_t)size;
            {   /* last 47 characters of the path, for the read trace */
                uint64_t n = 0;
                while (p[n] && n < 1024) n++;
                uint64_t st = n > 47 ? n - 47 : 0, k = 0;
                for (; st + k < n; k++) fios_handles[h].tail[k] = p[st + k];
                fios_handles[h].tail[k] = 0;
            }
                    fios_open_diag("handle reserved", (uint64_t)h);
            return h;
        }
    if (fd >= 0) sh_close(fd);
    return -2;
}
static int fios_handle_ok(int h) { return h > 0 && h < FIOS_MAXH && fios_handles[h].used; }
static uint64_t fios_hread(int h, uint64_t pos, uint64_t buf, uint64_t len) {
    fios_handle *fh = &fios_handles[h];
    if (pos >= fh->size || !len) return 0;
    if (len > fh->size - pos) len = fh->size - pos;
    if (!gok(buf, len)) return 0;
    uint8_t *dst = (uint8_t *)(void *)(guest + buf);
    if (fh->file >= 0) {
        const uint8_t *src = fios_files[fh->file].data + pos;
        for (uint64_t i = 0; i < len; i++) dst[i] = src[i];
        return len;
    }
    if (sh_seek(fh->shfd, pos) != 0) return 0;
    return sh_read(fh->shfd, dst, len);
}
static void fios_hclose(int h) {
    if (!fios_handle_ok(h)) { return; }
    int64_t fd = fios_handles[h].shfd;
    fios_handles[h].used = 0;
    if (fd >= 0) sh_close(fd);
}
static uint64_t fios_cur_gret;  /* guest return address of the current Fios call */
static uint64_t fios_cur_rsp;
static unsigned fios_read_traced;   /* reset on every open: first reads of each file */

/* P-D47: skip the 15 s legal splash. Coalesced_INT.bin (flat, 555,580 bytes) holds
 * SFXGame.BioSFHandler_Splash.fShowLegalTime as UTF-16LE "15" at file offset 0x77442.
 * When a read covers those 4 bytes, rewrite them in the guest buffer (never on disk) to
 * "01" - not "00", which breaks the splash timer. Only if the bytes are exactly "15";
 * otherwise (wrong offset or transformed file) leave the buffer alone. Logged once. */
#define COALESCED_LEGAL_OFF 0x77442ull
static int coalesced_patch_logged;
static void fios_patch_coalesced(int h, uint64_t pos, uint64_t dst, uint64_t n) {
    if (coalesced_patch_logged || !fios_suffix(fios_handles[h].tail, "Coalesced_INT.bin")) return;
    if (pos > COALESCED_LEGAL_OFF || pos + n < COALESCED_LEGAL_OFF + 4) return;
    uint64_t at = dst + (COALESCED_LEGAL_OFF - pos);
    if (!gok(at, 4)) return;
    uint8_t *b = gmem(at);
    uint32_t seen = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    coalesced_patch_logged = 1;
    if (b[0] == 0x31 && b[1] == 0x00 && b[2] == 0x35 && b[3] == 0x00) {
        b[0] = 0x30; b[2] = 0x31;                       /* "15" -> "01" */
        me1_log("[cfg] fShowLegalTime 15->01 read=", seen);
    } else {
        me1_log("[cfg] fShowLegalTime patch SKIPPED (mismatch) read=", seen);
    }
}
static void fios_log(const char *fn, const char *p, int found) {
    static unsigned repeats;
    static char last[96];
    int same = 1, i = 0;
    for (; i < 95 && p[i]; i++) if (last[i] != p[i]) same = 0;
    if (last[i]) same = 0;
    if (same && ++repeats > 2) return;   /* the engine retries the same path many times */
    if (!same) { repeats = 0; for (i = 0; i < 95 && p[i]; i++) last[i] = p[i]; last[i] = 0; }
    me1_puts("[fios] ");
    me1_puts(fn + 7);            /* drop the "sceFios" prefix */
    me1_puts(found ? " OK   " : " MISS ");
    me1_puts(p);
    me1_log(" gret=", fios_cur_gret);
    if (!found && fios_cur_rsp) {
        /* likely return addresses: qwords above RSP that point into the code segment */
        unsigned shown = 0;
        for (unsigned k = 1; k < 160 && shown < 8; k++) {
            uint64_t at = fios_cur_rsp + k * 8u;
            if (!gok(at, 8)) break;
            uint64_t v = *(uint64_t *)(void *)(guest + at);
            if (v > 0x1000 && v < 0x1cf4000) { me1_log("        ret?", v); shown++; }
        }
    }
}

/* ---- Fios2 directories and async ops over the embedded file index (P-D35) ---------
 * filelist_start: sorted (case-insensitive) "rel/path<TAB>size\n" lines, NUL-terminated.
 * Protocol observed in _fn_0x161e3f0: sceFiosDHOpen(NULL, &dh, path, {NULL, 0}) ->
 * OpWait == 0x80820008 (buffer too small) and OpGetActualCount = bytes needed; the engine
 * allocates that, calls sceFiosDHOpenSync(NULL, &dh, path, {buf, n}), then loops
 * sceFiosDHReadSync(NULL, dh, &entry) while it returns 0, and DHCloseSync.
 * SceFiosDirEntry (offsets read by the engine): +0 int64 fileSize, +8 u32 statFlags
 * (bit0 directory, bit1 readable file), +12 u16 nameLength, +14 u16 fullPathLength,
 * +16 u16 offsetToName, +0x18 char fullPath[1024]. */
extern const char filelist_start[], filelist_end[];
#define FIOS_ERR(n) (0xffffffff80820000ull | (n))
#define FIOS_E_BAD_PATH   FIOS_ERR(0x05)
#define FIOS_E_BAD_SIZE   FIOS_ERR(0x08)
#define FIOS_E_BAD_OP     FIOS_ERR(0x0a)
#define FIOS_E_BAD_FH     FIOS_ERR(0x0b)
#define FIOS_E_BAD_DH     FIOS_ERR(0x0c)
#define FIOS_E_EOF        FIOS_ERR(0x10)
#define FIOS_DH_BUFSIZE   0x1000u

/* "/app0/BIOGame\\CookedOrbis/" -> "biogame/cookedorbis/" (lowercase, '/' separators,
 * "./" dropped, ".." pops a component); with_slash adds a trailing '/' when non-empty. */
static int fl_norm(const char *p, char *out, int cap, int with_slash) {
    if (!p || cap <= 0) return -1;
    int n = 0;
    if (p[0] == '/' && p[1] == 'a' && p[2] == 'p' && p[3] == 'p' && p[4] == '0') p += 5;
    while (*p) {
        while (*p == '/' || *p == 0x5c) p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/' && *p != 0x5c) p++;
        int len = (int)(p - s);
        if (len == 1 && s[0] == '.') continue;
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            if (n > 0) { n--; while (n > 0 && out[n - 1] != '/') n--; }
            continue;
        }
        if (n + len + 2 >= cap) return -1;
        for (int i = 0; i < len; i++) out[n++] = (char)fios_lower(s[i]);
        out[n++] = '/';
    }
    if (n > 0 && !with_slash) n--;
    out[n] = 0;
    return n;
}
/* compare a filelist line's path (up to TAB) case-insensitively with key[0..klen) */
static int fl_prefix(const char *line, const char *key, int klen) {
    for (int i = 0; i < klen; i++) {
        if (line[i] == '\t' || line[i] == '\n' || !line[i]) return 0;
        if (fios_lower(line[i]) != key[i]) return 0;
    }
    return 1;
}
static const char *fl_next_line(const char *l) {
    while (l < filelist_end && *l && *l != '\n') l++;
    return (l < filelist_end && *l == '\n') ? l + 1 : 0;
}
static uint64_t fl_size(const char *l) {
    while (*l && *l != '\t') l++;
    uint64_t v = 0;
    if (*l == '\t') for (l++; *l >= '0' && *l <= '9'; l++) v = v * 10 + (uint64_t)(*l - '0');
    return v;
}
/* exact file lookup: returns size or -1 */
static int64_t fl_file_size(const char *path) {
    char key[1024];
    int k = fl_norm(path, key, sizeof key, 0);
    if (k <= 0) return -1;
    for (const char *l = filelist_start; l && l < filelist_end && *l; l = fl_next_line(l))
        if (fl_prefix(l, key, k) && l[k] == '\t') return (int64_t)fl_size(l);
    return -1;
}
static int fl_is_dir(const char *path) {
    char key[1024];
    int k = fl_norm(path, key, sizeof key, 1);
    if (k < 0) return 0;
    if (k == 0) return 1;                        /* /app0 itself */
    for (const char *l = filelist_start; l && l < filelist_end && *l; l = fl_next_line(l))
        if (fl_prefix(l, key, k)) return 1;
    return 0;
}

typedef struct {
    int used;
    char key[512];
    int klen;
    const char *cur;
    char lastdir[256];
} fios_dir;
static fios_dir fios_dirs[8];
#if FIOS_TRACE
static unsigned fios_dir_reads[8];
#endif
typedef struct { int used; uint64_t result, count; } fios_op;
static fios_op fios_ops[FIOS_MAX_OPS];

static int fios_dir_open(const char *path) {
    if (!fl_is_dir(path)) return -1;
    for (int d = 1; d < 8; d++)
        if (!fios_dirs[d].used) {
            fios_dir *h = &fios_dirs[d];
            h->klen = fl_norm(path, h->key, sizeof h->key, 1);
            if (h->klen < 0) return -1;
            h->used = 1;
            h->cur = filelist_start;
            h->lastdir[0] = 0;
#if FIOS_TRACE
            fios_dir_reads[d] = 0;
#endif
            return d;
        }
    return -2;
}
/* next entry of directory d into guest entry; 0 or FIOS_E_EOF */
static uint64_t fios_dir_read(int d, uint64_t ent) {
    fios_dir *h = &fios_dirs[d];
    for (const char *l = h->cur; l && l < filelist_end && *l; l = fl_next_line(l)) {
        if (!fl_prefix(l, h->key, h->klen)) continue;
        const char *rest = l + h->klen;
        int n = 0, is_dir = 0;
        while (rest[n] && rest[n] != '\t' && rest[n] != '\n' && rest[n] != '/') n++;
        if (rest[n] == '/') {
            is_dir = 1;
            /* entries are sorted, so one subdirectory's files are contiguous */
            int same = n < 255;
            for (int i = 0; same && i < n; i++) same = fios_lower(rest[i]) == h->lastdir[i];
            if (same && h->lastdir[n] == 0) continue;
            for (int i = 0; i < n && i < 255; i++) h->lastdir[i] = (char)fios_lower(rest[i]);
            h->lastdir[n < 255 ? n : 255] = 0;
        }
        h->cur = fl_next_line(l);
        if (!gok(ent, 0x18 + 1024)) return FIOS_ERR(0x06);
        uint8_t *e = gmem(ent);
        for (int i = 0; i < 0x18; i++) e[i] = 0;
        char *fp = (char *)(e + 0x18);
        const char *pre = "/app0/";
        int m = 0;
        while (pre[m]) { fp[m] = pre[m]; m++; }
        int name_off = m + h->klen;
        for (int i = 0; i < h->klen + n && m < 1023; i++) fp[m++] = l[i];
        fp[m] = 0;
        *(uint64_t *)(void *)(e + 0) = is_dir ? 0 : fl_size(l);
        *(uint32_t *)(void *)(e + 8) = is_dir ? 1u : 2u;
        *(uint16_t *)(void *)(e + 12) = (uint16_t)n;
        *(uint16_t *)(void *)(e + 14) = (uint16_t)m;
        *(uint16_t *)(void *)(e + 16) = (uint16_t)name_off;
#if FIOS_TRACE
        fios_dir_reads[d]++;
#endif
        return 0;
    }
    h->cur = 0;
    return FIOS_E_EOF;
}
static int fios_op_new(uint64_t result, uint64_t count) {
    for (int i = 1; i < FIOS_MAX_OPS; i++)
        if (!fios_ops[i].used) {
            fios_ops[i].used = 1; fios_ops[i].result = result; fios_ops[i].count = count;
            return i;
        }
    return 0;
}




/* Register snapshot order from trampoline.S: x19..x26 at [0..7]:
 *   [0]=RAX [1]=RBX [2]=RCX [3]=RDX [4]=RSI [5]=RDI [6]=RBP [7]=RSP */
static uint64_t hle_dispatch_body(const char*,const uint64_t*,LiftHleResult*,HleServiceActivation*);
static uint64_t hle_dispatch_same(HleServiceActivation*,const char*,const uint64_t*);
static uint64_t hle_dispatch_body(const char *name,const uint64_t *a,LiftHleResult *result,HleServiceActivation *activation) {
    uint64_t rdi = a[5], rsi = a[4], rdx = a[3], rcx = a[2];

    if (!name) return 0;
    /* P-D36 fast path: the hottest imports (profile: _Towctrans alone was ~65% of all
     * crossings - UE3 case-folds strings one character at a time). Names come from the
     * per-site cache, so the pointer is stable: compare it before any str_eq chain. */
    {
        static const char *p_tow, *p_wlen, *p_sncase, *p_scase, *p_srchr;
        if (cached_import_name(name,&p_tow,"_Towctrans")) {
            uint32_t c = (uint32_t)rdi & 0xffff;
            if (rsi == 2) {
                if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7)) return c - 32;
            } else if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7)) return c + 32;
            return c;
        }
        if (cached_import_name(name,&p_wlen,"wcslen")) {
            if (!gok(rdi, 2)) return 0;
            const uint16_t *q = (const uint16_t *)(void *)(guest + rdi);
            uint64_t n = 0, max = wmax(rdi);
            while (n < 0x100000 && n < max && q[n]) n++;
            return n;
        }
        int sn = cached_import_name(name,&p_sncase,"strncasecmp");
        if (sn || cached_import_name(name,&p_scase,"strcasecmp")) {
            if (!gok(rdi, 1) || !gok(rsi, 1)) return 0;
            const uint8_t *x = gmem(rdi), *y = gmem(rsi);
            uint64_t lim = sn ? rdx : 0x1000000;
            for (uint64_t i = 0; i < lim; i++) {
                int a1 = x[i] >= 'A' && x[i] <= 'Z' ? x[i] + 32 : x[i];
                int b1 = y[i] >= 'A' && y[i] <= 'Z' ? y[i] + 32 : y[i];
                if (a1 != b1) return (uint64_t)(int64_t)(a1 - b1);
                if (!a1) return 0;
            }
            return 0;
        }
        if (cached_import_name(name,&p_srchr,"strrchr")) {
            uint8_t ch = (uint8_t)rsi;
            uint64_t hit = 0;
            for (uint64_t i = 0; gok(rdi + i, 1) && i < 0x1000000; i++) {
                uint8_t c = guest[rdi + i];
                if (c == ch) hit = rdi + i;
                if (!c) break;
            }
            return hit;
        }
    }
#if defined(__aarch64__)
    {   /* P-D38: libSceGnmDriver - gnm/gnm_driver.c */
        extern int me1_gnm_dispatch(const char *, const uint64_t *, uint64_t *);
        uint64_t gret;
        if (name[0] == 's' && (name[3] == 'G' || name[3] == 'V') && me1_gnm_dispatch(name, a, &gret)) return gret;
    }
#endif
    {   /* P-D36: math imports (sin, pow, atan2, strtod, ...) - libm_shims.c */
        extern int me1_math_dispatch_frame(const char *, const uint64_t *, uint64_t *, uint64_t, LiftHleResult *);
        uint64_t mret;
        if (me1_math_dispatch_frame(name, a, &mret, GUEST_SIZE, result)) return mret;
    }

    /* --- string / memory primitives (honest implementations) --- */
    if (str_eq(name, "strlen")) {
        if (!gok(rdi, 1)) return 0;
        const uint8_t *p = gmem(rdi);
        uint64_t n = 0;
        while (n < 0x100000 && p[n]) n++;
        return n;
    }
    if (str_eq(name, "strnlen")) {
        if (!gok(rdi, 1)) return 0;
        const uint8_t *p = gmem(rdi);
        uint64_t n = 0;
        while (n < rsi && p[n]) n++;
        return n;
    }
    if (str_eq(name, "memcpy")) {
        if (!gok(rdi, rdx) || !gok(rsi, rdx)) return 0;
        { extern void me1_memcpy_note(uint64_t); me1_memcpy_note(rdx); }
#if defined(__aarch64__)
        { extern void me1_heapwatch_memcpy(uint64_t, uint64_t, uint64_t);
          me1_heapwatch_memcpy(rdi, rdx, gok(a[7], 8) ? *(uint64_t *)(void *)(guest + a[7]) : 0); }
#endif
        const uint8_t *s = gmem(rsi);
        uint8_t *d = gmem(rdi);
        for (uint64_t i = 0; i < rdx; i++) d[i] = s[i];
        return rdi;
    }
    if (str_eq(name, "memmove")) {
        if (!gok(rdi, rdx) || !gok(rsi, rdx)) return 0;
        const uint8_t *s = gmem(rsi);
        uint8_t *d = gmem(rdi);
        if (d < s) {                       /* copy forward */
            for (uint64_t i = 0; i < rdx; i++) d[i] = s[i];
        } else if (d > s) {                /* overlap with dest ahead: copy backwards */
            for (uint64_t i = rdx; i > 0; i--) d[i - 1] = s[i - 1];
        }
        return rdi;
    }
    if (str_eq(name, "memset")) {
        if (!gok(rdi, rdx)) return 0;
        uint8_t *d = gmem(rdi);
        for (uint64_t i = 0; i < rdx; i++) d[i] = (uint8_t)rsi;
        return rdi;
    }
    if (str_eq(name, "memcmp")) {
        if (!gok(rdi, rdx) || !gok(rsi, rdx)) return 0;
        const uint8_t *x = gmem(rdi), *y = gmem(rsi);
        for (uint64_t i = 0; i < rdx; i++)
            if (x[i] != y[i]) return (uint64_t)((int)x[i] - (int)y[i]);
        return 0;
    }
    if (str_eq(name, "strcmp")) {
        if (!gok(rdi, 1) || !gok(rsi, 1)) return 0;
        const uint8_t *x = gmem(rdi), *y = gmem(rsi);
        for (uint64_t i = 0;; i++)
            if (x[i] != y[i] || !x[i]) return (uint64_t)((int)x[i] - (int)y[i]);
        return 0;
    }
    if (str_eq(name, "strncmp")) {
        if (!gok(rdi, rdx) || !gok(rsi, rdx)) return 0;
        const uint8_t *x = gmem(rdi), *y = gmem(rsi);
        for (uint64_t i = 0; i < rdx; i++) {
            if (x[i] != y[i]) return (uint64_t)((int)x[i] - (int)y[i]);
            if (!x[i]) return 0;
        }
        return 0;
    }
    if (str_eq(name, "strcpy")) {
        /* RDX is not an argument here: a residual value must not limit the copy. The
         * terminator is part of the contract (contract test: strcpy-terminator). */
        if (!gok(rsi, 1) || !gok(rdi, 1)) return 0;
        uint8_t *d = gmem(rdi);
        const uint8_t *s = gmem(rsi);
        uint64_t i = 0;
        while (s[i]) {
            d[i] = s[i];
            i++;
            if (!gok(rdi + i, 1)) return rdi;
        }
        d[i] = 0;
        return rdi;
    }
    if (str_eq(name, "strncpy")) {
        if (!gok(rdi, rdx ? rdx : 1) || !gok(rsi, 1)) return 0;
        uint8_t *d = gmem(rdi);
        const uint8_t *s = gmem(rsi);
        uint64_t i = 0;
        for (; s[i] && i < rdx; i++) d[i] = s[i];
        for (; i < rdx; i++) d[i] = 0;
        return rdi;
    }

    /* --- C++ guards: 1 means "you must initialize", 0 means "already done".
     * Returning 0 for everything skipped every static initializer in the game. --- */
    /* Itanium C++ ABI function-local statics (P-D36). acquire returns 1 only when the
     * object still has to be built; release marks the guard's first byte. The old shims
     * returned 1 every time and never marked it, so EVERY function-local static (UE3's
     * singletons, FShaderType::GetNameToTypeMap() ...) was re-constructed on each access:
     * the shader name map was wiped before every insertion and all 335 global shaders in
     * GlobalShaderCache-Orbis.bin resolved to NULL ("Missing global shader ..."). Byte 1
     * marks "initialisation in progress" for the cooperative threads. */
    if (str_eq(name, "__cxa_guard_acquire")) {
        if (!rdi || !gok(rdi, 8)) return 0;
        volatile uint8_t *g = gmem(rdi);
        if (__atomic_load_n(&g[0],__ATOMIC_ACQUIRE)) return 0;                     /* already constructed */
        while (g[1]) { hle_service_yield(activation); if (__atomic_load_n(&g[0],__ATOMIC_ACQUIRE)) return 0; }   /* another thread is building it */
        g[1] = 1;
        return 1;
    }
    if (str_eq(name, "__cxa_guard_release")) {
        if (rdi && gok(rdi, 8)) { volatile uint8_t *g = gmem(rdi); __atomic_store_n(&g[0],1,__ATOMIC_RELEASE); g[1] = 0; }
        return 0;
    }
    if (str_eq(name, "__cxa_guard_abort")) {
        if (rdi && gok(rdi, 8)) { volatile uint8_t *g = gmem(rdi); g[1] = 0; }
        return 0;
    }
    if (str_eq(name, "__cxa_pure_virtual") || str_eq(name, "__cxa_deleted_virtual")) return 0;
    if (str_eq(name, "__cxa_atexit")) return 0;

    /* --- wide strings (PS4 wchar_t is 2 bytes, the image holds UTF-16) --- */
    if (str_eq(name, "wcslen")) {
        if (!gok(rdi, 2)) return 0;
        const uint16_t *p = (const uint16_t *)(void *)(guest + rdi);
        uint64_t n = 0, max = wmax(rdi);
        while (n < 0x100000 && n < max && p[n]) n++;
        return n;
    }
    if (str_eq(name, "wcsnlen")) {
        if (!gok(rdi, 2)) return 0;
        const uint16_t *p = (const uint16_t *)(void *)(guest + rdi);
        uint64_t n = 0;
        while (n < rsi && p[n]) n++;
        return n;
    }
    if (str_eq(name, "wcsncpy") || str_eq(name, "wcscpy")) {
        int cpy = str_eq(name, "wcscpy");
        uint64_t dmax = wmax(rdi), smax = wmax(rsi);
        /* wcsncpy: reject a count that does not fit in the window before it is scaled */
        if (!cpy && rdx > dmax) return 0;
        if (!gok(rdi, 2) || !gok(rsi, 2)) return 0;
        uint16_t *d = (uint16_t *)(void *)(guest + rdi);
        const uint16_t *s = (const uint16_t *)(void *)(guest + rsi);
        uint64_t i = 0;
        uint64_t lim = cpy ? dmax - 1 : rdx;     /* wcscpy keeps one unit for the terminator */
        for (; i < lim && i < smax && s[i]; i++) d[i] = s[i];
        if (cpy) d[i] = 0;                       /* wcscpy copies the terminator */
        for (; !cpy && i < rdx; i++) d[i] = 0;
        {
            static _Atomic unsigned traced;
            unsigned ticket=atomic_load_explicit(&traced,memory_order_relaxed);
            while(ticket<12 && !atomic_compare_exchange_weak_explicit(&traced,&ticket,ticket+1,memory_order_relaxed,memory_order_relaxed)){}
            if (ticket < 12) {
                me1_puts("[wcs] ");
                me1_puts(name);
                me1_puts(" src=\"");
                wpf_put_w(rsi);
                me1_puts("\" n=");
                me1_log("", rdx);
            }
        }
        return rdi;
    }
    if (str_eq(name, "wcscmp") || str_eq(name, "wcsncmp")) {
        const uint16_t *x = (const uint16_t *)(void *)(guest + rdi);
        const uint16_t *y = (const uint16_t *)(void *)(guest + rsi);
        uint64_t lim = str_eq(name, "wcscmp") ? 0x100000 : rdx;
        for (uint64_t i = 0; i < lim; i++) {
            if (x[i] != y[i]) return (uint64_t)((int)x[i] - (int)y[i]);
            if (!x[i]) return 0;
        }
        return 0;
    }
    /* --- P-D35: string, ctype and number-parsing imports that used to fall through to
     * `return 0`. Unknown names return 0 silently, so "not implemented" looked like
     * "not found" / NULL to the engine (wcsstr, strchr, the ctype tables...). */
    if (str_eq(name, "wcschr") || str_eq(name, "wcsrchr")) {
        uint16_t ch = (uint16_t)rsi;
        uint64_t hit = 0;
        for (uint64_t i = 0; gok(rdi + i * 2, 2) && i < 0x100000; i++) {
            uint16_t c = *(uint16_t *)(void *)(guest + rdi + i * 2);
            if (c == ch) { hit = rdi + i * 2; if (str_eq(name, "wcschr")) return hit; }
            if (!c) break;
        }
        return hit;
    }
    if (str_eq(name, "wcsstr")) {
        if (!gok(rdi, 2) || !gok(rsi, 2)) return 0;
        const uint16_t *h = (const uint16_t *)(void *)(guest + rdi);
        const uint16_t *n = (const uint16_t *)(void *)(guest + rsi);
        uint64_t hmax = wmax(rdi), nmax = wmax(rsi);
        if (!n[0]) return rdi;
        for (uint64_t i = 0; i < hmax && h[i] && i < 0x100000; i++) {
            uint64_t k = 0;
            while (k < nmax && i + k < hmax && n[k] && h[i + k] == n[k]) k++;
            if (k < nmax && !n[k]) return rdi + i * 2;
        }
        return 0;
    }
    if (str_eq(name, "wcscat")) {
        if (!gok(rdi, 2) || !gok(rsi, 2)) return rdi;
        uint16_t *d = (uint16_t *)(void *)(guest + rdi);
        const uint16_t *s = (const uint16_t *)(void *)(guest + rsi);
        uint64_t n = 0, i = 0, dmax = wmax(rdi), smax = wmax(rsi);
        while (n < dmax && d[n]) n++;
        for (; n + i < dmax && i < smax; i++) {   /* copies the terminator when it fits */
            d[n + i] = s[i];
            if (!s[i]) break;
        }
        return rdi;
    }
    if (str_eq(name, "wcstok")) {
        /* wchar_t *wcstok(wchar_t *s, const wchar_t *delim, wchar_t **save) */
        uint64_t s = rdi, save = rdx;
        if (!gok(save, 8)) return 0;
        if (!s) s = *(uint64_t *)(void *)(guest + save);
        if (!s || !gok(s, 2) || !gok(rsi, 2)) return 0;
        const uint16_t *dl = (const uint16_t *)(void *)(guest + rsi);
        uint16_t *p = (uint16_t *)(void *)(guest + s);
#define WIS_DELIM(c) ({ int _d = 0; for (int _k = 0; dl[_k]; _k++) if (dl[_k] == (c)) { _d = 1; break; } _d; })
        uint64_t i = 0;
        while (p[i] && WIS_DELIM(p[i])) i++;
        if (!p[i]) { *(uint64_t *)(void *)(guest + save) = s + i * 2; return 0; }
        uint64_t start = i;
        while (p[i] && !WIS_DELIM(p[i])) i++;
        if (p[i]) { p[i] = 0; i++; }
        *(uint64_t *)(void *)(guest + save) = s + i * 2;
#undef WIS_DELIM
        return s + start * 2;
    }
    if (str_eq(name, "_Towctrans") || str_eq(name, "towctrans") ||
        str_eq(name, "towlower") || str_eq(name, "towupper")) {
        /* Dinkumware: _Towctrans(wc, desc) with desc 1 = tolower, 2 = toupper. Latin-1
         * range only; everything else maps to itself. */
        uint32_t c = (uint32_t)rdi & 0xffff;
        int up = str_eq(name, "towupper") || ((str_eq(name, "_Towctrans") || str_eq(name, "towctrans")) && rsi == 2);
        if (up && ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7))) return c - 32;
        if (!up && ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))) return c + 32;
        return c;
    }
    if (str_eq(name, "_Iswctype")) {
        /* _Iswctype(wc, desc). Dinkumware descriptor order (1-based): alnum alpha cntrl
         * digit graph lower print punct space upper xdigit blank. ASCII classification. */
        uint32_t c = (uint32_t)rdi & 0xffff;
        int al = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xff && c != 0xd7 && c != 0xf7);
        int di = c >= '0' && c <= '9';
        int sp = c == ' ' || (c >= 9 && c <= 13);
        int cn = c < 32 || c == 127;
        int gr = c > 32 && c != 127 && !(c >= 0x80 && c < 0xa0);
        switch (rsi) {
        case 1: return al || di;
        case 2: return al;
        case 3: return cn;
        case 4: return di;
        case 5: return gr;
        case 6: return (c >= 'a' && c <= 'z') || (c >= 0xdf && c <= 0xff && c != 0xf7);
        case 7: return gr || c == ' ';
        case 8: return gr && !al && !di;
        case 9: return sp;
        case 10: return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7);
        case 11: return di || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        case 12: return c == ' ' || c == '\t';
        default: return 0;
        }
    }
    if (str_eq(name, "_Wctob")) return ((uint32_t)rdi & 0xffff) < 0x100 ? ((uint32_t)rdi & 0xff) : (uint64_t)-1;
    if (str_eq(name, "_Getpctype") || str_eq(name, "_Getptolower") || str_eq(name, "_Getptoupper")) {
        /* Dinkumware returns a pointer to entry [1] of a 257-entry short table (entry [0] is
         * EOF). Returning NULL turned tolower(c) into a read of image byte c. Bits:
         * _XD 0x01 _UP 0x02 _SP 0x04 _PU 0x08 _LO 0x10 _DI 0x20 _CN 0x40 _BB 0x80. */
        static uint64_t tables;
        if (!tables) {
            tables = LIBC_TABLES_OFF;
            int16_t *ct = (int16_t *)(void *)(guest + tables);
            int16_t *lo = ct + 257, *up = ct + 514;
            ct[0] = lo[0] = up[0] = 0; lo[0] = up[0] = -1;
            for (int c = 0; c < 256; c++) {
                int16_t f = 0;
                if (c >= 'A' && c <= 'Z') f |= 0x02;
                if (c >= 'a' && c <= 'z') f |= 0x10;
                if (c >= '0' && c <= '9') f |= 0x20;
                if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) f |= 0x01;
                if (c == ' ') f |= 0x04;
                if (c >= 9 && c <= 13) f |= 0x40;
                if (c < 32 && !(c >= 9 && c <= 13)) f |= 0x80;
                if (c == 127) f |= 0x80;
                if (c > 32 && c < 127 && !(f & (0x02 | 0x10 | 0x20))) f |= 0x08;
                ct[1 + c] = f;
                lo[1 + c] = (int16_t)((c >= 'A' && c <= 'Z') ? c + 32 : c);
                up[1 + c] = (int16_t)((c >= 'a' && c <= 'z') ? c - 32 : c);
            }
        }
        uint64_t base = tables + (str_eq(name, "_Getpctype") ? 0 : str_eq(name, "_Getptolower") ? 514 : 1028);
        return base + 2;   /* &table[1] */
    }

    /* qsort(base, n, size, cmp) (P-D36): appQsort sorts through it, and "return 0" left
     * every array unsorted. Heapsort; the guest comparator runs via call_guest_cb on the
     * guest stack below the caller's frame (beyond the 128-byte red zone). */
    if (str_eq(name, "qsort")) {
#if defined(__aarch64__)
        extern void *recomp_lookup_guest(uint64_t rip);
        extern uint64_t call_guest_cb(void *fn, uint64_t base, uint64_t fs, uint64_t gsp,
                                      uint64_t rdi, uint64_t rsi, uint64_t rdx);
        uint64_t base = rdi, n = rsi, sz = rdx;
        void *fn = recomp_lookup_guest(rcx);
        if (!fn || n < 2 || !sz || n > (GUEST_SIZE / sz) || !gok(base, n * sz)) return 0;
        uint64_t gsp = (a[7] - 1024u) & ~15ull, fs = a[18];
#define QCMP(i, j) ((int32_t)call_guest_cb(fn, (uint64_t)guest, fs, gsp, base + (i) * sz, base + (j) * sz, 0))
#define QSWAP(i, j) do { uint8_t *p_ = gmem(base + (i) * sz), *q_ = gmem(base + (j) * sz); \
            for (uint64_t k_ = 0; k_ < sz; k_++) { uint8_t t_ = p_[k_]; p_[k_] = q_[k_]; q_[k_] = t_; } } while (0)
        for (uint64_t start = (n - 2) / 2 + 1; start-- > 0;) {
            uint64_t root = start;
            while (2 * root + 1 < n) {
                uint64_t child = 2 * root + 1, sw = root;
                if (QCMP(sw, child) < 0) sw = child;
                if (child + 1 < n && QCMP(sw, child + 1) < 0) sw = child + 1;
                if (sw == root) break;
                QSWAP(root, sw);
                root = sw;
            }
        }
        for (uint64_t end = n - 1; end > 0; end--) {
            QSWAP(0, end);
            uint64_t root = 0;
            while (2 * root + 1 < end) {
                uint64_t child = 2 * root + 1, sw = root;
                if (QCMP(sw, child) < 0) sw = child;
                if (child + 1 < end && QCMP(sw, child + 1) < 0) sw = child + 1;
                if (sw == root) break;
                QSWAP(root, sw);
                root = sw;
            }
        }
#undef QCMP
#undef QSWAP
#endif
        return 0;
    }
    /* std::_Execute_once(once_flag &flag, int (*cb)(void *, void *, void **), void *pv)
     * (Dinkumware call_once): run cb(NULL, pv, NULL) once, mark the flag when it returns
     * non-zero. Returning without calling skipped the initialisation it guards (P-D36). */
    if (str_eq(name, "_ZSt13_Execute_onceRSt9once_flagPFiPvS1_PS1_ES1_")) {
#if defined(__aarch64__) || defined(ME1_EXECUTE_ONCE_TEST)
        extern void *recomp_lookup_guest(uint64_t rip);
        extern uint64_t call_guest_cb(void *,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
        if (!gok(rdi,8)) return 0;
        uint8_t *g=gmem(rdi);
        for (;;) {
            lift_mutex_lock(&sync_lock);
            if (__atomic_load_n(&g[0],__ATOMIC_ACQUIRE)) {lift_mutex_unlock(&sync_lock);return 1;}
            if (!g[1]) {g[1]=1;lift_mutex_unlock(&sync_lock);break;}
            lift_mutex_unlock(&sync_lock);lift_sync_assert_unlocked();me1_yield();
        }
        /* Same in-progress byte as __cxa_guard, but never hold a service lock
         * over callback execution. A zero result releases the claim for retry. */
        void *fn=recomp_lookup_guest(rsi);
        lift_sync_assert_unlocked();
        uint64_t r=fn?call_guest_cb(fn,(uint64_t)guest,a[18],(a[7]-1024u)&~15ull,0,rdx,0):0;
        lift_mutex_lock(&sync_lock);
        if ((uint32_t)r) __atomic_store_n(&g[0],1,__ATOMIC_RELEASE);
        g[1]=0;lift_mutex_unlock(&sync_lock);
        return (uint32_t)r!=0;
#else
        return 0;
#endif
    }
    /* narrow strings */
    if (str_eq(name, "strchr") || str_eq(name, "strrchr") || str_eq(name, "memchr")) {
        uint8_t ch = (uint8_t)rsi;
        int is_mem = str_eq(name, "memchr");
        uint64_t hit = 0;
        for (uint64_t i = 0; gok(rdi + i, 1) && (is_mem ? i < rdx : i < 0x1000000); i++) {
            uint8_t c = guest[rdi + i];
            if (c == ch) { hit = rdi + i; if (!str_eq(name, "strrchr")) return hit; }
            if (!c && !is_mem) break;
        }
        return hit;
    }
    if (str_eq(name, "strstr")) {
        if (!gok(rdi, 1) || !gok(rsi, 1)) return 0;
        const uint8_t *h = gmem(rdi), *n = gmem(rsi);
        if (!n[0]) return rdi;
        for (uint64_t i = 0; h[i] && i < 0x1000000; i++) {
            uint64_t k = 0;
            while (n[k] && h[i + k] == n[k]) k++;
            if (!n[k]) return rdi + i;
        }
        return 0;
    }
    if (str_eq(name, "strcat")) {
        if (!gok(rdi, 1) || !gok(rsi, 1)) return rdi;
        uint8_t *d = gmem(rdi);
        const uint8_t *s = gmem(rsi);
        uint64_t n = 0, i = 0;
        while (d[n]) n++;
        do { d[n + i] = s[i]; } while (s[i++]);
        return rdi;
    }
    if (str_eq(name, "strlcpy")) {
        if (!gok(rsi, 1)) return 0;
        const uint8_t *s = gmem(rsi);
        uint64_t n = 0;
        while (s[n]) n++;
        if (rdx && gok(rdi, rdx)) {
            uint64_t k = n < rdx - 1 ? n : rdx - 1;
            uint8_t *d = gmem(rdi);
            for (uint64_t i = 0; i < k; i++) d[i] = s[i];
            d[k] = 0;
        }
        return n;
    }
    if (str_eq(name, "strspn") || str_eq(name, "strcspn")) {
        if (!gok(rdi, 1) || !gok(rsi, 1)) return 0;
        const uint8_t *s = gmem(rdi), *set = gmem(rsi);
        int want = str_eq(name, "strspn");
        uint64_t i = 0;
        for (; s[i]; i++) {
            int in = 0;
            for (uint64_t k = 0; set[k]; k++) if (set[k] == s[i]) { in = 1; break; }
            if (in != want) break;
        }
        return i;
    }
    if (str_eq(name, "strcasecmp") || str_eq(name, "strncasecmp")) {
        if (!gok(rdi, 1) || !gok(rsi, 1)) return 0;
        const uint8_t *x = gmem(rdi), *y = gmem(rsi);
        uint64_t lim = str_eq(name, "strcasecmp") ? 0x1000000 : rdx;
        for (uint64_t i = 0; i < lim; i++) {
            int a1 = x[i] >= 'A' && x[i] <= 'Z' ? x[i] + 32 : x[i];
            int b1 = y[i] >= 'A' && y[i] <= 'Z' ? y[i] + 32 : y[i];
            if (a1 != b1) return (uint64_t)(int64_t)(a1 - b1);
            if (!a1) return 0;
        }
        return 0;
    }
    if (str_eq(name, "strtok_r")) {
        uint64_t s = rdi, save = rdx;
        if (!gok(save, 8)) return 0;
        if (!s) s = *(uint64_t *)(void *)(guest + save);
        if (!s || !gok(s, 1) || !gok(rsi, 1)) return 0;
        const uint8_t *dl = gmem(rsi);
        uint8_t *p = gmem(s);
#define NIS_DELIM(c) ({ int _d = 0; for (int _k = 0; dl[_k]; _k++) if (dl[_k] == (c)) { _d = 1; break; } _d; })
        uint64_t i = 0;
        while (p[i] && NIS_DELIM(p[i])) i++;
        if (!p[i]) { *(uint64_t *)(void *)(guest + save) = s + i; return 0; }
        uint64_t start = i;
        while (p[i] && !NIS_DELIM(p[i])) i++;
        if (p[i]) { p[i] = 0; i++; }
        *(uint64_t *)(void *)(guest + save) = s + i;
#undef NIS_DELIM
        return s + start;
    }
    /* integer parsing: strtol/strtoll/strtoull(const char *s, char **end, int base);
     * Dinkumware _Stoul/_Stoull(s, end, base) and _WStoul(const wchar_t *, wchar_t **, base) */
    if (str_eq(name, "strtol") || str_eq(name, "strtoll") || str_eq(name, "strtoull") ||
        str_eq(name, "_Stoul") || str_eq(name, "_Stoull") || str_eq(name, "_WStoul")) {
        int wide = str_eq(name, "_WStoul");
        int cs = wide ? 2 : 1;
        uint64_t p = rdi;
#define NCH(off) (gok((off), cs) ? (wide ? *(uint16_t *)(void *)(guest + (off)) : guest[(off)]) : 0u)
        while (NCH(p) == ' ' || (NCH(p) >= 9 && NCH(p) <= 13)) p += cs;
        int neg = 0;
        if (NCH(p) == '-' || NCH(p) == '+') { neg = NCH(p) == '-'; p += cs; }
        uint64_t base = rdx;
        if ((base == 0 || base == 16) && NCH(p) == '0' && (NCH(p + cs) | 32) == 'x') { base = 16; p += 2 * cs; }
        else if (base == 0 && NCH(p) == '0') base = 8;
        else if (base == 0) base = 10;
        uint64_t v = 0, start = p;
        for (;; p += cs) {
            uint32_t c = NCH(p), d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if ((c | 32) >= 'a' && (c | 32) <= 'z') d = (c | 32) - 'a' + 10;
            else break;
            if (d >= base) break;
            v = v * base + d;
        }
#undef NCH
        if (rsi && gok(rsi, 8)) *(uint64_t *)(void *)(guest + rsi) = p == start ? rdi : p;
        if (str_eq(name, "strtol")) {
            int64_t r = neg ? -(int64_t)v : (int64_t)v;
            return (uint64_t)r;
        }
        return neg ? (uint64_t)0 - v : v;
    }
    /* --- heap: first-fit allocator with a free list -------------------------------
     * A pure bump allocator ran out (the game asks for 32 MB blocks) and malloc then
     * returned NULL inside a retry loop, which span at 200% CPU. Blocks carry a 16-byte
     * header {size, next}; free() returns them to a free list and malloc() reuses them.
     * Sizes that overflow or cannot fit still return NULL (contracts P-C10). */
    if (str_eq(name, "malloc") || str_eq(name, "memalign") || str_eq(name, "aligned_alloc")) {
        uint64_t n = str_eq(name, "malloc") ? rdi : rsi;
        uint64_t need;
        if (n == 0) n = 1;
        if (n > GUEST_SIZE) return 0;
        need = (n + 15) & ~15ull;
        if (need < n) return 0;
        /* memalign/aligned_alloc(alignment, size): the alignment used to be ignored. */
        uint64_t align = str_eq(name, "malloc") ? 16u : rdi;
        if (align < 16 || (align & (align - 1))) align = 16;
        for (heap_blk *b = free_list, *prev = 0; b; prev = b, b = b->next) {
            uint64_t user = (uint64_t)((uint8_t *)b - guest) + 16u;
            if (b->size >= need && (user & (align - 1)) == 0) {
                if (prev) prev->next = b->next; else free_list = b->next;
                return user;
            }
        }
        if (align > 16) {   /* pad so that the user pointer (header + 16) is aligned */
            uint64_t user = (heap_next + 16u + align - 1) & ~(align - 1);
            if (user < heap_next || user > HEAP_END) return 0;
            heap_next = user - 16u;
        }
        if (heap_next + need + 16 < heap_next) return 0;
        if (heap_next + need + 16 > HEAP_END) return 0;
        heap_blk *blk = (heap_blk *)(void *)(guest + heap_next);
        blk->size = need;
        blk->next = 0;
        uint64_t out = heap_next + 16u;
        heap_next += need + 16;
        return out;
    }
    if (str_eq(name, "calloc")) {
        uint64_t total;
        if (rdi != 0 && rsi > (GUEST_SIZE / rdi)) return 0;
        total = rdi * rsi;
        uint64_t need = (total + 15) & ~15ull;
        if (total > GUEST_SIZE || need < total) return 0;
        for (heap_blk *b = free_list, *prev = 0; b; prev = b, b = b->next) {
            if (b->size >= need) {
                if (prev) prev->next = b->next; else free_list = b->next;
                uint8_t *p = (uint8_t *)b + 16;
                for (uint64_t i = 0; i < total; i++) p[i] = 0;
                return (uint64_t)((uint8_t *)b - guest) + 16u;
            }
        }
        if (heap_next + need + 16 < heap_next || heap_next + need + 16 > HEAP_END) return 0;
        heap_blk *blk = (heap_blk *)(void *)(guest + heap_next);
        blk->size = need;
        blk->next = 0;
        uint64_t out = heap_next + 16u;
        heap_next += need + 16;
        uint8_t *p = gmem(out);
        for (uint64_t i = 0; i < total; i++) p[i] = 0;
        return out;
    }
    if (str_eq(name, "free")) {
        /* Only blocks this heap handed out may enter the free list. */
        if (rdi < HEAP_OFF + 16u || rdi >= heap_next || (rdi & 15u)) return 0;
        heap_blk *b = (heap_blk *)(void *)(guest + rdi - 16u);
        b->next = free_list;
        free_list = b;
        return 0;
    }
    if (str_eq(name, "realloc")) {
        /* P-D35: this used to call hle_dispatch_same(activation,"malloc", a) with the caller's registers,
         * and malloc reads its size from RDI - i.e. from the OLD POINTER. realloc(NULL, n)
         * became malloc(0) and every growing realloc asked for ~0x24930000 bytes, failed and
         * returned NULL. FString then wrote and read at guest 0 (the image header,
         * "/libexec/ld-elf.so"): the corrupted "??????%lsGame\" formats, "BIOeGame",
         * "(null)" paths and finally the NULL vtable call in _fn_0x6b6490. */
        uint64_t m[38]={0};
        for (int i = 0; i < 21; i++) m[i] = a[i];
        m[5] = rsi;                                /* malloc(size) */
        if (!rdi) return hle_dispatch_same(activation,"malloc", m);
        if (rdi < HEAP_OFF + 16u || rdi >= heap_next) return 0;
        heap_blk *b = (heap_blk *)(void *)(guest + rdi - 16u);
        uint64_t old = b->size;
        uint64_t need = (rsi + 15) & ~15ull;
        if (need <= old) return rdi;              /* fits in place */
        uint64_t np = hle_dispatch_same(activation,"malloc", m);
        if (!np) return 0;
        uint8_t *src = gmem(rdi), *dst = gmem(np);
        for (uint64_t i = 0; i < old && i < rsi; i++) dst[i] = src[i];
        heap_blk *nb = (heap_blk *)(void *)(guest + rdi - 16u);
        nb->next = free_list;
        free_list = nb;
        return np;
    }
    if (str_pref(name, "malloc_stats"))
        return 0;
    /* --- formatted output: never leave the caller's buffer uninitialised ---------
     * vsnwprintf_s/sprintf returning 0 without writing produced garbage that the engine later
     * treated as a pointer (FAR was ASCII from the interpreter string). Writing an empty,
     * terminated string is wrong for real formatting but safe and deterministic. */
    /* Wide forms are real now (P-D35, see wpf_format). Annex K signature, checked at the
     * call site 0x1624812..0x1624826: RDI=buf, RSI=n (wchar_t units), RDX=fmt, RCX=va_list. */
    if (str_eq(name, "vsnwprintf_s") || str_eq(name, "vswprintf") || str_eq(name, "vswprintf_s")) {
        wpf_args ap = {0};
        ap.is_va = 1;
        ap.va = rcx;
        uint64_t need = wpf_format(rdi, rsi, rdx, &ap);
        wpf_trace(name, rdx, rdi);
        if (str_eq(name, "vswprintf") && need >= rsi) return (uint64_t)-1;
        return need;
    }
    if (str_eq(name, "swprintf") || str_eq(name, "swprintf_s")) {
        /* variadic: RCX, R8, R9, then the guest stack above the return address */
        uint64_t regs[3] = { rcx, a[10], a[11] };
        wpf_args ap = {0};
        ap.regs = regs;
        ap.nregs = 3;
        ap.stack = a[7] + 8;
        uint64_t need = wpf_format(rdi, rsi, rdx, &ap);
        if (str_eq(name, "swprintf") && need >= rsi) return (uint64_t)-1;
        return need;
    }
    /* narrow printf family (P-D36): same formatter, 1-byte format and output.
     *   vsnprintf(buf, n, fmt, va)   vsnprintf_s(buf, size, count, fmt, va)  vsprintf(buf, fmt, va)
     *   snprintf(buf, n, fmt, ...)   sprintf(buf, fmt, ...)   sprintf_s(buf, size, fmt, ...) */
    if (str_eq(name, "vsnprintf") || str_eq(name, "vsprintf") || str_eq(name, "vsnprintf_s")) {
        wpf_args ap = {0};
        ap.is_va = 1;
        uint64_t cap = rsi, fmt = rdx;
        if (str_eq(name, "vsprintf")) { cap = 0x100000; fmt = rsi; ap.va = rdx; }
        else if (str_eq(name, "vsnprintf_s")) { fmt = rcx; ap.va = a[10]; if (rdx < cap) cap = rdx + 1; }
        else ap.va = rcx;
        return wpf_format_x(rdi, cap, fmt, &ap, 1, 1);
    }
    if (str_eq(name, "sprintf") || str_eq(name, "snprintf") || str_eq(name, "sprintf_s")) {
        wpf_args ap = {0};
        int nf = str_eq(name, "sprintf");
        uint64_t regs[4];
        if (nf) { regs[0] = rdx; regs[1] = rcx; regs[2] = a[10]; regs[3] = a[11]; ap.nregs = 4; }
        else { regs[0] = rcx; regs[1] = a[10]; regs[2] = a[11]; ap.nregs = 3; }
        ap.regs = regs;
        ap.stack = a[7] + 8;
        return wpf_format_x(rdi, nf ? 0x100000 : rsi, nf ? rsi : rdx, &ap, 1, 1);
    }
    if (str_eq(name, "printf") || str_eq(name, "puts") || str_eq(name, "fprintf") ||
        str_eq(name, "fputs") || str_eq(name, "perror") || str_eq(name, "wprintf")) {
        /* console output: format into a scratch buffer and send it to the UART log */
        uint8_t line[512];
        if (str_eq(name, "puts") || str_eq(name, "perror")) { me1_puts("[guest] "); if (gok(rdi, 1)) me1_puts((const char *)gmem(rdi)); me1_puts("\n"); return 0; }
        if (str_eq(name, "fputs")) { me1_puts("[guest] "); if (gok(rdi, 1)) me1_puts((const char *)gmem(rdi)); return 0; }
        wpf_args ap = {0};
        uint64_t regs[5];
        int f = str_eq(name, "fprintf");
        uint64_t fmt = f ? rsi : rdi;
        if (f) { regs[0] = rdx; regs[1] = rcx; regs[2] = a[10]; regs[3] = a[11]; ap.nregs = 4; }
        else { regs[0] = rsi; regs[1] = rdx; regs[2] = rcx; regs[3] = a[10]; regs[4] = a[11]; ap.nregs = 5; }
        ap.regs = regs;
        ap.stack = a[7] + 8;
        uint64_t scratch = LIBC_TABLES_OFF + 0x2000;   /* guest scratch line next to the ctype tables */
        uint64_t n = wpf_format_x(scratch, sizeof line, fmt, &ap, str_eq(name, "wprintf") ? 2 : 1, 1);
        me1_puts("[guest] "); me1_puts((const char *)gmem(scratch));
        return n;
    }
    /* --- Fios2 (P-D35) -------------------------------------------------------------
     * Signatures follow the FIOS2 API (args: RDI, RSI, RDX, RCX, R8 = a[5], a[4], a[3],
     * a[2], a[10]). The previous shims took the out-pointers from the wrong registers
     * (they wrote through the SceFiosOpAttr pointer in RDI), GetSizeSync returned 0
     * instead of the size, and every open mapped to OrbisTOC.bin whatever the path.
     * Files are served from an in-memory table; anything else is NO_SUCH_FILE and its path
     * is logged, which is the list of assets the engine needs next.
     *   int           sceFiosFHOpenSync(attr, SceFiosFH *out, const char *path, params)
     *   SceFiosSize   sceFiosFileGetSizeSync(attr, const char *path)
     *   bool          sceFiosFileExistsSync / DirectoryExistsSync(attr, const char *path)
     *   int           sceFiosStatSync(attr, const char *path, SceFiosStat *out)
     *   SceFiosSize   sceFiosFHReadSync(attr, fh, void *buf, SceFiosSize len)
     *   SceFiosSize   sceFiosFHPreadSync(attr, fh, void *buf, SceFiosSize len, off)
     *   SceFiosOffset sceFiosFHSeek(fh, SceFiosOffset off, int whence)
     *   SceFiosSize   sceFiosFHGetSize(fh) / SceFiosOffset sceFiosFHTell(fh)
     *   int           sceFiosFHCloseSync(attr, fh) */
    if (str_pref(name, "sceFios")) {
        fios_cur_gret = gok(a[7], 8) ? *(uint64_t *)(void *)(guest + a[7]) : 0;
        fios_cur_rsp = a[7];
        const uint64_t FIOS_ENOENT = FIOS_E_BAD_PATH;     /* negative, sign-extended */
        const uint64_t FIOS_EBADF = FIOS_E_BAD_FH;
        if (str_eq(name, "sceFiosInitialize") || str_eq(name, "sceFiosIOFilterAdd") ||
            str_eq(name, "sceFiosIOFilterPsarcDearchiver") || str_eq(name, "sceFiosTerminate"))
            return 0;
        if (str_eq(name, "sceFiosFileExistsSync") || str_eq(name, "sceFiosDirectoryExistsSync") ||
            str_eq(name, "sceFiosExistsSync")) {
            int dir = str_eq(name, "sceFiosDirectoryExistsSync");
            const char *p = fios_path(rsi);
            int ok = dir ? fios_is_dir(p) : (fios_size_of(p) >= 0);
            fios_log(name, p, ok);
            return (uint64_t)ok;
        }
        if (str_eq(name, "sceFiosFileGetSizeSync")) {
            const char *p = fios_path(rsi);
            int64_t sz = fios_size_of(p);
            fios_log(name, p, sz >= 0);
            return sz >= 0 ? (uint64_t)sz : FIOS_ENOENT;
        }
        if (str_eq(name, "sceFiosStatSync")) {
            const char *p = fios_path(rsi);
            int64_t sz = fios_size_of(p);
            int isdir = sz < 0 && fios_is_dir(p);
            fios_log(name, p, sz >= 0 || isdir);
            if (sz < 0 && !isdir) return FIOS_ENOENT;
            /* SceFiosStat: size@+0, access@+8, mod@+0x10, create@+0x18,
             * statFlags@+0x20. Only the documented directory bit is set. */
            if (rdx && gok(rdx, 0x40)) {
                uint8_t *st = gmem(rdx);
                for (int i = 0; i < 0x40; i++) st[i] = 0;
                *(uint64_t *)(void *)(st + 0) = sz >= 0 ? (uint64_t)sz : 0;
                *(uint32_t *)(void *)(st + 0x20) = isdir ? 1u : 0u;
            }
            return 0;
        }
        if (str_eq(name, "sceFiosFHOpenSync")) {
            int out_ok = rsi && gok(rsi, 4);
            if (out_ok) *(uint32_t *)(void *)(guest + rsi) = 0;
            if (!out_ok) return FIOS_ERR(0x06);
            const char *p = fios_path(rdx);
            if (!p) return fios_path_error;
            int h = fios_open_path(p);
            fios_log(name, p, h > 0);
            if (fios_suffix(p, "EntryMenu.xxx")) {
                me1_puts("[ENTRYMENU] open ");
                me1_puts(p);
                me1_puts("\n");
            }
            fios_read_traced = 0;
            { extern unsigned me1_trace_budget; if (fios_suffix(p, "GlobalShaderCache-Orbis.bin")) me1_trace_budget = 800; }
            if (h == -1) return FIOS_ENOENT;
            if (h < 0) return FIOS_ERR(0x02);
            *(uint32_t *)(void *)(guest + rsi) = (uint32_t)h;
            return 0;
        }
        if (str_eq(name, "sceFiosFHReadSync") || str_eq(name, "sceFiosFHPreadSync")) {
            int h = (int)(uint32_t)rsi;
            int pread = str_eq(name, "sceFiosFHPreadSync");
            if (!fios_handle_ok(h)) return FIOS_EBADF;
            uint64_t pos = pread ? a[10] : fios_handles[h].pos;
            uint64_t n = fios_hread(h, pos, rdx, rcx);
            if (n) fios_patch_coalesced(h, pos, rdx, n);   /* in-memory config tweak (P-D47) */
            {
                unsigned traced = fios_read_traced++;
                if (traced < 6) {
                    me1_puts("[fios] read "); me1_puts(fios_handles[h].tail); me1_puts("\n");
                    me1_log("        h=", (uint64_t)h);
                    me1_log("        pos=", pos);
                    me1_log("        len=", rcx);
                    me1_log("        got=", n);
                }
                /* P-D37: progress for big files (RefShaderCache-Orbis.xxx is 227 MB) */
                if (n && ((pos + n) >> 24) != (pos >> 24)) {
                    me1_puts("[fios] progress "); me1_puts(fios_handles[h].tail); me1_puts("\n");
                    me1_log("        pos=", pos + n);
                }
            }
            if (!pread) fios_handles[h].pos = pos + n;
            return n;
        }
        if (str_eq(name, "sceFiosFHSeek")) {
            int h = (int)(uint32_t)rdi;
            if (fios_read_traced < 6) { me1_log("[fios] seek off=", rsi); me1_log("        whence=", rdx); }
            if (!fios_handle_ok(h)) return FIOS_EBADF;
            int64_t base = 0, off = (int64_t)rsi;
            uint64_t size = fios_handles[h].size;
            if (rdx == 1) base = (int64_t)fios_handles[h].pos;   /* SEEK_CUR */
            else if (rdx == 2) base = (int64_t)size;             /* SEEK_END */
            int64_t np = base + off;
            if (np < 0) np = 0;
            fios_handles[h].pos = (uint64_t)np;
            return (uint64_t)np;
        }
        if (str_eq(name, "sceFiosFHTell")) {
            int h = (int)(uint32_t)rdi;
            return fios_handle_ok(h) ? fios_handles[h].pos : FIOS_EBADF;
        }
        if (str_eq(name, "sceFiosFHGetSize")) {
            int h = (int)(uint32_t)rdi;
            return fios_handle_ok(h) ? fios_handles[h].size : FIOS_EBADF;
        }
        if (str_eq(name, "sceFiosFHCloseSync")) {
            int h = (int)(uint32_t)rsi;
            fios_hclose(h);
            return 0;
        }
        if (str_eq(name, "sceFiosIsValidHandle")) return (uint64_t)fios_handle_ok((int)(uint32_t)rdi);
        /* directories: (attr, SceFiosDH *out, path, SceFiosBuffer{ptr=RCX, len=R8}) */
        if (str_eq(name, "sceFiosDHOpen") || str_eq(name, "sceFiosDHOpenSync")) {
            const char *p = fios_path(rdx);
            int sync = str_eq(name, "sceFiosDHOpenSync");
            uint64_t blen = a[10];
            uint64_t res = 0, count = 0;
            int d = -99;
            if (blen < FIOS_DH_BUFSIZE) {
                res = FIOS_E_BAD_SIZE;           /* caller retries with this many bytes */
                count = FIOS_DH_BUFSIZE;
                if (!fl_is_dir(p)) res = FIOS_E_BAD_PATH, count = 0;
            } else {
                d = fios_dir_open(p);
                if (d == -1) res = FIOS_E_BAD_PATH;
                else if (d < 0) res = FIOS_ERR(0x03);   /* CANT_ALLOCATE_DH */
                else if (rsi && gok(rsi, 4)) *(uint32_t *)(void *)(guest + rsi) = (uint32_t)d;
            }
#if FIOS_TRACE
            me1_puts(sync ? "[fiosd] DHOpenSync path=" : "[fiosd] DHOpen path=");
            me1_puts(p ? p : "<null>");
            me1_log(" plen=", fios_path_length);
            me1_log(" blen=", blen);
            me1_log(" rc=", res);
            me1_log(" count=", count);
            me1_log(" dh=", (uint64_t)(int64_t)d);
            me1_log(" gret=", fios_cur_gret);
#else
            (void)d;
            fios_log(name, p, res == 0 || res == FIOS_E_BAD_SIZE);
#endif
            if (sync) return res;
            return (uint64_t)fios_op_new(res, count);
        }
        if (str_eq(name, "sceFiosDHReadSync")) {
            int d = (int)(uint32_t)rsi;
            if (d <= 0 || d >= 8 || !fios_dirs[d].used) return FIOS_E_BAD_DH;
            uint64_t r = fios_dir_read(d, rdx);
#if FIOS_TRACE
            if (r == FIOS_E_EOF) {
                me1_puts("[fiosd] DHReadSync EOF");
                me1_log(" dh=", (uint64_t)(uint32_t)rsi);
                me1_log(" reads=", fios_dir_reads[d]);
                me1_log(" gret=", fios_cur_gret);
            }
#endif
            return r;
        }
        if (str_eq(name, "sceFiosDHCloseSync")) {
            int d = (int)(uint32_t)rsi;
#if FIOS_TRACE
            me1_puts("[fiosd] DHCloseSync");
            me1_log(" dh=", (uint64_t)(uint32_t)rsi);
            if (d > 0 && d < 8) { me1_log(" reads=", fios_dir_reads[d]); fios_dirs[d].used = 0; }
#else
            if (d > 0 && d < 8) fios_dirs[d].used = 0;
#endif
            return 0;
        }
        /* async ops: everything completes immediately */
        if (str_eq(name, "sceFiosOpWait") || str_eq(name, "sceFiosOpIsDone") ||
            str_eq(name, "sceFiosOpGetActualCount") || str_eq(name, "sceFiosOpDelete") ||
            str_eq(name, "sceFiosOpGetError")) {
            int o = (int)(uint32_t)rdi;
            int ok = o > 0 && o < FIOS_MAX_OPS && fios_ops[o].used;
            if (str_eq(name, "sceFiosOpIsDone")) return 1;
            if (str_eq(name, "sceFiosOpDelete")) { if (ok) fios_ops[o].used = 0; return 0; }
            if (!ok) return FIOS_E_BAD_OP;
            if (str_eq(name, "sceFiosOpGetActualCount")) return fios_ops[o].count;
            return fios_ops[o].result;
        }
        if (str_eq(name, "sceFiosDirectoryCreateSync") || str_eq(name, "sceFiosDeleteSync") ||
            str_eq(name, "sceFiosRenameSync") || str_eq(name, "sceFiosFHWriteSync")) {
            /* /app0 is read-only; writes go to the save/temp paths which are not modelled. */
            me1_puts("[fios] write-side call ignored: "); me1_puts(name); me1_puts("\n");
            return str_eq(name, "sceFiosFHWriteSync") ? rcx : 0;
        }
        if (str_eq(name, "sceFiosArchiveGetMountBufferSizeSync") || str_eq(name, "sceFiosArchiveMountSync") ||
            str_eq(name, "sceFiosArchiveUnmountSync"))
            return 0;
        /* Async operations are not implemented: P-D34 showed the engine does not use them.
         * Say so instead of pretending they completed. */
        me1_puts("[fios] UNIMPLEMENTED ");
        me1_puts(name);
        me1_puts("\n");
        return FIOS_ENOENT;
    }

    /* --- direct memory (GPU / file buffers) --------------------------------------
     * Observed sequence: sceKernelGetDirectMemorySize, AllocateDirectMemory,
     * MapDirectMemory, SetVirtualRangeName. Before this the outputs were left untouched, so
     * the game saw a zero-sized/zero-address mapping and hit a UD2. Physical and virtual
     * addresses are made identical: everything is one flat guest buffer.
     * a[] layout: 0..8 = x19..x26, x30; 10..17 = x8..x15, so r8 = a[10] and r9 = a[11]. */
    if (str_eq(name, "sceKernelGetDirectMemorySize")) {
        return DIRECT_END - DIRECT_OFF;   /* size_t sceKernelGetDirectMemorySize(void) */
    }
    if (str_eq(name, "sceKernelAllocateDirectMemory")) {
        /* (searchStart, searchEnd, len, alignment, memoryType, *physAddrOut) */
        uint64_t len = a[3];   /* rdx: length */
        uint64_t align = a[2]; /* rcx: alignment */
        uint64_t out = a[11];  /* r9 : physical address out */
        /* Previously len > 128 MB was silently turned into 4 KB; the game maps 184 MB. */
        if (len == 0) return 0x80020016ull; /* EINVAL */
        len = (len + 0xFFF) & ~0xFFFull;
        if (align < 0x1000 || (align & (align - 1))) align = 0x1000;
        uint64_t start = (direct_next + align - 1) & ~(align - 1);
        if (start + len > DIRECT_END || start + len < start) { me1_log("[dm] ALLOC FAILED len=", len); return 0x8002000cull; } /* ENOMEM */
        direct_next = start;
        me1_log("[dm] alloc len=", len);
        uint64_t phys = direct_next;
        direct_next += len;
        if (out && gok(out, 8)) *(uint64_t *)(void *)(guest + out) = phys;
        return 0;
    }
    if (str_eq(name, "sceKernelMapDirectMemory") || str_eq(name, "sceKernelMapNamedDirectMemory") ||
        str_eq(name, "sceKernelMapFlexibleMemory")) {   /* Named: the v1 arguments + a trailing name */
        /* sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags,
         *                          off_t directMemoryStart, size_t alignment)
         * -> R8 (a[10]) is the physical start; R9 (a[11]) is the ALIGNMENT. Reading R9
         * here returned 0x200000 (2 MB alignment) as the address, i.e. a pointer into the
         * guest image. Physical == virtual in our flat model. */
        uint64_t addr_out = a[5];  /* rdi: void **addr */
        uint64_t phys = a[10];     /* r8 : directMemoryStart */
        if (str_eq(name, "sceKernelMapFlexibleMemory")) {
            /* MapFlexibleMemory(void **addr, size_t len, int prot, int flags): no phys arg */
            uint64_t len = (rsi + 0xFFF) & ~0xFFFull;
            if (direct_next + len > DIRECT_END) return 0x80020000ull;
            phys = direct_next;
            direct_next += len;
        }
        me1_log("[dm] map phys=", phys);
        me1_log("[dm] map len=", rsi);
        me1_log("[dm] map align=", a[11]);
        if (addr_out && gok(addr_out, 8)) *(uint64_t *)(void *)(guest + addr_out) = phys;
        return 0;
    }
    if (str_eq(name, "sceKernelReleaseDirectMemory") ||
        str_eq(name, "sceKernelUnmapDirectMemory") ||
        str_eq(name, "sceKernelSetVirtualRangeName") || str_eq(name, "sceKernelBatchMap"))
        return 0;

    /* --- time: a real monotonic source ---
     * Returning 0 for the counter frequency makes every "wait until time advances" loop
     * spin forever (observed: 58 mutex lock/unlock pairs and then no further progress).
     * CNTVCT_EL0 is the hardware counter, CNTFRQ_EL0 its frequency. */
    /* P-D36: the three "Get" calls take NO arguments and return in RAX. The old shims wrote
     * through RDI (whatever the caller left there) and returned 0: at 0x11c8ba RDI was a
     * freshly built allocator object, its vtable became 0x3b9aca00 (QEMU's 1 GHz counter
     * frequency) and every allocation through it called address 0. ClockGettime's
     * timespec is the SECOND argument; writing through RDI (the clock id) hit guest 0. */
    if (str_eq(name, "sceKernelGetProcessTimeCounterFrequency")) return cnt_freq();
    if (str_eq(name, "sceKernelGetProcessTimeCounter")) return cnt_value();
    if (str_eq(name, "sceKernelGetProcessTime")) {
        uint64_t c = cnt_value(), f = cnt_freq();
        return f ? (c / f) * 1000000u + (c % f) * 1000000u / f : c;
    }
    if (str_eq(name, "sceKernelGettimeofday")) {        /* (SceKernelTimeval *tp) */
        uint64_t c = cnt_value(), f = cnt_freq();
        if (!f) f = 1;
        if (rdi && gok(rdi, 16)) {
            *(uint64_t *)(void *)(guest + rdi) = 1767225600ull + c / f;   /* 2026-01-01 epoch base */
            *(uint64_t *)(void *)(guest + rdi + 8) = (c % f) * 1000000u / f;
        }
        return 0;
    }
    if (str_eq(name, "sceKernelClockGettime") || str_eq(name, "clock_gettime")) {   /* (clockid, timespec *) */
        uint64_t c = cnt_value(), f = cnt_freq();
        if (!f) f = 1;
        uint64_t sec = c / f, ns = (c % f) * 1000000000u / f;
        if (rdi == 0) sec += 1767225600ull;              /* CLOCK_REALTIME */
        if (rsi && gok(rsi, 16)) {
            *(uint64_t *)(void *)(guest + rsi) = sec;
            *(uint64_t *)(void *)(guest + rsi + 8) = ns;
        }
        return 0;
    }
    if (str_eq(name, "scePthreadYield") || str_eq(name, "sched_yield")) {
        hle_service_yield(activation);
        return 0;
    }
    /* Sleeps wait until a deadline on the HLE clock, yielding to the other cooperative
     * threads meanwhile (they used to be a single yield, so timed polling loops ran
     * far faster than the engine expects). */
    if (str_eq(name, "sceKernelUsleep") || str_eq(name, "usleep")) {
        me1_sleep_ns(rdi * 1000u);
        return 0;
    }
    if (str_eq(name, "sceKernelSleep") || str_eq(name, "sleep")) {
        me1_sleep_ns((uint64_t)(uint32_t)rdi * 1000000000ull);
        return 0;
    }
    if (str_eq(name, "sceKernelNanosleep") || str_eq(name, "nanosleep")) {
        /* (const SceKernelTimespec *rqtp, SceKernelTimespec *rmtp); {int64 sec, int64 nsec} */
        if (!gok(rdi, 16)) return 0x80020016ull;                    /* EINVAL */
        int64_t sec = *(int64_t *)(void *)(guest + rdi);
        int64_t nsec = *(int64_t *)(void *)(guest + rdi + 8);
        if (sec < 0 || nsec < 0 || nsec >= 1000000000) return 0x80020016ull;
        me1_sleep_ns((uint64_t)sec * 1000000000ull + (uint64_t)nsec);
        if (rsi && gok(rsi, 16)) {                                 /* nothing remains */
            *(int64_t *)(void *)(guest + rsi) = 0;
            *(int64_t *)(void *)(guest + rsi + 8) = 0;
        }
        return 0;
    }

    /* Native scheduling fields remain guest metadata, never OS priority/affinity. */
    if(me1_thread_metadata){uint64_t r;if(me1_thread_metadata(name,a,&r))return r;}
    /* --- threads: return a guest TCB pointer rather than a null id --- */
    if (str_eq(name, "scePthreadCreate") || str_eq(name, "pthread_create")) {
        /* rdi = &thread handle, rsi = attr, rdx = entry, rcx = arg, r8 = name.
         * a[] holds x19,x20,x21,x22,x23,x24,x25,x26,x30, so RDX = a[3], RCX = a[2]. */
        uint64_t entry = a[3], arg = a[2], out = a[5];
        { extern void me1_log(const char *, uint64_t); me1_log("[shim] create entry=", entry); }
        int idx = me1_thread_create(entry, arg);
        if (idx < 0) return 11;                    /* EAGAIN */
        if (out && gok(out, 8)) *(uint64_t *)(void *)(guest + out) = (uint64_t)(idx + 1);
        if(me1_thread_apply_attr)me1_thread_apply_attr(idx,rsi);
        if(me1_thread_launch && me1_thread_launch(idx)) {
            if(out && gok(out,8))*(uint64_t *)(void *)(guest+out)=0;
            return 11;
        }
        /* Publish the handle and return to the creator before scheduling the worker.
         * Bink publishes its queue state after pthread_create returns. */
        return 0;
    }
    if (str_eq(name, "scePthreadJoin") || str_eq(name, "pthread_join")) {
        uint64_t h = a[5], outp = a[4];
        int idx = (int)h - 1;
        if(me1_native_threads_enabled && me1_native_threads_enabled() && me1_thread_join_value) {
            uint64_t value=0;int status=me1_thread_join_value(idx,&value);
            if(status)return 0x80020003u;
            if(outp && gok(outp,8))*(uint64_t *)(void *)(guest+outp)=value;
            return 0;
        }
        int rc = me1_thread_join(idx);
        if (outp && gok(outp, 8)) *(uint64_t *)(void *)(guest + outp) = (uint64_t)(int64_t)rc;
        return 0;
    }
    if (str_eq(name, "scePthreadDetach") || str_eq(name, "pthread_detach")) {
        me1_thread_detach((int)a[5] - 1);
        return 0;
    }
    if (str_eq(name, "scePthreadKeyCreate") || str_eq(name, "pthread_key_create")) {
        int k = me1_key_create();
        if (rdi && gok(rdi, 4)) *(uint32_t *)(void *)(guest + rdi) = (uint32_t)k;
        return k > 0 ? 0 : 11;
    }
    if (str_eq(name, "scePthreadSetspecific") || str_eq(name, "pthread_setspecific")) {
        me1_key_set((int)rdi, rsi);
        return 0;
    }
    if (str_eq(name, "scePthreadGetspecific") || str_eq(name, "pthread_getspecific"))
        return me1_key_get((int)rdi);
    if (str_eq(name, "sceKernelCreateSema")) {
        /* int sceKernelCreateSema(SceKernelSema *sema, const char *name, uint32_t attr,
         *                          int init, int max, const SceKernelSemaOptParam *opt)
         * Validation and attr==1 FIFO follow shadPS4 f952 sceKernelCreateSema. */
        int init = (int)(int32_t)a[2];   /* rcx */
        if (me1_sema_create_ex) {
            int max = (int)(int32_t)a[10];   /* r8 */
            if (!rsi || rdx > 2 || init < 0 || max <= 0 || init > max) return 0x80020016ull;
            int id = me1_sema_create_ex(init, max, rdx == 1);
            if (rdi && gok(rdi, 4)) *(uint32_t *)(void *)(guest + rdi) = (uint32_t)id;
            return id > 0 ? 0 : 11;
        }
        int id = me1_sema_create(init);
        if (rdi && gok(rdi, 4)) *(uint32_t *)(void *)(guest + rdi) = (uint32_t)id;
        return id > 0 ? 0 : 11;
    }
    if (str_eq(name, "sceKernelSignalSema")) {
        if (me1_sema_signal_n) return (uint32_t)me1_sema_signal_n((int)rdi, (int)(int32_t)rsi);
        return me1_sema_signal((int)a[5]) ? 0 : 0;
    }
    if (str_eq(name, "sceKernelWaitSema")) {
        /* (sema, needCount, SceKernelUseconds *timeout): NULL = infinite; remaining time written back. */
        if (me1_sema_wait_full) {
            uint32_t us = 0, *tp = NULL;
            if (rdx) { if (!gok(rdx, 4)) return 0x8002000eull; __builtin_memcpy(&us, guest + rdx, 4); tp = &us; }
            int rc = me1_sema_wait_full((int)rdi, (int)(int32_t)rsi, tp, 64);
            if (tp && lift_wait_concurrent() && (uint32_t)rc != 0x80020003u) __builtin_memcpy(guest + rdx, &us, 4);
            return (uint32_t)rc;
        }
        if(lift_wait_concurrent() && me1_sema_wait_ns) {
            uint64_t ns=UINT64_MAX;
            if(rdx){if(!gok(rdx,4))return 0x8002000eull;uint32_t us;__builtin_memcpy(&us,guest+rdx,4);ns=(uint64_t)us*1000;}
            return (uint32_t)me1_sema_wait_ns((int)rdi,ns);
        }
        return me1_sema_wait((int)a[5],64);
    }
    if (str_eq(name, "sceKernelPollSema") && me1_sema_poll) return (uint32_t)me1_sema_poll((int)rdi, (int)(int32_t)rsi);
    if (str_eq(name, "sceKernelCreateEqueue")) {
        /* (SceKernelEqueue *eq, const char *name): slot i -> handle 0xE000 + i. When the
         * table is full the caller still gets a valid-looking handle (EQ_NONE) that
         * behaves like the old stub: waits on it always time out. */
        uint64_t h = EQ_NONE;
        for (int i = 0; i < EQ_SLOTS; i++)
            if (!eq_tab[i].used) {
                eq_tab[i].used = 1; eq_tab[i].pending = 0; eq_tab[i].flip_reg = 0;
                h = EQ_BASE + (uint64_t)i;
                break;
            }
        if (rdi && gok(rdi, 8)) *(uint64_t *)(void *)(guest + rdi) = h;
        me1_log("[equeue] create h=", h);
        return 0;
    }
    if (str_eq(name, "sceKernelDeleteEqueue")) {
        int i = eq_slot(rdi);
        if (i >= 0) eq_tab[i].used = 0;
        return 0;
    }
    if (str_eq(name, "sceKernelTriggerEqueue")) return 0;
    if (str_eq(name, "sceVideoOutAddFlipEvent")) {
        /* (SceKernelEqueue eq, int32_t handle, void *udata) */
        int i = eq_slot(rdi);
        if (i < 0) return 0x80020009ull;                  /* EBADF */
        eq_tab[i].flip_reg = 1;
        eq_tab[i].vo_handle = (int32_t)rsi;
        eq_tab[i].udata = rdx;
        me1_log("[equeue] flip event registered eq=", rdi);
        return 0;
    }
    if (str_eq(name, "sceVideoOutSetFlipRate")) {
        /* (int32_t handle, int32_t rate): 0 = 60 Hz, 1 = 30 Hz, 2 = 20 Hz. Recorded only. */
        me1_vo_flip_rate = (uint32_t)rsi;
        return 0;
    }
    if (str_eq(name, "sceKernelWaitEqueue")) {
        /* (eq, SceKernelEvent *ev, int num, int *out, SceKernelUseconds *timeout): the count
         * goes to RCX (this used to write through RBX, a random callee-saved value); the
         * timeout pointer is R8 (a[10]), NULL = wait forever. Waiting yields to the other
         * cooperative threads (the render thread submits the flip that signals us). */
        int i = eq_slot(rdi);
        uint64_t tmo = a[10];
        uint64_t us = (tmo && gok(tmo, 4)) ? *(uint32_t *)(void *)(guest + tmo) : ~0ull;
        uint64_t f = cnt_freq(), t0 = cnt_value();
        uint64_t limit = us == ~0ull ? ~0ull : (us * f) / 1000000u;   /* us < 2^32 */
        for (unsigned spin = 0;; spin++) {
            if (i >= 0 && eq_tab[i].pending) {
                eq_tab[i].pending = 0;
                if (rsi && rdx >= 1 && gok(rsi, 32)) {
                    /* SceKernelEvent {ident, filter, flags, fflags, data, udata} */
                    uint8_t *e = (uint8_t *)(void *)(guest + rsi);
                    *(uint64_t *)(void *)(e + 0) = 0x6;               /* SCE_VIDEO_OUT_EVENT_FLIP */
                    *(int16_t *)(void *)(e + 8) = -13;                /* EVFILT_VIDEO_OUT */
                    *(uint16_t *)(void *)(e + 10) = 0;
                    *(uint32_t *)(void *)(e + 12) = 0;
                    *(uint64_t *)(void *)(e + 16) = eq_tab[i].flip_arg;
                    *(uint64_t *)(void *)(e + 24) = eq_tab[i].udata;
                }
                if (rcx && gok(rcx, 4)) *(uint32_t *)(void *)(guest + rcx) = 1;
                eq_deliveries++;
                me1_log("[equeue] event delivered n=", eq_deliveries);

                return 0;
            }
            /* Queues with no event source registered keep the old behaviour (one yield,
             * then time out). Otherwise bounded even without a timeout so a missing
             * flip cannot hang the runtime (yields stand in for time). */
            if (i < 0 || !eq_tab[i].flip_reg || cnt_value() - t0 >= limit || spin > 20000u ||
                (tmo && us == 0)) {
                if (i < 0 || !eq_tab[i].flip_reg) hle_service_yield(activation);
                if (rcx && gok(rcx, 4)) *(uint32_t *)(void *)(guest + rcx) = 0;   /* 0 events */
                return 0x8002003cull;                     /* SCE_KERNEL_ERROR_ETIMEDOUT */
            }
            hle_service_yield(activation);
        }
    }
    if (str_eq(name, "scePthreadSelf") || str_eq(name, "pthread_self")) {
        /* the handle scePthreadCreate handed out (slot + 1); the main thread gets 0x100.
         * It used to be one constant for every thread, which defeats ownership checks. */
        int slot = me1_current_slot();
        return slot < 0 ? 0x100u : (uint64_t)(slot + 1);
    }
    if (str_eq(name, "scePthreadGetthreadid") || str_eq(name, "pthread_getthreadid_np")) {
        /* int scePthreadGetthreadid(void): NO arguments, the id comes back in EAX (shadPS4:
         * `return g_curthread->tid`). The previous version wrote the id through RDI, i.e.
         * through whatever the caller left there: at hits=35875 RDI was the engine's global
         * object at guest 0x2777c00 and the write replaced its vtable (0x23dab98) with
         * 0xf000. Its next virtual call jumped to 0 and the serializer then dereferenced
         * NULL (FAR = "/libexe..." bytes). Distinct, non-zero ids per cooperative thread. */
        return (uint64_t)(0x100 + me1_current_slot());
    }
    if (str_eq(name, "scePthreadGetname")) {
        /* (ScePthread thread, char *name): the buffer is RSI; RDI is the thread (TCB). */
        if (rsi && gok(rsi, 8)) *(uint64_t *)(void *)(guest + rsi) = 0x64616572685455ull; /* "UThread" */
        return 0;
    }
    /* --- P-D36: kernel/libc imports that used to return 0 silently ------------------ */
    /* event flags: (SceKernelEventFlag *ef, name, attr, initPattern, opt) ... */
    if (str_eq(name, "sceKernelCreateEventFlag")) {
        for (int i = 0; i < 64; i++)
            if (!evf_used[i]) {
                evf_used[i] = 1;
                evf_generation[i]=++evf_epoch;
                evf_bits[i] = rcx;
                if (rdi && gok(rdi, 8)) *(uint64_t *)(void *)(guest + rdi) = (uint64_t)(i + 1);
                return 0;
            }
        return 0x8002000cull;   /* ENOMEM */
    }
    if (str_eq(name, "sceKernelDeleteEventFlag") || str_eq(name, "sceKernelSetEventFlag") ||
        str_eq(name, "sceKernelClearEventFlag") || str_eq(name, "sceKernelPollEventFlag") ||
        str_eq(name, "sceKernelWaitEventFlag") || str_eq(name, "sceKernelCancelEventFlag")) {
        int i = (int)rdi - 1;
        if (i < 0 || i >= 64 || !evf_used[i]) return 0x80020003ull;   /* ESRCH */
        if (str_eq(name, "sceKernelDeleteEventFlag")) { evf_used[i] = 0; evf_notify(); return 0; }
        if (str_eq(name, "sceKernelSetEventFlag")) { evf_bits[i] |= rsi; evf_notify(); return 0; }
        if (str_eq(name, "sceKernelClearEventFlag")) { evf_bits[i] &= rsi; return 0; }
        if (str_eq(name, "sceKernelCancelEventFlag")) { evf_bits[i] = rsi; evf_notify(); return 0; }
        uint64_t generation=evf_generation[i];
        /* Poll/Wait(ef, pattern, mode, uint64 *result, [timeout]) - AND=1 OR=2, CLEAR_ALL=0x10, CLEAR_PAT=0x20 */
        uint64_t pat = rsi, mode = rdx, res = rcx;
        int wait = str_eq(name, "sceKernelWaitEventFlag");
        /* R8 = SceKernelUseconds *timeout (NULL = no timeout). A zero timeout fails at
         * once; otherwise wait at most EVF_MAX_YIELDS yields (or the real timeout, if
         * shorter). The old cap of 200000 yields for NULL stalled the game for seconds. */
        uint64_t tmo = wait ? a[10] : 0;
        uint64_t us = (tmo && gok(tmo, 4)) ? *(uint32_t *)(void *)(guest + tmo) : ~0ull;
        uint64_t f = cnt_freq(), t0 = cnt_value();
        uint64_t limit = us == ~0ull ? ~0ull : (us * f) / 1000000u;   /* us < 2^32 */
        uint64_t native_deadline=UINT64_MAX;
        if(lift_wait_concurrent() && us!=~0ull)native_deadline=native_until(us*1000ull);
        for (unsigned spin = 0;; spin++) {
            if(!evf_used[i] || evf_generation[i]!=generation) return 0x80020003ull;
            uint64_t cur = evf_bits[i];
            int ok = (mode & 1) ? ((cur & pat) == pat) : ((cur & pat) != 0);
            if (ok) {
                if (res && gok(res, 8)) *(uint64_t *)(void *)(guest + res) = cur;
                if (mode & 0x10) evf_bits[i] = 0;
                else if (mode & 0x20) evf_bits[i] &= ~pat;
                return 0;
            }
            if (!wait) return 0x80020010ull;                  /* EBUSY */
            if (us == 0 || (lift_wait_concurrent()?native_left(native_deadline)==0:(spin >= EVF_MAX_YIELDS || cnt_value() - t0 >= limit))) {
                if (res && gok(res, 8)) *(uint64_t *)(void *)(guest + res) = cur;
                return 0x8002003cull;                         /* ETIMEDOUT */
            }
            if(lift_wait_concurrent()) {
                int rc=hle_service_wait(activation,lift_cond_ensure(&evf_changed,&evf_cond_ready),native_left(native_deadline));
                if(rc && rc!=ETIMEDOUT)return 0x80020016ull;
            } else hle_service_yield(activation);
        }
    }
    if (str_eq(name, "sceKernelGetTscFrequency")) return cnt_freq();
    if (str_eq(name, "sceKernelReadTsc")) return cnt_value();
    if (str_eq(name, "sceKernelIsNeoMode")) return 0;     /* base PS4 profile */
    if (str_eq(name, "sceKernelGetCpumode")) return 0;
    if (str_eq(name, "sceKernelGetCurrentCpu")) return (uint64_t)(me1_current_slot() % 7);
    if (str_eq(name, "sceKernelClose") || str_eq(name, "sceKernelFcntl")) return 0;
    /* time: wall clock = 2026-01-01T00:00:00Z + elapsed counter time */
    if (str_eq(name, "time") || str_eq(name, "gettimeofday") || str_eq(name, "clock") ||
        str_eq(name, "sceRtcGetCurrentClock") || str_eq(name, "sceRtcGetCurrentClockLocalTime")) {
        uint64_t f = cnt_freq(), c = cnt_value();
        if (!f) f = 1;
        uint64_t secs = 1767225600ull + c / f, usec = (c % f) * 1000000ull / f;
        if (str_eq(name, "time")) {
            if (rdi && gok(rdi, 8)) *(uint64_t *)(void *)(guest + rdi) = secs;
            return secs;
        }
        if (str_eq(name, "gettimeofday")) {
            if (rdi && gok(rdi, 16)) {
                *(uint64_t *)(void *)(guest + rdi) = secs;
                *(uint64_t *)(void *)(guest + rdi + 8) = usec;
            }
            return 0;
        }
        if (str_eq(name, "clock")) return (c / f) * 128u + ((c % f) * 128u) / f;  /* FreeBSD CLOCKS_PER_SEC */
        /* SceRtcDateTime { u16 year, month, day, hour, minute, second; u32 microsecond } */
        if (rdi && gok(rdi, 16)) {
            int64_t days = (int64_t)(secs / 86400u);
            uint32_t sod = (uint32_t)(secs % 86400u);
            /* civil-from-days (Howard Hinnant) */
            int64_t z = days + 719468, era = z / 146097, doe = z - era * 146097;
            int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, y = yoe + era * 400;
            int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
            int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
            uint16_t *dt = (uint16_t *)(void *)(guest + rdi);
            dt[0] = (uint16_t)(y + (m <= 2)); dt[1] = (uint16_t)m; dt[2] = (uint16_t)d;
            dt[3] = (uint16_t)(sod / 3600); dt[4] = (uint16_t)(sod / 60 % 60); dt[5] = (uint16_t)(sod % 60);
            *(uint32_t *)(void *)(guest + rdi + 12) = (uint32_t)usec;
        }
        return 0;
    }
    if (str_eq(name, "gmtime") || str_eq(name, "localtime") || str_eq(name, "localtime_s")) {
        /* struct tm (FreeBSD): 9 ints, long tm_gmtoff, char *tm_zone */
        uint64_t tp = str_eq(name, "localtime_s") ? rsi : LIBC_TABLES_OFF + 0x1800;
        uint64_t t = (rdi && gok(rdi, 8)) ? *(uint64_t *)(void *)(guest + rdi) : 0;
        if (!gok(tp, 56)) return 0;
        int64_t days = (int64_t)(t / 86400u);
        uint32_t sod = (uint32_t)(t % 86400u);
        int64_t z = days + 719468, era = z / 146097, doe = z - era * 146097;
        int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, y = yoe + era * 400;
        int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
        int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
        y += (m <= 2);
        int32_t *tm = (int32_t *)(void *)(guest + tp);
        static const int cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
        tm[0] = (int32_t)(sod % 60); tm[1] = (int32_t)(sod / 60 % 60); tm[2] = (int32_t)(sod / 3600);
        tm[3] = (int32_t)d; tm[4] = (int32_t)(m - 1); tm[5] = (int32_t)(y - 1900);
        tm[6] = (int32_t)((days + 4) % 7); tm[7] = cum[m - 1] + (int32_t)d - 1 + (leap && m > 2); tm[8] = 0;
        *(uint64_t *)(void *)(guest + tp + 40) = 0;
        *(uint64_t *)(void *)(guest + tp + 48) = 0;
        return tp;
    }
    if (str_eq(name, "mktime")) {
        if (!gok(rdi, 36)) return (uint64_t)-1;
        int32_t *tm = (int32_t *)(void *)(guest + rdi);
        int64_t y = tm[5] + 1900, m = tm[4] + 1;
        while (m > 12) { m -= 12; y++; }
        while (m < 1) { m += 12; y--; }
        y -= m <= 2;
        int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
        int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + tm[3] - 1;
        int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        int64_t days = era * 146097 + doe - 719468;
        return (uint64_t)(days * 86400 + tm[2] * 3600 + tm[1] * 60 + tm[0]);
    }
    if (str_eq(name, "srand")) { rand_state = (uint32_t)rdi; return 0; }
    if (str_eq(name, "rand")) { rand_state = rand_state * 1103515245u + 12345u; return (rand_state >> 1) & 0x7fffffff; }
    if (str_eq(name, "getpid")) return 1;
    if (str_eq(name, "sceRtcGetDayOfWeek")) {
        /* (year, month, day) -> 0 = Sunday (Sakamoto) */
        static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
        int y = (int)rdi, mo = (int)rsi, d = (int)rdx;
        if (mo < 3) y--;
        return (uint64_t)((y + y / 4 - y / 100 + y / 400 + t[(mo - 1) % 12] + d) % 7);
    }
    /* sceLibcMspace*: route every mspace onto the runtime heap */
    if (str_pref(name, "sceLibcMspace")) {
        uint64_t m[40];
        for (int i = 0; i < 40; i++) m[i] = a[i];
        if (str_eq(name, "sceLibcMspaceCreate")) return 0x4d535031ull;   /* opaque, non-zero */
        if (str_eq(name, "sceLibcMspaceDestroy")) return 0;
        if (str_eq(name, "sceLibcMspaceMalloc")) { m[5] = rsi; return hle_dispatch_same(activation,"malloc", m); }
        if (str_eq(name, "sceLibcMspaceFree")) { m[5] = rsi; return hle_dispatch_same(activation,"free", m); }
        if (str_eq(name, "sceLibcMspaceCalloc")) { m[5] = rsi; m[4] = rdx; return hle_dispatch_same(activation,"calloc", m); }
        if (str_eq(name, "sceLibcMspaceRealloc")) { m[5] = rsi; m[4] = rdx; return hle_dispatch_same(activation,"realloc", m); }
        if (str_eq(name, "sceLibcMspaceMemalign") || str_eq(name, "sceLibcMspaceReallocalign")) {
            m[5] = rsi; m[4] = rdx; return hle_dispatch_same(activation,"memalign", m);
        }
        if (str_eq(name, "sceLibcMspacePosixMemalign")) {   /* (msp, void **out, align, size) */
            m[5] = rdx; m[4] = rcx;
            uint64_t p = hle_dispatch_same(activation,"memalign", m);
            if (rsi && gok(rsi, 8)) *(uint64_t *)(void *)(guest + rsi) = p;
            return p ? 0 : 12;   /* ENOMEM */
        }
        if (str_eq(name, "sceLibcMspaceMallocUsableSize")) {
            if (rdi < HEAP_OFF + 16u || rdi >= heap_next) return 0;
            return ((heap_blk *)(void *)(guest + rdi - 16u))->size;
        }
        if (str_pref(name, "sceLibcMspaceMallocStats")) {
            if (rsi && gok(rsi, 32)) for (int i = 0; i < 32; i++) guest[rsi + (uint64_t)i] = 0;
            return 0;
        }
        return 0;
    }
    /* --- P-D36: user service and pads ---------------------------------------------
     * sceUserServiceGetEvent returned 0 ("an event") forever, so the engine's
     * `while (GetEvent(&ev) == 0) handle(ev);` never left. One LOGIN for the initial user,
     * then SCE_USER_SERVICE_ERROR_NO_EVENT. */
    if (str_pref(name, "sceUserService")) {
        const uint32_t USER = 0x10000001u;
        if (str_eq(name, "sceUserServiceGetInitialUser")) {
            if (rdi && gok(rdi, 4)) *(uint32_t *)(void *)(guest + rdi) = USER;
            return 0;
        }
        if (str_eq(name, "sceUserServiceGetEvent")) {   /* SceUserServiceEvent { int type; int userId; } */
            static int login_sent;
            if (login_sent) return 0x80960007ull;     /* NO_EVENT */
            login_sent = 1;
            if (rdi && gok(rdi, 8)) {
                *(uint32_t *)(void *)(guest + rdi) = 0;        /* SCE_USER_SERVICE_EVENT_TYPE_LOGIN */
                *(uint32_t *)(void *)(guest + rdi + 4) = USER;
            }
            return 0;
        }
        if (str_eq(name, "sceUserServiceGetLoginUserIdList")) {   /* { int userId[4]; } */
            if (rdi && gok(rdi, 16)) {
                uint32_t *l = (uint32_t *)(void *)(guest + rdi);
                l[0] = USER; l[1] = l[2] = l[3] = 0xffffffffu;
            }
            return 0;
        }
        if (str_eq(name, "sceUserServiceGetUserName")) {          /* (userId, char *name, size) */
            const char *n = "Shepard";
            if (rsi && rdx && gok(rsi, rdx)) {
                uint64_t i = 0;
                for (; n[i] && i + 1 < rdx; i++) guest[rsi + i] = (uint8_t)n[i];
                guest[rsi + i] = 0;
            }
            return 0;
        }
        return 0;   /* Initialize / Terminate / setting getters */
    }
    /* --- P-D39: sysmodule and system service ------------------------------------------
     * Modules are "preloaded": LoadModule records the id and succeeds, IsLoaded answers
     * from that set. ReceiveEvent must report NO_EVENT (not 0, which means "an event is
     * ready") or UE3's system-event pump never leaves its polling loop. Everything that
     * would open a system UI is a successful no-op in the bare runtime. */
    if (str_pref(name, "sceSysmodule")) {
        static uint16_t sysmod_loaded[64];
        static int sysmod_count;
        uint32_t mod = (uint32_t)rdi & 0xffffu;
        int loaded = 0;
        for (int i = 0; i < sysmod_count; i++)
            if (sysmod_loaded[i] == (uint16_t)mod) loaded = 1;
        if (str_eq(name, "sceSysmoduleLoadModule") ||
            str_eq(name, "sceSysmoduleLoadModuleInternal") ||
            str_eq(name, "sceSysmoduleLoadModuleInternalWithArg")) {
            if (!loaded && sysmod_count < 64) sysmod_loaded[sysmod_count++] = (uint16_t)mod;
            return 0;
        }
        if (str_eq(name, "sceSysmoduleIsLoaded")) return (uint64_t)loaded;
        if (str_eq(name, "sceSysmoduleUnloadModule") ||
            str_eq(name, "sceSysmoduleUnloadModuleInternal")) {
            for (int i = 0; i < sysmod_count; i++) {
                if (sysmod_loaded[i] == (uint16_t)mod) {
                    sysmod_loaded[i] = sysmod_loaded[--sysmod_count];
                    break;
                }
            }
            return 0;
        }
        return 0;   /* GetModuleInfo / GetModuleList / ... */
    }
    if (str_eq(name, "sceAppContentInitialize")) {
        /* (const SceAppContentInitParam *init, SceAppContentBootParam *boot): no add-on
         * content, plain boot. Must succeed (not ENOENT). */
        if (rsi && gok(rsi, 40)) { uint8_t *p = gmem(rsi); for (int i = 0; i < 40; i++) p[i] = 0; }
        return 0;
    }
    if (str_eq(name, "sceAppContentAppParamGetInt")) {   /* (paramId, int32 *value): no app params -> 0 */
        if (rsi && gok(rsi, 4)) *(int32_t *)(void *)(guest + rsi) = 0;
        return 0;
    }
    if (str_eq(name, "sceAppContentGetAddcontInfoList")) {
        /* (serviceLabel, SceAppContentAddcontInfo *list, u32 listNum, u32 *hitNum): no DLC */
        if (rcx && gok(rcx, 4)) *(uint32_t *)(void *)(guest + rcx) = 0;
        return 0;
    }
    if (str_eq(name, "sceAppContentTemporaryDataMount2")) {
        /* (option, SceAppContentMountPoint *mountPoint, 16 bytes): empty mount point */
        if (rsi && gok(rsi, 16)) guest[rsi] = 0;
        return 0;
    }
    /* Raw kernel file I/O is not modelled (the engine reads through FIOS / libc above).
     * Fail explicitly instead of faking success: a fake fd 0 / 0-byte read hid misses. */
    if (str_eq(name, "sceKernelOpen") || str_eq(name, "sceKernelStat"))
        return 0x80020002ull;                             /* SCE_KERNEL_ERROR_ENOENT */
    if (str_eq(name, "sceKernelRead")) return 0x80020009ull;   /* SCE_KERNEL_ERROR_EBADF */
    if (str_pref(name, "sceSystemService")) {
        if (str_eq(name, "sceSystemServiceParamGetInt")) {      /* (paramId, int *value) */
            if (!rsi || !gok(rsi, 4)) return SCE_SYSTEM_SERVICE_ERROR_PARAMETER;
            int32_t v;
            switch ((int32_t)rdi) {
            case 1:    v = 1; break;   /* LANG: English (US) */
            case 2:    v = 1; break;   /* DATE_FORMAT: DDMMYYYY */
            case 3:    v = 1; break;   /* TIME_FORMAT: 24 hours */
            case 5:    v = 0; break;   /* SUMMERTIME: off */
            case 1000: v = 1; break;   /* ENTER_BUTTON_ASSIGN: CROSS */
            default:   v = 0; break;   /* TIME_ZONE (UTC), PARENTAL_LEVEL, ... */
            }
            *(int32_t *)(void *)(guest + rsi) = v;
            return 0;
        }
        if (str_eq(name, "sceSystemServiceParamGetString")) {   /* (paramId, buf, size) */
            if (!rsi || !rdx || !gok(rsi, rdx)) return SCE_SYSTEM_SERVICE_ERROR_PARAMETER;
            const char *s = (int32_t)rdi == 6 ? "PS4" : "PS4User";   /* SYSTEM_NAME */
            uint64_t n = 0, cap = rdx;
            while (s[n] && n + 1 < cap) {
                gmem(rsi)[n] = (uint8_t)s[n];
                n++;
            }
            gmem(rsi)[n] = 0;
            return 0;
        }
        if (str_eq(name, "sceSystemServiceReceiveEvent")) {
            /* OrbisSystemServiceEvent: no queued events -> NO_EVENT. Returning 0 here
             * would mean "event ready" on every call and spin the pump forever. */
            return SCE_SYSTEM_SERVICE_ERROR_NO_EVENT;
        }
        if (str_eq(name, "sceSystemServiceGetStatus")) {        /* 20 B status struct */
            if (!rdi || !gok(rdi, 20)) return SCE_SYSTEM_SERVICE_ERROR_PARAMETER;
            uint8_t *p = gmem(rdi);
            for (int i = 0; i < 20; i++) p[i] = 0;
            p[6] = 1;                                   /* is_cpu_mode7_cpu_normal */
            return 0;
        }
        if (str_eq(name, "sceSystemServiceGetDisplaySafeAreaInfo")) {   /* float + 128 B */
            if (!rdi || !gok(rdi, 132)) return SCE_SYSTEM_SERVICE_ERROR_PARAMETER;
            uint8_t *p = gmem(rdi);
            for (int i = 0; i < 132; i++) p[i] = 0;
            *(uint32_t *)(void *)p = 0x3f800000u;       /* ratio = 1.0f */
            return 0;
        }
        return 0;   /* HideSplashScreen / LoadExec / PowerTick / UI navigation / ... */
    }
    if (str_pref(name, "scePad")) {
        if (str_eq(name, "scePadOpen") || str_eq(name, "scePadOpenExt")) return 1;   /* handle */
        if (str_eq(name, "scePadGetHandle")) return 1;
        if (str_eq(name, "scePadReadState") || str_eq(name, "scePadRead")) {
            /* ScePadData (128 B): buttons@0, sticks@4..7 (0x80 = centre), L2/R2@8/9,
             * orientation quaternion@12 (w = 1), connected@76, timestamp@80.
             * Buttons come from the virtual-pad mailbox (P-D39); with no injected input
             * the mask is 0, i.e. the old neutral state. */
            uint64_t d = rsi;
            uint32_t buttons = pad_buttons_logged();
            if (!d || !gok(d, 128)) return 0x80920001ull;
            uint8_t *p = gmem(d);
            for (int i = 0; i < 128; i++) p[i] = 0;
            *(uint32_t *)(void *)p = buttons;
            p[4] = p[5] = p[6] = p[7] = 0x80;
            if (buttons & PAD_BUTTON_L2) p[8] = 0xff;
            if (buttons & PAD_BUTTON_R2) p[9] = 0xff;
            *(uint32_t *)(void *)(p + 24) = 0x3f800000u;            /* orientation.w = 1.0f */
            p[76] = 1;                                              /* connected */
            *(uint64_t *)(void *)(p + 80) = cnt_value();
            return str_eq(name, "scePadRead") ? 1 : 0;              /* Read returns a count */
        }
        if (str_eq(name, "scePadGetControllerInformation")) {
            /* { float touchPadPixelDensity; u16 resX, resY; u8 stickDeadL, stickDeadR;
             *   u8 connectionType; u8 connectedCount; bool connected; u32 deviceClass; } */
            if (rsi && gok(rsi, 24)) {
                uint8_t *p = gmem(rsi);
                for (int i = 0; i < 24; i++) p[i] = 0;
                *(uint32_t *)(void *)p = 0x42000000u;                /* 32.0f */
                *(uint16_t *)(void *)(p + 4) = 1920; *(uint16_t *)(void *)(p + 6) = 943;
                p[8] = p[9] = 13; p[11] = 1; p[12] = 1;
            }
            return 0;
        }
        return 0;   /* Init / Close / SetLightBar / SetVibration / ... */
    }
    /* --- P-D39: sceAudioOut ----------------------------------------------------------
     * The bare runtime has no audio hardware, so every call returns success at once.
     * Output reports the port's sample length as consumed so the engine's mixer keeps
     * its normal cadence instead of blocking or taking an unimplemented-import error. */
    if (str_pref(name, "sceAudioOut")) {
        if (str_eq(name, "sceAudioOutInit")) return 0;
        if (str_eq(name, "sceAudioOutOpen")) {   /* (userId, type, index, len, freq, param) */
            for (int i = 0; i < AUDIO_MAX_PORTS; i++) {
                if (audio_ports[i].used) continue;
                audio_ports[i].used = 1;
                audio_ports[i].type = (int)rsi;
                audio_ports[i].index = (int)rdx;
                audio_ports[i].len = (uint32_t)rcx;
                audio_ports[i].freq = (uint32_t)a[10];    /* R8 */
                audio_ports[i].param = (uint32_t)a[11];   /* R9 */
                return AUDIO_PORT_BASE + (uint64_t)i;
            }
            return 0x80260003ull;                          /* no free port */
        }
        if (str_eq(name, "sceAudioOutOutput")) {           /* (port, samples) */
            audio_port *p = audio_port_find(rdi);
            return p ? p->len : 0;                         /* samples consumed */
        }
        if (str_eq(name, "sceAudioOutSetVolume")) return 0;
        if (str_eq(name, "sceAudioOutClose")) {
            audio_port *p = audio_port_find(rdi);
            if (p) p->used = 0;
            return 0;
        }
        if (str_eq(name, "sceAudioOutGetPortState")) {      /* (port, SceAudioOutPortState*) */
            audio_port *p = audio_port_find(rdi);
            if (rsi && gok(rsi, 16)) {
                uint8_t *s = gmem(rsi);
                for (int i = 0; i < 16; i++) s[i] = 0;
                if (p) {
                    s[0] = (uint8_t)p->type;
                    s[1] = (uint8_t)p->index;
                    *(uint32_t *)(void *)(s + 4) = p->len;
                    *(uint32_t *)(void *)(s + 8) = p->freq;
                    *(uint32_t *)(void *)(s + 12) = p->param;
                }
            }
            return 0;
        }
        return 0;   /* GetVolume / SetMixLevel / ... */
    }
    /* --- P-AUDIT: sceMsgDialog / sceCommonDialog -----------------------------------------------------
     * The game loops `Open; usleep(1000); UpdateStatus` until it reads FINISHED (3) (_fn_0x1624c10), so a constant 0
     * hangs it. Same shape as shadPS4 src/core/libraries/system/msgdialog.cpp (GPL-2.0-or-later): Open -> RUNNING,
     * the first poll answers FINISHED and GetResult reports result=OK, buttonId=OK. There is no UI to show. */
    if (str_pref(name, "sceMsgDialog")) {
        if (str_eq(name, "sceMsgDialogInitialize")) { msg_dialog_status = SCE_COMMON_DIALOG_STATUS_INITIALIZED; return 0; }
        if (str_eq(name, "sceMsgDialogOpen")) {
            /* OrbisMsgDialogParam { CommonDialog::BaseParam (0x30); size_t size; int mode; ... }: mode at 0x38 */
            msg_dialog_mode = (rdi && gok(rdi, 0x3c)) ? *(const int32_t *)(const void *)(guest + rdi + 0x38) : 1;
            msg_dialog_status = SCE_COMMON_DIALOG_STATUS_RUNNING;
            return 0;
        }
        if (str_eq(name, "sceMsgDialogUpdateStatus")) {
            if (msg_dialog_status == SCE_COMMON_DIALOG_STATUS_RUNNING) msg_dialog_status = SCE_COMMON_DIALOG_STATUS_FINISHED;
            return (uint64_t)msg_dialog_status;
        }
        if (str_eq(name, "sceMsgDialogGetStatus")) return (uint64_t)msg_dialog_status;
        if (str_eq(name, "sceMsgDialogGetResult")) {   /* OrbisMsgDialogResult { int mode; int result; int buttonId; u8 reserved[32]; } */
            if (!rdi || !gok(rdi, 48)) return 0x80ba0002ull;      /* SCE_COMMON_DIALOG_ERROR_PARAM_INVALID-like */
            uint8_t *p = gmem(rdi);
            for (int i = 0; i < 48; i++) p[i] = 0;
            *(int32_t *)(void *)p = msg_dialog_mode;
            *(int32_t *)(void *)(p + 4) = 0;                       /* SCE_COMMON_DIALOG_RESULT_OK */
            *(int32_t *)(void *)(p + 8) = 1;                       /* SCE_MSG_DIALOG_BUTTON_ID_OK / YES */
            return 0;
        }
        if (str_eq(name, "sceMsgDialogClose") || str_eq(name, "sceMsgDialogTerminate")) {
            msg_dialog_status = SCE_COMMON_DIALOG_STATUS_NONE;
            return 0;
        }
        return 0;   /* ProgressBarInc / ProgressBarSetValue / SystemMessage...: nothing to draw */
    }
    if (str_pref(name, "sceCommonDialog")) return 0;   /* Initialize / IsUsed: no dialog is ever shown */
    /* --- P-D39: save data and save-data dialog ----------------------------------------
     * No save exists on a fresh bare-metal run. Mount/backup checks report NOT_FOUND,
     * directory searches return zero hits, and the save-data dialog answers itself with
     * USER_CANCELED, so UE3 never blocks on an operation that will never complete. */
    if (str_pref(name, "sceSaveData")) {
        if (str_pref(name, "sceSaveDataDialog")) {
            /* OrbisSaveDataDialogResult: mode@0, result@4, buttonId@8, pad@12, pointers@16+.
             * Only mode/result are written: the pointer fields are caller buffers and are
             * left untouched on a canceled dialog, as on the console. */
            if (str_eq(name, "sceSaveDataDialogInitialize")) {
                sd_dialog_status = SCE_COMMON_DIALOG_STATUS_INITIALIZED;
                return 0;
            }
            if (str_eq(name, "sceSaveDataDialogOpen")) {
                /* OrbisSaveDataDialogParam.mode sits after CommonDialogBaseParam (48 B)
                 * and the param's own size field: offset 52. */
                sd_dialog_mode = (rdi && gok(rdi, 56)) ? *(const int32_t *)(const void *)(guest + rdi + 52) : 1;
                sd_dialog_status = SCE_COMMON_DIALOG_STATUS_RUNNING;
                return 0;
            }
            if (str_eq(name, "sceSaveDataDialogUpdateStatus")) {
                /* No input source: finish on the first poll, whatever came before. */
                sd_dialog_status = SCE_COMMON_DIALOG_STATUS_FINISHED;
                return (uint64_t)sd_dialog_status;
            }
            if (str_eq(name, "sceSaveDataDialogGetStatus"))
                return (uint64_t)sd_dialog_status;
            if (str_eq(name, "sceSaveDataDialogGetResult")) {
                if (rdi && gok(rdi, 16)) {
                    uint8_t *p = gmem(rdi);
                    *(int32_t *)(void *)p = sd_dialog_mode;
                    *(int32_t *)(void *)(p + 4) = SCE_COMMON_DIALOG_RESULT_USER_CANCELED;
                    *(int32_t *)(void *)(p + 8) = 0;
                    *(int32_t *)(void *)(p + 12) = 0;
                }
                return 0;
            }
            if (str_eq(name, "sceSaveDataDialogClose") || str_eq(name, "sceSaveDataDialogTerminate")) {
                sd_dialog_status = SCE_COMMON_DIALOG_STATUS_NONE;
                return 0;
            }
            return 0;   /* Initialize2 / GetStatus2 / ... */
        }
        if (str_eq(name, "sceSaveDataInitialize") || str_eq(name, "sceSaveDataInitialize2") ||
            str_eq(name, "sceSaveDataInitialize3") || str_eq(name, "sceSaveDataTerminate") ||
            str_eq(name, "sceSaveDataUmount") || str_eq(name, "sceSaveDataUmountWithBackup") ||
            str_eq(name, "sceSaveDataAbort") || str_eq(name, "sceSaveDataClearProgress") ||
            str_eq(name, "sceSaveDataCommit") || str_eq(name, "sceSaveDataSetParam") ||
            str_eq(name, "sceSaveDataSaveIcon"))
            return 0;
        if (str_eq(name, "sceSaveDataDirNameSearch")) {
            /* SdDirNameSearchResult (56 B): hitNum@0, dirNames@8, dirNamesNum@16,
             * setNum@20, params@24, infos@32. Zero hits = no saved games. */
            if (!rsi || !gok(rsi, 56)) return SCE_SAVE_DATA_ERROR_PARAMETER;
            uint8_t *r = gmem(rsi);
            for (int i = 0; i < 56; i++) r[i] = 0;
            return 0;
        }
        if (str_pref(name, "sceSaveDataMount") || str_pref(name, "sceSaveDataTransferringMount")) {
            /* SdMountResult (64 B): leave it zeroed even on failure.
             * P-AUDIT: with a create flag (OrbisSaveDataMountMode CREATE=4 / CREATE2=0x20, shadPS4
             * src/core/libraries/save_data/savedata.cpp) the mount succeeds and mountPoint = "/savedata0"
             * (result: mountPoint[16]@0, requiredBlocks@16, mountStatus@28 = 1 CREATED). Later mounts of the
             * same run succeed too. The files under /savedata0 are not backed by the host yet (sceKernelOpen
             * still fails), so nothing is persisted. mountMode: Mount2 @32, Mount (v1, fingerprint) @40. */
            int v2 = str_eq(name, "sceSaveDataMount2");
            uint32_t mode = (rdi && gok(rdi, 48)) ? *(const uint32_t *)(const void *)(guest + rdi + (v2 ? 32 : 40)) : 0;
            if (rsi && gok(rsi, 64)) {
                uint8_t *r = gmem(rsi);
                for (int i = 0; i < 64; i++) r[i] = 0;
            }
            if ((mode & (4u | 0x20u)) || sd_mount_created) {
                if (mode & (4u | 0x20u)) sd_mount_created = 1;
                if (rsi && gok(rsi, 64)) {
                    uint8_t *r = gmem(rsi);
                    const char *mp = "/savedata0";
                    for (int i = 0; mp[i]; i++) r[i] = (uint8_t)mp[i];
                    *(uint32_t *)(void *)(r + 28) = (mode & (4u | 0x20u)) ? 1u : 0u;
                }
                return 0;
            }
            return SCE_SAVE_DATA_ERROR_NOT_FOUND;
        }
        /* CheckBackupData*, Delete, GetParam, cloud data, memory slots: no data as well. */
        return SCE_SAVE_DATA_ERROR_NOT_FOUND;
    }
    /* --- P-D39: network and PSN, permanently offline ---------------------------------
     * No NIC exists. NetCtl reports DISCONNECTED, every socket operation fails at once
     * with ENETDOWN (so UE3 chooses its offline path instead of opening blocking sockets),
     * and NP reports SIGNED_OUT while dialog-style APIs auto-finish. */
    if (str_pref(name, "sceNetCtl")) {
        if (str_eq(name, "sceNetCtlInit") || str_eq(name, "sceNetCtlTerm")) return 0;
        if (str_eq(name, "sceNetCtlGetState")) {          /* (int *state) */
            if (!rdi || !gok(rdi, 4)) return SCE_NET_CTL_ERROR_INVALID_ADDR;
            *(int32_t *)(void *)(guest + rdi) = SCE_NET_CTL_STATE_DISCONNECTED;
            return 0;
        }
        if (str_eq(name, "sceNetCtlGetInfo")) {           /* (code, OrbisNetCtlInfo*) */
            if (!rsi || !gok(rsi, 256)) return SCE_NET_CTL_ERROR_INVALID_ADDR;
            uint8_t *info = gmem(rsi);                     /* link=0, no IP, wired */
            for (int i = 0; i < 256; i++) info[i] = 0;
            return 0;
        }
        if (str_eq(name, "sceNetCtlGetResult")) {         /* (eventType, int *errorCode) */
            if (!rsi || !gok(rsi, 4)) return SCE_NET_CTL_ERROR_INVALID_ADDR;
            *(int32_t *)(void *)(guest + rsi) = 0;
            return 0;
        }
        if (str_eq(name, "sceNetCtlRegisterCallback")) {  /* (func, arg, int *cid) */
            if (rdx && gok(rdx, 4)) *(int32_t *)(void *)(guest + rdx) = 1;
            return 0;
        }
        return 0;   /* UnregisterCallback / CheckCallback / GetNatInfo / ... */
    }
    if (str_pref(name, "sceNet")) {
        if (str_eq(name, "sceNetInit") || str_eq(name, "sceNetTerm") ||
            str_eq(name, "sceNetShowIfconfig") || str_eq(name, "sceNetShowNetstat"))
            return 0;
        if (str_eq(name, "sceNetErrnoLoc")) return SCE_NET_ERRNO_OFF;
        if (str_eq(name, "sceNetHtons") || str_eq(name, "sceNetNtohs"))
            return (uint64_t)__builtin_bswap16((uint16_t)rdi);
        if (str_eq(name, "sceNetHtonl") || str_eq(name, "sceNetNtohl"))
            return (uint64_t)__builtin_bswap32((uint32_t)rdi);
        if (str_eq(name, "sceNetHtonll") || str_eq(name, "sceNetNtohll"))
            return (uint64_t)__builtin_bswap64(rdi);
        if (str_eq(name, "sceNetGetMacAddress")) {        /* (addr, flags/len) */
            /* The second argument is flags in some SDK headers and a length in others;
             * a fixed fake NIC address is valid either way. */
            if (rdi && gok(rdi, 6)) {
                uint8_t *m = gmem(rdi);
                m[0] = 0x00; m[1] = 0xd9; m[2] = 0xd1;
                m[3] = 0x12; m[4] = 0x34; m[5] = 0x56;
                return 0;
            }
            return net_fail(SCE_NET_EFAULT);
        }
        if (str_eq(name, "sceNetEtherNtostr")) {          /* (addr, str, len) */
            if (!rdi || !rsi || rdx < 18 || !gok(rdi, 6) || !gok(rsi, 18))
                return net_fail(rdx && rdx < 18 ? SCE_NET_ENOSPC : SCE_NET_EFAULT);
            static const char hx[] = "0123456789abcdef";
            const uint8_t *a = (const uint8_t *)(const void *)(guest + rdi);
            uint8_t *s = gmem(rsi);
            for (int i = 0; i < 6; i++) {
                s[i * 3] = (uint8_t)hx[a[i] >> 4];
                s[i * 3 + 1] = (uint8_t)hx[a[i] & 15];
                s[i * 3 + 2] = (uint8_t)(i == 5 ? 0 : ':');
            }
            return 0;
        }
        if (str_eq(name, "sceNetInetPton")) {             /* (af, src, dst) */
            if (!rsi || !rdx || !gok(rsi, 1) || !gok(rdx, 4)) return net_fail(SCE_NET_EINVAL);
            if ((uint32_t)rdi != 2) return net_fail(SCE_NET_EAFNOSUPPORT);   /* AF_INET */
            const uint8_t *s = (const uint8_t *)(const void *)(guest + rsi);
            uint32_t v = 0;
            for (int part = 0; part < 4; part++) {
                unsigned n = 0;
                int digits = 0;
                while (*s >= '0' && *s <= '9' && digits < 3) {
                    n = n * 10u + (unsigned)(*s - '0');
                    s++;
                    digits++;
                }
                if (!digits || n > 255) return 0;         /* not a valid dotted quad */
                v = (v << 8) | n;
                if (part < 3) {
                    if (*s != '.') return 0;
                    s++;
                }
            }
            if (*s != 0) return 0;
            uint8_t *d = gmem(rdx);
            d[0] = (uint8_t)(v >> 24); d[1] = (uint8_t)(v >> 16);
            d[2] = (uint8_t)(v >> 8);  d[3] = (uint8_t)v;
            return 1;
        }
        if (str_eq(name, "sceNetPoolCreate") || str_eq(name, "sceNetResolverCreate") ||
            str_eq(name, "sceNetEpollCreate"))
            return 1;                                     /* opaque, non-negative id */
        if (str_eq(name, "sceNetPoolDestroy") || str_eq(name, "sceNetResolverDestroy") ||
            str_eq(name, "sceNetResolverAbort") || str_eq(name, "sceNetEpollDestroy") ||
            str_eq(name, "sceNetEpollControl") || str_eq(name, "sceNetEpollWait") ||
            str_eq(name, "sceNetSocketClose") || str_eq(name, "sceNetGetSockInfo"))
            return 0;
        if (str_eq(name, "sceNetResolverGetError")) {     /* (rid, int *status) */
            if (rsi && gok(rsi, 4)) *(int32_t *)(void *)(guest + rsi) = 0;
            return 0;
        }
        if (str_eq(name, "sceNetResolverStartNtoa"))
            return net_fail(SCE_NET_ENETUNREACH);         /* no DNS */
        /* Socket/bind/listen/accept/connect/send/recv/setsockopt/...: no network. */
        return net_fail(SCE_NET_ENETDOWN);
    }
    if (str_pref(name, "sceNp")) {
        if (str_pref(name, "sceNpTrophy")) {
            /* Trophies are handled locally: contexts/handles exist, nothing syncs. */
            if (str_eq(name, "sceNpTrophyInit") || str_eq(name, "sceNpTrophyTerm") ||
                str_eq(name, "sceNpTrophyDestroyContext") || str_eq(name, "sceNpTrophyDestroyHandle") ||
                str_eq(name, "sceNpTrophyAbortHandle") || str_eq(name, "sceNpTrophyRegisterContext"))
                return 0;
            if (str_eq(name, "sceNpTrophyCreateContext") || str_eq(name, "sceNpTrophyCreateHandle")) {
                if (rdi && gok(rdi, 4)) *(int32_t *)(void *)(guest + rdi) = 1;
                return 0;
            }
            if (str_eq(name, "sceNpTrophyUnlockTrophy")) {   /* (ctx, handle, id, int *platId) */
                if (rcx && gok(rcx, 4)) *(int32_t *)(void *)(guest + rcx) = 0;
                return 0;
            }
            if (str_eq(name, "sceNpTrophyGetTrophyUnlockState")) { /* (ctx, h, flags[16], u32 *count) */
                if (rdx && gok(rdx, 16)) for (int i = 0; i < 16; i++) gmem(rdx)[i] = 0;
                if (rcx && gok(rcx, 4)) *(uint32_t *)(void *)(guest + rcx) = 0;
                return 0;
            }
            return 0;
        }
        if (str_pref(name, "sceNpCommerceDialog")) {
            if (str_eq(name, "sceNpCommerceDialogUpdateStatus") ||
                str_eq(name, "sceNpCommerceDialogGetStatus"))
                return SCE_COMMON_DIALOG_STATUS_FINISHED;
            if (str_eq(name, "sceNpCommerceDialogGetResult")) {   /* result@0, authorized@4 */
                if (!rdi || !gok(rdi, 8)) return SCE_NP_ERROR_INVALID_ARGUMENT;
                *(int32_t *)(void *)(guest + rdi) = 1;            /* user canceled */
                gmem(rdi)[4] = 0;                                 /* authorized = false */
                return 0;
            }
            return 0;   /* Initialize / Terminate / Open / Close / Show / Hide */
        }
        if (str_eq(name, "sceNpSetNpTitleId") || str_eq(name, "sceNpCheckCallback") ||
            str_eq(name, "sceNpDeleteRequest") || str_eq(name, "sceNpAbortRequest") ||
            str_eq(name, "sceNpUnregisterStateCallbackA") ||
            str_eq(name, "sceNpInGameMessageInitialize") || str_eq(name, "sceNpInGameMessageTerminate") ||
            str_eq(name, "sceNpInGameMessageDeleteHandle") ||
            str_eq(name, "sceNpAuthAbortRequest") || str_eq(name, "sceNpAuthDeleteRequest"))
            return 0;
        if (str_eq(name, "sceNpRegisterStateCallbackA")) return 1;   /* callback handle */
        if (str_eq(name, "sceNpCreateRequest") || str_eq(name, "sceNpCreateAsyncRequest")) {
            static int np_req;
            np_req++;
            return 0x20000000u + (uint64_t)np_req;
        }
        if (str_eq(name, "sceNpGetState")) {              /* (userId, int *state) */
            if (!rsi || !gok(rsi, 4)) return SCE_NP_ERROR_INVALID_ARGUMENT;
            *(int32_t *)(void *)(guest + rsi) = 1;         /* SignedOut */
            return 0;
        }
        if (str_eq(name, "sceNpPollAsync")) {             /* (reqId, int *result) */
            if (!rsi || !gok(rsi, 4)) return SCE_NP_ERROR_INVALID_ARGUMENT;
            *(int32_t *)(void *)(guest + rsi) = SCE_NP_ERROR_SIGNED_OUT;
            return 0;                                      /* OK; operation failed */
        }
        if (str_eq(name, "sceNpCheckPlus")) {             /* (reqId, param*, result*) */
            if (rdx && gok(rdx, 1)) gmem(rdx)[0] = 0;      /* authorized = false */
            return SCE_NP_ERROR_SIGNED_OUT;
        }
        /* Account, availability, auth, Tus/Tss, in-game message: not signed in. */
        return SCE_NP_ERROR_SIGNED_OUT;
    }
    /* --- P-D36: real mutexes and condition variables ------------------------------
     * They were all "return 0": CondWait never waited (every wait spun through HLE) and,
     * once the timer preempts guest code, no critical section was protected at all.
     * Handles live in the guest word the API hands us (ScePthreadMutex / ScePthreadCond are
     * pointer-sized); 0 is the static initializer and gets an object on first use.
     * Mutexes are recursive (a superset of the default/errorcheck behaviour UE3 needs). */
    if (str_pref(name, "scePthreadMutex") || str_pref(name, "pthread_mutex_") ||
        str_pref(name, "scePthreadCond") || str_pref(name, "pthread_cond_")) {
        const int posix = name[0] == 'p';
        const char *op = name + (posix ? 8 : 10);          /* after "pthread_" / "scePthread" */
        int me = me1_current_slot();
        /* attribute objects: nothing to keep (all mutexes are recursive) */
        if (str_pref(op, "Mutexattr") || str_pref(op, "mutexattr") ||
            str_pref(op, "Condattr") || str_pref(op, "condattr")) {
            if ((str_eq(op, "MutexattrInit") || str_eq(op, "mutexattr_init") ||
                 str_eq(op, "CondattrInit") || str_eq(op, "condattr_init")) && rdi && gok(rdi, 8))
                *(uint64_t *)(void *)(guest + rdi) = 0x41545452ull;   /* "RTTA", opaque */
            return 0;
        }
        int is_cond = str_pref(op, "Cond") || str_pref(op, "cond_");
        if (!rdi || !gok(rdi, 8)) return 0x80020016ull;              /* EINVAL */
        uint64_t *slot = (uint64_t *)(void *)(guest + rdi);
        if (str_eq(op, "MutexInit") || str_eq(op, "mutex_init") ||
            str_eq(op, "CondInit") || str_eq(op, "cond_init")) {
            int h = sync_alloc(is_cond);
            if (h < 0) return 0x8002000cull;                        /* ENOMEM */
            *slot = SYNC_TAG | (uint64_t)h;
            return 0;
        }
        if (str_eq(op, "MutexDestroy") || str_eq(op, "mutex_destroy") ||
            str_eq(op, "CondDestroy") || str_eq(op, "cond_destroy")) {
            int h = sync_handle(slot, is_cond, 0);
            if (h >= 0) { sync_used[h] = 0; sync_notify(); }
            *slot = 0;
            return 0;
        }
        int h = sync_handle(slot, is_cond, 1);
        if (h < 0) return 0x8002000cull;
        uint64_t generation=sync_generation[h];
        if (!is_cond) {
            if (str_eq(op, "MutexLock") || str_eq(op, "mutex_lock") ||
                str_eq(op, "MutexTimedlock") || str_eq(op, "mutex_timedlock")) {
                int timed = str_eq(op, "MutexTimedlock") || str_eq(op, "mutex_timedlock");
                uint64_t until=UINT64_MAX;
                if(lift_wait_concurrent() && timed) { int bad=0;until=native_until(native_timeout_ns(posix,rsi,&bad));if(bad)return posix?22u:0x80020016ull; }
                for (unsigned spin = 0; sync_owner[h] != SYNC_FREE && sync_owner[h] != me; spin++) {
                    if (!lift_wait_concurrent() && timed && spin > 256) return 0x8002003cull;    /* ETIMEDOUT */
                    if (spin == 4000000u) {
                        me1_log("[sync] lock held too long, owner=", (uint64_t)(int64_t)sync_owner[h]);
                        me1_log("[sync]   waiter=", (uint64_t)(int64_t)me);
                    }
                    if(lift_wait_concurrent()) {
                        uint64_t left=native_left(until);if(!left)return posix?60u:0x8002003cull;
                        int rc=hle_service_wait(activation,lift_cond_ensure(&sync_changed,&sync_cond_ready),left);
                        if(rc && rc!=ETIMEDOUT)return posix?22u:0x80020016ull;
                    } else hle_service_yield(activation);
                    if(!sync_used[h] || sync_generation[h]!=generation) return 0x80020016ull;
                }
                sync_owner[h] = me;
                sync_count[h]++;
                return 0;
            }
            if (str_eq(op, "MutexTrylock") || str_eq(op, "mutex_trylock")) {
                if (sync_owner[h] != SYNC_FREE && sync_owner[h] != me) return posix ? 16u : 0x80020010ull; /* EBUSY */
                sync_owner[h] = me;
                sync_count[h]++;
                return 0;
            }
            if (str_eq(op, "MutexUnlock") || str_eq(op, "mutex_unlock")) {
                if (sync_owner[h] != me) return posix ? 1u : 0x80020001ull;   /* EPERM */
                if (--sync_count[h] <= 0) { sync_count[h] = 0; sync_owner[h] = SYNC_FREE; sync_notify(); }
                return 0;
            }
            return 0;
        }
        /* condition variables: a sequence number; Signal == Broadcast (POSIX allows
         * spurious wake-ups, every caller re-checks its predicate) */
        if (str_eq(op, "CondSignal") || str_eq(op, "cond_signal") ||
            str_eq(op, "CondBroadcast") || str_eq(op, "cond_broadcast") ||
            str_eq(op, "CondSignalto")) {
            sync_count[h]++;
            sync_notify();
            cond_signals++;
            cond_log(str_pref(op, "CondB") || str_pref(op, "cond_b") ? "broadcast" : "signal",
                     rdi, me, ~0ull);
            return 0;
        }
        if (str_eq(op, "CondWait") || str_eq(op, "cond_wait") ||
            str_eq(op, "CondTimedwait") || str_eq(op, "cond_timedwait")) {
            int timed = str_eq(op, "CondTimedwait") || str_eq(op, "cond_timedwait");
            if (!rsi || !gok(rsi, 8)) return 0x80020016ull;
            uint64_t *mslot = (uint64_t *)(void *)(guest + rsi);
            int m = sync_handle(mslot, 0, 1);
            if (m < 0) return 0x80020016ull;
            uint64_t mutex_generation=sync_generation[m];
            int saved = sync_owner[m] == me ? sync_count[m] : 0;
            if(lift_wait_concurrent() && !saved)return posix?1u:0x80020001ull;
            uint64_t until=UINT64_MAX;
            if(lift_wait_concurrent() && timed){int bad=0;until=native_until(native_timeout_ns(posix,rdx,&bad));if(bad)return posix?22u:0x80020016ull;}
            if (saved) { sync_count[m] = 0; sync_owner[m] = SYNC_FREE; sync_notify(); }   /* release fully */
            int seq = sync_count[h];
#ifdef LIFT_WG_ENABLED
            lift_wg_predicate((uint64_t)seq);
#endif
            uint64_t res = 0;
            cond_waits++;
            cond_log(timed ? "timedwait" : "wait", rdi, me, rsi);
            for (unsigned spin = 0; sync_count[h] == seq; spin++) {
                /* timed waits: the timeout in usec is RDX (sce) - yields stand in for time */
                if (!lift_wait_concurrent() && timed && spin > 32) { res = posix ? 60u : 0x8002003cull; break; }
                if(lift_wait_concurrent()) {
                    uint64_t left=native_left(until);if(!left){res=posix?60u:0x8002003cull;break;}
                    int rc=hle_service_wait(activation,lift_cond_ensure(&sync_changed,&sync_cond_ready),left);
                    if(rc && rc!=ETIMEDOUT){res=posix?22u:0x80020016ull;break;}
                } else hle_service_yield(activation);
                if(!sync_used[h] || sync_generation[h]!=generation || !sync_used[m] || sync_generation[m]!=mutex_generation) return 0x80020016ull;
            }
            if(!sync_used[h] || sync_generation[h]!=generation || !sync_used[m] || sync_generation[m]!=mutex_generation) return 0x80020016ull;
            if (res) cond_timeouts++; else cond_wakes++;
            cond_log(res ? "timeout" : "wake", rdi, me, rsi);
            while (sync_owner[m] != SYNC_FREE && sync_owner[m] != me) {
                if(lift_wait_concurrent()) {
                    int rc=hle_service_wait(activation,lift_cond_ensure(&sync_changed,&sync_cond_ready),UINT64_MAX);
                    if(rc)return posix?22u:0x80020016ull;
                } else hle_service_yield(activation);
                if(!sync_used[m] || sync_generation[m]!=mutex_generation) return 0x80020016ull;
            }
            if (saved) { sync_owner[m] = me; sync_count[m] = saved; }
            return res;
        }
        return 0;
    }
    /* --- P-AUDIT (tools/audit_imports.py): libc/pthread/kernel imports that used to fall through --------
     * errno: FreeBSD's __error() returns an int*; the NULL it returned was dereferenced by the caller. */
    if (str_eq(name, "__error")) return LIBC_ERRNO_OFF;
    /* C stdio: no filesystem behind it (the game reads through FIOS / sceKernel*). Every open fails with ENOENT, so
     * no FILE* is ever handed out; only the pre-opened streams exist, and writes to them are discarded. */
    if (str_eq(name, "fopen") || str_eq(name, "freopen") || str_eq(name, "tmpfile")) {
        if (gok(LIBC_ERRNO_OFF, 4)) *(uint32_t *)(void *)(guest + LIBC_ERRNO_OFF) = 2;   /* ENOENT */
        return 0;
    }
    if (str_eq(name, "fwrite")) return rdx;                       /* (ptr, size, nmemb, stream): all items "written" */
    if (str_eq(name, "fread")) return 0;                          /* 0 items: EOF */
    if (str_eq(name, "fclose") || str_eq(name, "fflush") || str_eq(name, "rewind") || str_eq(name, "fwide") ||
        str_eq(name, "ferror") || str_eq(name, "clearerr") || str_eq(name, "setvbuf") || str_eq(name, "setbuf"))
        return 0;
    if (str_eq(name, "fseek") || str_eq(name, "fseeko") || str_eq(name, "ftell") || str_eq(name, "ftello") ||
        str_eq(name, "fgetc") || str_eq(name, "getc") || str_eq(name, "ungetc") || str_eq(name, "fgets"))
        return str_eq(name, "fgets") ? 0 : (uint64_t)-1;          /* -1 / EOF / NULL */
    if (str_eq(name, "feof")) return 1;
    if (str_eq(name, "fputc") || str_eq(name, "putc")) return rdi & 0xff;
    if (str_eq(name, "atexit")) return 0;                         /* handlers never run: the process is killed, not exited */
    /* pthread/kernel: the cooperative scheduler has no priorities, affinity or cancellation, so these succeed as
     * no-ops (attribute objects are never read back by the runtime). */
    if (str_eq(name, "scePthreadAttrGetstack") || str_eq(name, "pthread_attr_getstack") ||
        str_eq(name, "scePthreadAttrGetstackaddr")) {
        /* (attr, void **addr, size_t *size): the calling thread's guest stack. Slot i owns 1 MB at
         * 0x06000000 + i*0x100000 (threads.c); the main thread gets the 1 MB window around its RSP. */
        int slot = me1_current_slot();
        uint64_t base = slot >= 0 ? 0x06000000ull + (uint64_t)slot * 0x100000ull : (a[7] & ~0xFFFFFull);
        if (rsi && gok(rsi, 8)) *(uint64_t *)(void *)(guest + rsi) = base;
        if (!str_eq(name, "scePthreadAttrGetstackaddr") && rdx && gok(rdx, 8)) *(uint64_t *)(void *)(guest + rdx) = 0x100000ull;
        return 0;
    }
    if (str_pref(name, "scePthreadAttr") || str_pref(name, "pthread_attr_") ||
        str_pref(name, "scePthreadMutexattr") || str_pref(name, "pthread_mutexattr_") ||
        str_pref(name, "scePthreadCondattr") || str_pref(name, "pthread_condattr_") ||
        str_eq(name, "scePthreadSetaffinity") || str_eq(name, "scePthreadGetaffinity") ||
        str_eq(name, "scePthreadSetprio") || str_eq(name, "scePthreadGetprio") ||
        str_eq(name, "scePthreadSetschedparam") || str_eq(name, "scePthreadGetschedparam") ||
        str_eq(name, "pthread_setschedparam") || str_eq(name, "pthread_getschedparam") ||
        str_eq(name, "scePthreadRename") || str_eq(name, "scePthreadSetcancelstate") ||
        str_eq(name, "scePthreadCancel") || str_eq(name, "scePthreadKeyDelete"))
        return 0;
    if (str_eq(name, "scePthreadEqual") || str_eq(name, "pthread_equal")) return rdi == rsi;
    if (str_eq(name, "sceRandomGetRandomNumber")) {                /* (void *buf, size_t size): xorshift64 bytes, 0 = ok */
        if (!rsi || rsi > (1u << 20) || !gok(rdi, rsi)) return 0x80020016ull;   /* EINVAL */
        static uint64_t rs = 0x9e3779b97f4a7c15ull;
        for (uint64_t i = 0; i < rsi; i++) {
            rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
            guest[rdi + i] = (uint8_t)(rs >> 24);
        }
        return 0;
    }
    if (str_eq(name, "sceKernelCancelSema")) {                    /* (sema, setCount, int *pNumWaitThreads) */
        if (!me1_sema_cancel) return 0;
        int n = 0, rc = me1_sema_cancel((int)rdi, (int)(int32_t)rsi, &n);
        if (!rc && rdx && gok(rdx, 4)) __builtin_memcpy(guest + rdx, &n, 4);
        return (uint32_t)rc;
    }
    if (str_eq(name, "sceKernelIsProspero")) return 0;           /* bool, not an error code: this is a base PS4 */
    /* lift_dispatch.c routes DeleteSema to me1_sema_delete first; direct callers get the same result. */
    if (str_eq(name, "sceKernelDeleteSema")) return me1_sema_delete ? (me1_sema_delete((int)rdi) ? 0x80020003u : 0) : 0;

    /* No handler matched: the import has no implementation. Say so once and return something defined
     * (success for pthread attr/sched no-ops, ENOSYS for other sce* imports, 0/NULL for libc symbols)
     * instead of leaving RAX to whatever the caller had in it. */
    return unimpl_import(name);
}

static int has_printf(const char *n) {
 for(;*n;n++) if(str_pref(n,"printf")) return 1;
 return 0;
}
/* Verified bodies: guest-buffer operations, immutable constants and stateless libm.
 * gmtime/localtime, dialog/sysmodule/NP state are deliberately NOT exempt. */
static int service_reentrant(const char *n) {
 static const char *const names[]={"__error","fwrite","fread","fclose","fflush","rewind","fwide","ferror","clearerr","setvbuf","setbuf","fseek","fseeko","ftell","ftello","fgetc","getc","ungetc","fgets","feof","fputc","putc","strlen","strnlen","memcpy","memmove","memset","memcmp","strcmp","strncmp","strcpy","strncpy","wcslen","wcsnlen","wcsncpy","wcscpy","wcscmp","wcsncmp","wcschr","wcsrchr","wcsstr","wcscat","wcstok","_Towctrans","towctrans","towlower","towupper","_Iswctype","_Wctob","strchr","strrchr","memchr","strstr","strcat","strlcpy","strspn","strcspn","strcasecmp","strncasecmp","strtok_r","strtol","strtoll","strtoull","_Stoul","_Stoull","_WStoul","__cxa_pure_virtual","__cxa_deleted_virtual","__cxa_atexit","atexit","getpid","mktime","localtime_s","sceKernelGetDirectMemorySize","sceKernelGetProcessTimeCounterFrequency","sceKernelGetProcessTimeCounter","sceKernelGetProcessTime","sceKernelGettimeofday","sceKernelClockGettime","clock_gettime","sceKernelGetTscFrequency","sceKernelReadTsc","sceKernelIsNeoMode","sceKernelGetCpumode","sceKernelGetCurrentCpu","sceKernelIsProspero","time","gettimeofday","clock","sceRtcGetCurrentClock","sceRtcGetCurrentClockLocalTime","sceRtcGetDayOfWeek","sin","cos","tan","asin","acos","atan","exp","log","log10","sqrt","floor","round","trunc","atan2","pow","fmod","exp2","ceil","fabs","ldexp","frexp","modf","sincos","sinf","cosf","tanf","asinf","acosf","atanf","expf","logf","log10f","sqrtf","floorf","roundf","truncf","atan2f","powf","fmodf","exp2f","ceilf","fabsf","ldexpf","frexpf","modff","sincosf","__isnanf","__isfinitef","__isnan","__isfinite","atof","strtod","wcstod","strtof","abs","labs","llabs","scePthreadYield","sched_yield","sceKernelUsleep","usleep","sceKernelSleep","sleep","sceKernelNanosleep","nanosleep","qsort","_ZSt13_Execute_onceRSt9once_flagPFiPvS1_PS1_ES1_","sceKernelCreateSema","sceKernelSignalSema","sceKernelWaitSema","sceKernelPollSema","sceKernelCancelSema","sceKernelDeleteSema"};
 for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)if(str_eq(n,names[i]))return 1;
 return 0;
}
static LiftMutex *service_lock(const char *name) {
 if(!name) return 0;
#if ME1_IO_HLE_ROUTED
 /* The generated platform shim delegates these families to io_lock (rank 4).
  * The bare fallback still needs its misc lock when routing is absent. */
 if(str_eq(name,"localeconv") || str_pref(name,"scePad") || str_pref(name,"sceUserService") || str_pref(name,"sceAudioOut") || str_pref(name,"sceIme"))return 0;
#endif
 if(str_pref(name,"sceFios")) return &fios_lock;
 if(str_pref(name,"scePthreadMutex") || str_pref(name,"pthread_mutex_") ||
    str_pref(name,"scePthreadCond") || str_pref(name,"pthread_cond_") || str_pref(name,"__cxa_guard_")) return &sync_lock;
 if(str_pref(name,"sceKernel") && (str_eq(name,"sceKernelCreateEventFlag") || str_eq(name,"sceKernelDeleteEventFlag") || str_eq(name,"sceKernelSetEventFlag") || str_eq(name,"sceKernelClearEventFlag") || str_eq(name,"sceKernelPollEventFlag") || str_eq(name,"sceKernelWaitEventFlag") || str_eq(name,"sceKernelCancelEventFlag"))) return &evf_lock;
 if(str_eq(name,"rand") || str_eq(name,"srand") || str_eq(name,"sceRandomGetRandomNumber")) return &rng_lock;
 if(str_eq(name,"malloc") || str_eq(name,"calloc") || str_eq(name,"realloc") || str_eq(name,"free") || str_eq(name,"memalign") || str_eq(name,"aligned_alloc") || str_pref(name,"sceLibcMspace") || str_pref(name,"sceKernelAllocateDirect") || str_pref(name,"sceKernelMapDirect") || str_pref(name,"sceKernelMapNamedDirect") || str_eq(name,"sceKernelMapFlexibleMemory")) return &alloc_lock;
 if(has_printf(name) || str_eq(name,"puts") || str_eq(name,"fputs") || str_eq(name,"perror")) return &format_lock;
 if(str_eq(name,"_Getpctype") || str_eq(name,"_Getptolower") || str_eq(name,"_Getptoupper")) return &format_lock;
 if(str_eq(name,"sceKernelCreateEqueue") || str_eq(name,"sceKernelDeleteEqueue") || str_eq(name,"sceKernelWaitEqueue") || str_eq(name,"sceVideoOutAddFlipEvent") || str_eq(name,"sceVideoOutSetFlipRate")) return &bare_eq_lock;
 /* GNM pure packet writers or internally protected GNM/VO observation. Unhandled
  * names use unimpl_lock. EQ-specific VideoOut routes were selected above. */
 if(str_pref(name,"sceGnm") || str_pref(name,"sceVideoOut")) return 0;
 if(str_pref(name,"scePthread") || str_pref(name,"pthread_")) return 0;
 if(service_reentrant(name)) return 0;
 return &misc_service_lock;
}
static int service_can_block(const char *n) {
 return n && (str_eq(n,"qsort") || str_eq(n,"_ZSt13_Execute_onceRSt9once_flagPFiPvS1_PS1_ES1_") || str_eq(n,"__cxa_guard_acquire") || str_eq(n,"scePthreadJoin") || str_eq(n,"pthread_join") || str_eq(n,"sceKernelWaitSema") || str_eq(n,"sceKernelWaitEventFlag") || str_eq(n,"scePthreadMutexLock") || str_eq(n,"pthread_mutex_lock") || str_eq(n,"scePthreadMutexTimedlock") || str_eq(n,"pthread_mutex_timedlock") || str_eq(n,"scePthreadCondWait") || str_eq(n,"pthread_cond_wait") || str_eq(n,"scePthreadCondTimedwait") || str_eq(n,"pthread_cond_timedwait") || str_eq(n,"sceKernelUsleep") || str_eq(n,"usleep") || str_eq(n,"sceKernelSleep") || str_eq(n,"sleep") || str_eq(n,"sceKernelNanosleep") || str_eq(n,"nanosleep"));
}
uint64_t hle_dispatch_frame(const char *name,const uint64_t *args,LiftHleResult *result) {
 if(service_can_block(name)) lift_sync_assert_unlocked();
#ifdef LIFT_WG_ENABLED
 LiftWgFrame wg_frame;uint64_t wg_ret=0;if(gok(args[7],8))memcpy(&wg_ret,guest+args[7],8);lift_wg_enter(name,args,wg_ret,&wg_frame);
#endif
 HleServiceActivation activation={service_lock(name)};
 if(activation.lock) lift_mutex_lock(activation.lock);
 uint64_t value=hle_dispatch_body(name,args,result,&activation);
 if(activation.lock) lift_mutex_unlock(activation.lock);
#ifdef LIFT_WG_ENABLED
 lift_wg_leave(&wg_frame);
#endif
 return value;
}
static uint64_t hle_dispatch_same(HleServiceActivation *activation,const char *name,const uint64_t *args) {
 LiftHleResult result={0};
 if(activation->lock && service_lock(name)==activation->lock) {
  lift_mutex_service_enter(activation->lock);
  uint64_t value=hle_dispatch_body(name,args,&result,activation);
  lift_mutex_service_leave(activation->lock);return value;
 }
 return hle_dispatch_frame(name,args,&result);
}
void me1_equeue_signal(uint64_t eq) { lift_mutex_lock(&bare_eq_lock);equeue_signal_locked(eq);lift_mutex_unlock(&bare_eq_lock); }
void me1_equeue_signal_flip(int32_t handle,uint64_t arg) { lift_mutex_lock(&bare_eq_lock);equeue_signal_flip_locked(handle,arg);lift_mutex_unlock(&bare_eq_lock); }

uint64_t hle_dispatch(const char *name,const uint64_t *a) {
    LiftHleResult local={0};return hle_dispatch_frame(name,a,&local);
}

#ifdef LIFT_WG_ENABLED
#include <unistd.h>
/* Each domain is sampled under its own try-lock. There is no global snapshot
 * and no diagnostic acquisition waits on a potentially deadlocked owner. */
static void wg_sync_handle(int slot,uint64_t addr,int cond,uint64_t expected){
 uint64_t word=0;if(!gok(addr,8)){dprintf(1,"WG_SYNC slot=%d address=0x%llx invalid=1\n",slot,(unsigned long long)addr);return;}
 memcpy(&word,guest+addr,8);int h=(int)(word&0xffff);
 if((word&0xffff000000000000ull)!=SYNC_TAG || h<=0 || h>=SYNC_MAX){dprintf(1,"WG_SYNC slot=%d address=0x%llx unallocated=1 word=0x%llx\n",slot,(unsigned long long)addr,(unsigned long long)word);return;}
 if(cond)dprintf(1,"WG_COND slot=%d address=0x%llx handle=%d used=%d generation=%llu expected_seq=%llu current_seq=%d predicate_seq_changed=%d owner=none\n",slot,(unsigned long long)addr,h,sync_used[h],(unsigned long long)sync_generation[h],(unsigned long long)expected,sync_count[h],sync_count[h]!=(int)expected);
 else dprintf(1,"WG_MUTEX slot=%d address=0x%llx handle=%d used=%d generation=%llu owner_slot=%d recursive_count=%d predicate_free_or_self=%d\n",slot,(unsigned long long)addr,h,sync_used[h],(unsigned long long)sync_generation[h],sync_owner[h],sync_count[h],sync_owner[h]==SYNC_FREE || sync_owner[h]==slot);
}
void me1_wg_dump_hle(void){
 if(lift_mutex_try_lock(&sync_lock)){
  for(int slot=-1;slot<48;slot++){LiftWgSnapshot x;if(!lift_wg_read(slot,&x) || !x.active || !x.name)continue;const char *n=(const char*)(uintptr_t)x.name;
   if(str_pref(n,"scePthreadMutex") || str_pref(n,"pthread_mutex_"))wg_sync_handle(slot,x.args[0],0,0);
   if(str_pref(n,"scePthreadCond") || str_pref(n,"pthread_cond_")){wg_sync_handle(slot,x.args[0],1,x.predicate);wg_sync_handle(slot,x.args[1],0,0);}
  }lift_mutex_unlock(&sync_lock);
 }else dprintf(1,"WG_DOMAIN name=sync snapshot=busy native_owner_tid=%llu\n",(unsigned long long)lift_wg_owner(&sync_lock));
 if(lift_mutex_try_lock(&evf_lock)){
  for(int slot=-1;slot<48;slot++){LiftWgSnapshot x;if(!lift_wg_read(slot,&x) || !x.active || !x.name)continue;const char *n=(const char*)(uintptr_t)x.name;if(!str_eq(n,"sceKernelWaitEventFlag"))continue;
   int h=(int)x.args[0]-1;if(h>=0 && h<64){uint64_t pat=x.args[1],mode=x.args[2],bits=evf_bits[h];dprintf(1,"WG_EVF slot=%d handle=%llu used=%d generation=%llu bits=0x%llx pattern=0x%llx mode=0x%llx predicate=%d owner=none\n",slot,(unsigned long long)x.args[0],evf_used[h],(unsigned long long)evf_generation[h],(unsigned long long)bits,(unsigned long long)pat,(unsigned long long)mode,(mode&1)?((bits&pat)==pat):((bits&pat)!=0));}
  }lift_mutex_unlock(&evf_lock);
 }else dprintf(1,"WG_DOMAIN name=evf snapshot=busy native_owner_tid=%llu\n",(unsigned long long)lift_wg_owner(&evf_lock));
 /* Inspect the guest polling object identified in the previous diagnostic.
  * Raw values only: the virtual predicate's implementation is resolved offline. */
 for(int slot=-1;slot<48;slot++){LiftWgSnapshot x;if(!lift_wg_read(slot,&x) || x.args[7]!=0x6da477 || !gok(x.args[6],0xc8))continue;
  uint64_t obj=x.args[6],vt=0,fn=0;uint32_t a8,ac,b4;memcpy(&vt,guest+obj,8);if(gok(vt+0x88,8))memcpy(&fn,guest+vt+0x88,8);memcpy(&a8,guest+obj+0xa8,4);memcpy(&ac,guest+obj+0xac,4);memcpy(&b4,guest+obj+0xb4,4);
  dprintf(1,"WG_GUEST_POLL slot=%d object=0x%llx vtable=0x%llx predicate_fn=0x%llx a8=%u ac=%u b4=%u sampled_without_guest_lock=1\n",slot,(unsigned long long)obj,(unsigned long long)vt,(unsigned long long)fn,a8,ac,b4);
 }
}
#endif
