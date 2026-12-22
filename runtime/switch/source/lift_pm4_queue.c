/* Cooperative PM4 queue for the platform walker.  Queue ordering and the IB frame stack
 * follow out/lift/runtime/modules/libSceGnmDriver/ps4_gnm_metal.mm (GfxSubmit / GfxStream).
 * The guest thread never blocks on a host primitive. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "lift_pm4_queue.h"
#include "lift_sync.h"
static LiftMutex g_pm4_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_PM4);
#include "label_access.h"
extern void lift_render_note_pm4(uint64_t addr, uint32_t dwords) __attribute__((weak));   /* lift_render_job.c */
#ifdef LIFT_PM4_TEST
extern uint8_t *guest;
#define PM4_GUEST_SIZE (64u * 1024u * 1024u)
extern uint64_t lift_pm4_test_now_ns(void);
#else
#include "lift_guest_arena.h"
#define PM4_GUEST_SIZE LIFT_GUEST_SIZE
#endif
extern void me1_yield(void);
extern int me1_has_runnable_other(void);
#if OVERLAP_TRACE
extern uint64_t lift_overlap_trace_main_begin(void);
extern void lift_overlap_trace_pm4(uint64_t start, int label);
#endif
extern int lift_videoout_label_pending(uint64_t address);
extern void lift_pm4_execute_packet(uint64_t address, uint64_t dwords);
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
extern int lift_c2_early_flip_active(void) __attribute__((weak));
static uint64_t c2_waits_skipped;
#endif
#define FRAME_MAX 5u
#define PM4_WAIT 0x3cu
#define PM4_IB 0x3fu
#define NS_MS 1000000ull

typedef struct { uint64_t addr; uint32_t count, pc; } Frame;
typedef struct Job { Frame frames[FRAME_MAX]; unsigned depth; uint64_t started; int waiting; struct Job *next;
#if ME1_FASE0_DIAG
    uint64_t fase0_submit_ns;
#endif
} Job;
#if ME1_FASE0_DIAG
extern uint64_t lift_fase0_producer_queue_time(void);
extern void lift_fase0_producer_ib(uint64_t address, uint64_t bytes, uint64_t submit_ns);
#endif
static Job *head, *tail;
static int pumping;
static uint64_t now_ns(void) {
#ifdef LIFT_PM4_TEST
    return lift_pm4_test_now_ns();
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}
static int valid(uint64_t p, uint64_t n) { return p && p < PM4_GUEST_SIZE && n <= PM4_GUEST_SIZE - p; }
static uint32_t word(uint64_t p) { uint32_t v; memcpy(&v, guest + p, 4); return v; }
static int condition(unsigned fn, uint32_t v, uint32_t ref) {
    switch (fn) { case 1:return v<ref; case 2:return v<=ref; case 3:return v==ref;
    case 4:return v!=ref; case 5:return v>=ref; case 6:return v>ref; default:return 1; }
}
static int wait_ready(uint64_t packet, uint32_t n, uint64_t *poll) {
    if (n < 5) return 1;
    uint32_t control = word(packet + 4), low = word(packet + 8), high = word(packet + 12);
    if (!(control & 0x10)) return 1; /* register waits are not modelled */
    uint64_t addr = ((uint64_t)(high & 0xffffu) << 32) | (low & ~3u);
    *poll = addr;
    if (!valid(addr, 4)) { fprintf(stderr, "[pm4] invalid WAIT_REG_MEM address=0x%llx\n", (unsigned long long)addr); return 1; }
    uint32_t value = label_load32_acquire(guest + addr);
    /* POLL_ADDRESS_LO[1:0] selects byte swap (AMD PM4 WAIT_REG_MEM). */
    switch (low & 3u) {
    case 1: value = ((value & 0x00ff00ffu) << 8) | ((value & 0xff00ff00u) >> 8); break;
    case 2: value = __builtin_bswap32(value); break;
    case 3: value = (value << 16) | (value >> 16); break;
    default: break;
    }
    return condition(control & 7u, value & word(packet + 20), word(packet + 16));
}
#ifdef ME1_PM4_BATCH
static int batchable(uint32_t header) {
    if (header >> 30 != 3) return 0;
    /* These packets only update diagnostics or counters in the GNM walker.
     * Keep memory writes, events, and unrecognized opcodes on the single-packet path. */
    switch ((header >> 8) & 0xff) {
    case 0x10: /* NOP */
    case 0x15: /* DISPATCH_DIRECT */
    case 0x16: /* DISPATCH_INDIRECT */
    case 0x24: /* DRAW_INDIRECT */
    case 0x25: /* DRAW_INDEX_INDIRECT */
    case 0x27: /* DRAW_INDEX_2 */
    case 0x2d: /* DRAW_INDEX_AUTO */
    case 0x35: /* DRAW_INDEX_OFFSET_2 */
    case 0x69: /* SET_CONTEXT_REG */
    case 0x76: /* SET_SH_REG */
    case 0x79: /* SET_UCONFIG_REG */
        return 1;
    default:
        return 0;
    }
}

