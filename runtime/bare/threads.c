/* Cooperative threads (fibers) for the bare-metal runtime.
 *
 * The game launches a worker and waits for a flag it sets (observed in `_fn_0x25570`: a global
 * is set to -1, a thread is launched, then `while (flag == -1) sceKernelUsleep(100)`). With no
 * scheduler that wait never ends, so threads are scheduled explicitly: every guest thread owns
 * a host stack and a guest stack, and blocking HLE calls hand over to the next runnable thread.
 *
 * Guest memory used here (inside the 256 MB guest window):
 *   0x06000000 + i*0x100000   guest stack of thread i (1 MB each)
 *   tls_base   + i*0x200      TLS/TCB block of thread i
 */
#include <stdint.h>
#include <stddef.h>

#define GUEST_SIZE_D 0x80000000u
#define THREAD_MAX 48   /* P-D36: 16 ran out (finished threads never freed their slot) */
#define HOST_STACK_SIZE (256u * 1024u)
#define GUEST_STACK_SIZE 0x100000u
#define GUEST_STACK_BASE 0x06000000u
#define TLS_BLOCK 0x200u

enum { TH_FREE = 0, TH_RUNNABLE = 1, TH_RUNNING = 2, TH_DONE = 3 };

typedef struct {
    uint64_t gpr[12]; /* x19..x30 at 0..87 */
    uint64_t sp;      /* 96: host stack pointer */
    uint64_t nzcv;    /* 104 */
    uint64_t vec[64]; /* 112: q0..q31 */
    uint64_t fpcr;    /* 624 */
    uint64_t fpsr;    /* 632 */
} ThreadCtx;
_Static_assert(offsetof(ThreadCtx, sp)==96, "stack ABI");
_Static_assert(offsetof(ThreadCtx, nzcv)==104, "nzcv ABI");
_Static_assert(offsetof(ThreadCtx, vec)==112, "vector ABI");
_Static_assert(offsetof(ThreadCtx, fpcr)==624, "fpcr ABI");
_Static_assert(offsetof(ThreadCtx, fpsr)==632, "fpsr ABI");
_Static_assert(sizeof(ThreadCtx)==640, "context ABI");

typedef struct Thread {
    ThreadCtx ctx;
    uint64_t guest_fn;
    uint64_t guest_arg;
    uint64_t guest_sp;
    uint64_t tls_off;
    int state;
    int detached;
    uint64_t result;
    char host_stack[HOST_STACK_SIZE] __attribute__((aligned(16)));
} Thread;

extern void ctx_switch(ThreadCtx *from, ThreadCtx *to);
extern uint64_t call_guest_thread(uint64_t fn, uint64_t base, uint64_t sp, uint64_t fs,
                                  uint64_t arg);

extern void *recomp_lookup_guest(uint64_t rip);
extern void me1_log(const char *s, uint64_t v);

static Thread g_threads[THREAD_MAX];
static ThreadCtx g_main_ctx;
static uint8_t *g_guest;
static uint64_t g_tls_base;
static int g_started;
static int g_current_idx = -1;   /* -1 = main thread */
static int g_main_state = TH_RUNNING; /* main thread is schedulable too */

/* One-second diagnostic accounting. The dispatch hook records guest target blocks. */
static uint64_t diag_last_block[THREAD_MAX + 1];
static uint64_t diag_blocks[THREAD_MAX + 1], diag_changed[THREAD_MAX + 1], diag_repeat[THREAD_MAX + 1];
static uint64_t diag_prev_blocks[THREAD_MAX + 1], diag_prev_changed[THREAD_MAX + 1], diag_prev_repeat[THREAD_MAX + 1];
static uint8_t diag_kind[THREAD_MAX + 1];
static uint64_t diag_global_blocks, diag_samples;
static uint64_t diag_top_block[32], diag_top_count[32];