static uint32_t batch_dwords(const Frame *f, uint64_t p, uint32_t first_dwords) {
    uint32_t span = first_dwords;
    uint32_t remaining = f->count - f->pc;
    while (span < remaining) {
        uint64_t next = p + 4ull * span;
        if (!valid(next, 4)) break;
        uint32_t header = word(next);
        if (!batchable(header)) break;
        uint32_t dwords = ((header >> 16) & 0x3fff) + 2;
        if (dwords > remaining - span || !valid(next, 4ull * dwords)) break;
        span += dwords;
    }
    return span;
}
#endif
#ifdef ME1_PM4_BATCH_LOCKS
static uint32_t batch_locks_dwords(const Frame *f, uint64_t p, uint32_t first_dwords) {
    uint32_t span = first_dwords;
    uint32_t remaining = f->count - f->pc;
    while (span < remaining) {
        uint64_t next = p + 4ull * span;
        if (!valid(next, 4)) break;
        uint32_t header = word(next);
        uint32_t type = header >> 30;
        if (type == 2) {
            span += 1;
            continue;
        }
        if (type != 3) break;
        uint32_t op = (header >> 8) & 0xff;
        if (op == PM4_WAIT || op == PM4_IB) break;
        uint32_t dwords = ((header >> 16) & 0x3fff) + 2;
        if (dwords > remaining - span || !valid(next, 4ull * dwords)) break;
        span += dwords;
    }
    return span;
}
#endif

/* Called by Submit, a released flip label, and the cooperative scheduler. */
void lift_pm4_resume(void) {
    lift_mutex_lock(&g_pm4_lock);
    if (pumping) { lift_mutex_unlock(&g_pm4_lock); return; }
    pumping = 1;
    while (head) {
        Job *job = head;
        if (!job->depth) { head = job->next; if (!head) tail = NULL; free(job); continue; }
        Frame *f = &job->frames[job->depth - 1];
        if (f->pc >= f->count) { job->depth--; continue; }
        uint64_t p = f->addr + 4ull * f->pc;
        if (!valid(p, 4)) { job->depth = 0; continue; }
        uint32_t header = word(p), type = header >> 30;
        if (type == 2) { f->pc++; continue; }
        if (type != 3) {
            job->depth=0;
            lift_mutex_unlock(&g_pm4_lock); lift_sync_assert_unlocked();
            lift_pm4_execute_packet(p,1);
            lift_mutex_lock(&g_pm4_lock); continue;
        }
        uint32_t n = ((header >> 16) & 0x3fff) + 1, op = (header >> 8) & 0xff;
        if (n + 1 > f->count - f->pc || !valid(p, 4ull * (n + 1))) { job->depth = 0; continue; }
        if (op == PM4_WAIT) {
            uint64_t addr = 0;
            if (!wait_ready(p, n, &addr)) {
                uint64_t now = now_ns();
                int flip = lift_videoout_label_pending(addr);
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                /* With C2 active this walk publishes no label (gnm_driver.c): the translator does,
                 * and it runs this same WAIT_REG_MEM in FIFO order. Waiting here only holds the
                 * guest render thread until the CP catches up (~9 ms/frame, p434). */
                if (!flip && lift_c2_early_flip_active && lift_c2_early_flip_active()) {
                    if (c2_waits_skipped < 8 || (c2_waits_skipped & 4095) == 0)
                        fprintf(stderr, "[pm4] c2 wait left to the CP n=%llu addr=0x%llx value=0x%x ref=0x%x\n",
                                (unsigned long long)c2_waits_skipped, (unsigned long long)addr,
                                valid(addr, 4) ? word(addr) : 0u, word(p + 16));
                    c2_waits_skipped++;
                    job->waiting = 0;
                    f->pc += n + 1;
                    continue;
                }
#endif
                if (!job->waiting) { job->started = now; job->waiting = 1; }
                uint64_t limit = (flip ? 2000ull : 50ull) * NS_MS;
                if (now - job->started < limit) {
                    if (flip && (lift_wait_concurrent() || me1_has_runnable_other())) break;
#if OVERLAP_TRACE
                    const uint64_t trace_start = lift_overlap_trace_main_begin();
#endif
                    lift_mutex_unlock(&g_pm4_lock); lift_sync_assert_unlocked();
                    me1_yield();
                    lift_mutex_lock(&g_pm4_lock);
#if OVERLAP_TRACE
                    lift_overlap_trace_pm4(trace_start, flip);
#endif
                    continue;
                }
                fprintf(stderr, "[pm4] WAIT_REG_MEM timeout addr=0x%llx pc=0x%llx\n", (unsigned long long)addr, (unsigned long long)p);
            }
            job->waiting = 0;
            f->pc += n + 1;
        } else if (op == PM4_IB && n >= 3) {
            uint64_t child = word(p + 4) | ((uint64_t)(word(p + 8) & 0xffffu) << 32);
            uint32_t words = word(p + 12) & 0xfffffu;
            f->pc += n + 1;
            if (job->depth < FRAME_MAX && valid(child, 4ull * words)) {
#if ME1_FASE0_DIAG
                lift_fase0_producer_ib(child, 4ull * words, job->fase0_submit_ns);
#endif
                job->frames[job->depth++] = (Frame){child, words, 0};
            }
        } else {
            uint32_t dwords = n + 1;
#ifdef ME1_PM4_BATCH_LOCKS
            dwords = batch_locks_dwords(f, p, dwords);
#elif defined(ME1_PM4_BATCH)
            if (batchable(header)) dwords = batch_dwords(f, p, dwords);
#endif
            f->pc += dwords;
            lift_mutex_unlock(&g_pm4_lock); lift_sync_assert_unlocked();
            lift_pm4_execute_packet(p, dwords);
            lift_mutex_lock(&g_pm4_lock);
        }
    }
    pumping = 0;
    lift_mutex_unlock(&g_pm4_lock);
}
int lift_pm4_batch_prepare(LiftPm4Batch *batch, uint64_t addr, uint32_t dwords) {
    if (!valid(addr, 4ull * dwords)) return -1;
    Job *j = calloc(1, sizeof *j);
    if (!j) { fprintf(stderr, "[pm4] cannot allocate queued submit\n"); return -1; }
    j->depth = 1; j->frames[0] = (Frame){addr, dwords, 0};
#if ME1_FASE0_DIAG
    j->fase0_submit_ns = lift_fase0_producer_queue_time();
#endif
    if (batch->tail) ((Job *)batch->tail)->next = j; else batch->head = j;
    batch->tail = j;
    return 0;
}
void lift_pm4_batch_discard(LiftPm4Batch *batch) {
    Job *j = batch->head;
    while (j) { Job *next = j->next; free(j); j = next; }
    batch->head = batch->tail = NULL;
}
void lift_pm4_batch_commit_next(LiftPm4Batch *batch) {
    Job *j = batch->head;
    if (!j) return;
    batch->head = j->next;
    if (!batch->head) batch->tail = NULL;
    j->next = NULL;
    if (lift_render_note_pm4) lift_render_note_pm4(j->frames[0].addr, j->frames[0].count);   /* render job ring */
    lift_pm4_resume();
    lift_mutex_lock(&g_pm4_lock);
    if (tail) tail->next = j; else head = j;
    tail = j;
    lift_mutex_unlock(&g_pm4_lock);
    lift_pm4_resume();
}
int lift_pm4_enqueue(uint64_t addr, uint32_t dwords) {
    LiftPm4Batch batch = {0};
    if (lift_pm4_batch_prepare(&batch, addr, dwords)) return -1;
    lift_pm4_batch_commit_next(&batch);
    return 0;
}