void me1_diag_block(uint64_t block) {
    int s = g_current_idx < 0 ? THREAD_MAX : g_current_idx;
    if (s < 0 || s > THREAD_MAX) return;
    diag_global_blocks++; diag_blocks[s]++;
    if (diag_last_block[s] == block) diag_repeat[s]++;
    else { if (diag_last_block[s]) diag_changed[s]++; diag_last_block[s] = block; }
    for (unsigned i = 0; i < 32; i++) {
        if (diag_top_block[i] == block) { diag_top_count[i]++; return; }
        if (!diag_top_block[i]) { diag_top_block[i] = block; diag_top_count[i] = 1; return; }
    }
}

void me1_diag_sample(uint64_t host_pc) {
    diag_samples++;
    me1_log("[threads60] sec=", diag_samples);
    me1_log("[threads60] host_pc=", host_pc);
    me1_log("[threads60] global_blocks=", diag_global_blocks);
    for (int i = -1; i < THREAD_MAX; i++) {
        int s = i < 0 ? THREAD_MAX : i;
        if ((i < 0 ? g_main_state : g_threads[i].state) == TH_FREE) continue;
        me1_log("[threads60] slot=", (uint64_t)(i < 0 ? 0xffff : i));
        me1_log("[threads60] state=", (uint64_t)(i < 0 ? g_main_state : g_threads[i].state));
        me1_log("[threads60] block=", diag_last_block[s]);
        me1_log("[threads60] blocks_delta=", diag_blocks[s] - diag_prev_blocks[s]);
        me1_log("[threads60] changed_delta=", diag_changed[s] - diag_prev_changed[s]);
        me1_log("[threads60] repeat_delta=", diag_repeat[s] - diag_prev_repeat[s]);
        diag_prev_blocks[s] = diag_blocks[s]; diag_prev_changed[s] = diag_changed[s]; diag_prev_repeat[s] = diag_repeat[s];
    }
    for (unsigned rank = 0; rank < 5; rank++) {
        unsigned bi = 0; for (unsigned i = 1; i < 32; i++) if (diag_top_count[i] > diag_top_count[bi]) bi = i;
        if (!diag_top_count[bi]) break;
        me1_log("[threads60] top_block=", diag_top_block[bi]);
        me1_log("[threads60] top_count=", diag_top_count[bi]);
        diag_top_count[bi] = 0;
    }
}

void me1_yield(void);

void me1_threads_init(uint8_t *guest, uint64_t tls_base) {
    g_guest = guest;
    g_tls_base = tls_base;
    g_started = 1;
    g_current_idx = -1;
    for (int i = 0; i < THREAD_MAX; i++) g_threads[i].state = TH_FREE;
}

static ThreadCtx *slot_ctx(int idx) {
    return idx < 0 ? &g_main_ctx : &g_threads[idx].ctx;
}

static int current_slot(void) { return g_current_idx; }

/* First code a thread runs: it is entered by ctx_switch's `ret` (x30 = thread_start). */
static void thread_start(void) {
    Thread *t = &g_threads[g_current_idx];
    extern void me1_log(const char *s, uint64_t v);
    me1_log("[thr] start slot=", (uint64_t)g_current_idx);
    t->state = TH_RUNNING;
    /* guest_fn is a guest offset: resolve it to the recompiled host function first. */
    uint64_t host_fn = (uint64_t)(uintptr_t)recomp_lookup_guest(t->guest_fn);
    if (host_fn)
        t->result = call_guest_thread(host_fn, (uint64_t)(uintptr_t)g_guest, t->guest_sp,
                                      t->tls_off, t->guest_arg);
    /* a detached thread frees its slot; a joinable one waits for scePthreadJoin */
    t->state = t->detached ? TH_FREE : TH_DONE;
    me1_log("[thr] done slot=", (uint64_t)g_current_idx);
    for (;;) {
        me1_yield();
    }
}

/* in_irq[slot + 1]: the thread is suspended inside the timer IRQ handler (preempted) and
 * must resume with IRQs masked until its eret; cooperative threads resume unmasked. */
static int in_irq[THREAD_MAX + 1];
void me1_irq_mark(int on) { in_irq[g_current_idx + 1] = on; }
int me1_preempt_enabled;

void me1_yield(void) {
    if (!g_started) return;
    int cur = g_current_idx;

    /* Round-robin over the main slot (-1) and the thread slots, starting after the current
     * one (P-D36: the old order always went back to main, and from main always to the
     * lowest runnable slot, so higher slots could starve). */
    int next = -2;
    for (int k = 1; k <= THREAD_MAX + 1; k++) {
        int c = ((cur + 1 + k) % (THREAD_MAX + 1)) - 1;   /* cycles -1, 0 .. THREAD_MAX-1 */
        if (c == cur) continue;
        if (c == -1 ? g_main_state == TH_RUNNABLE : g_threads[c].state == TH_RUNNABLE) { next = c; break; }
    }
    if (next == -2) return;

    if (cur == -1) g_main_state = TH_RUNNABLE;
    else if (g_threads[cur].state == TH_RUNNING) g_threads[cur].state = TH_RUNNABLE;
    if (next == -1) g_main_state = TH_RUNNING;
    else g_threads[next].state = TH_RUNNING;

    g_current_idx = next;
    ctx_switch(slot_ctx(cur), slot_ctx(next));
    /* back on this thread: restore its interrupt state */
    if (me1_preempt_enabled) {
        if (in_irq[g_current_idx + 1]) __asm__ volatile("msr daifset, #2" ::: "memory");
        else __asm__ volatile("msr daifclr, #2" ::: "memory");
    }
}
/* Switch straight to a specific runnable thread (used right after creating one: a guest
 * spin loop would otherwise keep the CPU and the new worker would never start). */
void me1_switch_to(int idx) {
    int cur = g_current_idx;
    if (!g_started || idx < 0 || idx >= THREAD_MAX) return;
    if (g_threads[idx].state != TH_RUNNABLE) return;
    if (cur == -1) g_main_state = TH_RUNNABLE;
    else if (g_threads[cur].state == TH_RUNNING) g_threads[cur].state = TH_RUNNABLE;
    g_threads[idx].state = TH_RUNNING;
    g_current_idx = idx;
    ctx_switch(slot_ctx(cur), &g_threads[idx].ctx);
    if (me1_preempt_enabled) {
        if (in_irq[g_current_idx + 1]) __asm__ volatile("msr daifset, #2" ::: "memory");
        else __asm__ volatile("msr daifclr, #2" ::: "memory");
    }
}

int me1_thread_create(uint64_t fn, uint64_t arg) {
    if (!g_started) return -1;
    for (int i = 0; i < THREAD_MAX; i++) {
        Thread *t = &g_threads[i];
        if (t->state != TH_FREE) continue;
        uint64_t gsp = GUEST_STACK_BASE + (uint64_t)i * GUEST_STACK_SIZE + GUEST_STACK_SIZE - 0x200;
        /* slot i uses TLS block i + 1: block 0 is the main thread's TCB (TLS_OFF) */
        uint64_t tls = g_tls_base + (uint64_t)(i + 1) * TLS_BLOCK;
        if (gsp + 0x1000 > GUEST_SIZE_D || tls + 0x400 > GUEST_SIZE_D) return -1;

        for (uint64_t k = 0; k < TLS_BLOCK; k++) g_guest[tls + k] = 0;
        *(uint64_t *)(void *)(g_guest + tls + 0x70) = tls; /* TCB context slot */

        for (size_t k = 0; k < sizeof(t->ctx); k++) ((uint8_t *)&t->ctx)[k] = 0;
        t->guest_fn = fn;
        t->guest_arg = arg;
        t->guest_sp = gsp;
        t->tls_off = tls;
        t->result = 0;
        t->detached = 0;
        t->ctx.gpr[11] = (uint64_t)(uintptr_t)thread_start;         /* x30: first instruction */
        t->ctx.sp = (uint64_t)(uintptr_t)(t->host_stack + HOST_STACK_SIZE - 16);
        t->ctx.gpr[8] = tls;                                        /* x27: FS/TLS base */
        t->ctx.gpr[9] = (uint64_t)(uintptr_t)g_guest;               /* x28: guest memory base */
        t->state = TH_RUNNABLE;
        me1_log("[thr] created slot=", (uint64_t)i);
        me1_log("[thr]   fn=", fn);
        return i;
    }
    return -1;
}

int me1_thread_join(int idx) {
    if (idx < 0 || idx >= THREAD_MAX) return -1;
    Thread *t = &g_threads[idx];
    int guard = 0;
    while (t->state != TH_DONE) {
        if (++guard > 100000) break;  /* avoid an infinite wait if the worker never finishes */
        me1_yield();
        if (t->state == TH_RUNNABLE || t->state == TH_DONE) continue;
        /* Target is running; yield again to give it time. */
    }
    int rc = (int)t->result;
    t->state = TH_FREE;
    return rc;
}

int me1_thread_detach(int idx) {
    if (idx < 0 || idx >= THREAD_MAX) return -1;
    /* The thread keeps running; it is reclaimed when it finishes. */
    if (g_threads[idx].state == TH_DONE) g_threads[idx].state = TH_FREE;
    else g_threads[idx].detached = 1;
    return 0;
}

int me1_current_slot(void) { return g_current_idx; }
int me1_thread_count(void);

/* Diagnostic-only snapshot: states are FREE/RUNNABLE/RUNNING/DONE. */
void me1_thread_diag(void) {
    me1_log("[thrdiag] current=", (uint64_t)(g_current_idx < 0 ? 0xffff : g_current_idx));
    me1_log("[thrdiag] count=", (uint64_t)me1_thread_count());
    for (int i = 0; i < THREAD_MAX; i++)
        if (g_threads[i].state != TH_FREE)
            me1_log("[thrdiag] slot_state=", (uint64_t)(((unsigned)i << 8) | (unsigned)g_threads[i].state));
    for (int i = 0; i < THREAD_MAX; i++)
        if (g_threads[i].state != TH_FREE)
            me1_log("[thrdiag] slot_fn=", ((uint64_t)i << 48) | (g_threads[i].guest_fn & 0xffffffffffffull));
    me1_log("[thrdiag] main_state=", (uint64_t)g_main_state);
}

/* ---- TLS keys (scePthreadKeyCreate / SetSpecific / Getspecific) ---------------- */
#define KEY_MAX 64
static uint64_t g_tls_values[THREAD_MAX + 1][KEY_MAX];  /* slot THREAD_MAX = main (-1) */
static int g_key_next = 1;

int me1_key_create(void) {
    if (g_key_next >= KEY_MAX) return -1;
    return g_key_next++;
}

void me1_key_set(int key, uint64_t value) {
    int slot = g_current_idx < 0 ? THREAD_MAX : g_current_idx;
    if (key > 0 && key < KEY_MAX) g_tls_values[slot][key] = value;
}

uint64_t me1_key_get(int key) {
    int slot = g_current_idx < 0 ? THREAD_MAX : g_current_idx;
    return (key > 0 && key < KEY_MAX) ? g_tls_values[slot][key] : 0;
}

/* ---- semaphores (sceKernelCreateSema / SignalSema / WaitSema) ------------------ */
#define SEMA_MAX 64
static struct { int count; int used; } g_semas[SEMA_MAX];

int me1_sema_create(int initial) {
    for (int i = 1; i < SEMA_MAX; i++) {
        if (g_semas[i].used) continue;
        g_semas[i].used = 1;
        g_semas[i].count = initial;
        return i;
    }
    return -1;
}

int me1_sema_signal(int id) {
    if (id <= 0 || id >= SEMA_MAX || !g_semas[id].used) return -1;
    g_semas[id].count++;
    return 0;
}

/* Wait: consume a token if there is one, otherwise let other threads run and retry.
 * Never blocks forever: if nothing can ever signal it, returning is safer than hanging. */
int me1_sema_wait(int id, int tries) {
    if (id <= 0 || id >= SEMA_MAX || !g_semas[id].used) return -1;
    for (int k = 0; k < tries; k++) {
        if (g_semas[id].count > 0) {
            g_semas[id].count--;
            return 0;
        }
        me1_yield();
    }
    return 0;
}

int me1_thread_count(void) {
    int n = 0;
    for (int i = 0; i < THREAD_MAX; i++)
        if (g_threads[i].state != TH_FREE) n++;
    return n;
}
