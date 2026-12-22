/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "lift_videocore_invalidate.h"
#include "lift_sync_fast.h"

#ifndef LIFT_DIAG_MEMCPY_HIST
#define LIFT_DIAG_MEMCPY_HIST 0
#endif

#define FAST_GUEST_SIZE UINT64_C(0xe0000000)

extern int me1_current_slot(void) __attribute__((weak));

#if LIFT_VC_INVAL_TLS_COALESCE
#ifdef LIFT_VIDEOCORE
static _Thread_local uint64_t tl_inval_begin;
static _Thread_local uint64_t tl_inval_end;

void lift_vc_invalidate_tls_flush(void) {
    uint64_t b = tl_inval_begin;
    uint64_t e = tl_inval_end;
    if (b < e) {
        tl_inval_begin = 0;
        tl_inval_end = 0;
        if (__atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE)) {
            if (lift_vc_note_fast_invalidation) lift_vc_note_fast_invalidation();
            lift_vc_invalidate_memory(b, (size_t)(e - b));
        }
    }
}

void lift_vc_invalidate_tls_record(uint64_t start, uint64_t end) {
    if (start >= end) return;
    /* Only t21 coalesces fast invalidations in TLS; other slots invalidate immediately for multi-thread coherence. */
    if (!me1_current_slot || me1_current_slot() != 21) {
        if (__atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE)) {
            if (lift_vc_note_fast_invalidation) lift_vc_note_fast_invalidation();
            lift_vc_invalidate_memory(start, (size_t)(end - start));
        }
        return;
    }
    uint64_t b = tl_inval_begin;
    uint64_t e = tl_inval_end;
    if (b < e) {
        if (start <= e && end >= b) {
            if (start < b) tl_inval_begin = start;
            if (end > e) tl_inval_end = end;
            return;
        }
        lift_vc_invalidate_tls_flush();
    }
    tl_inval_begin = start;
    tl_inval_end = end;
}
#else
void lift_vc_invalidate_tls_flush(void) {}
#endif
#endif

#if LIFT_DIAG_MEMCPY_HIST || ME1_FASE0_DIAG
#include <stdio.h>

enum { MH_BUCKETS = 6 };
typedef struct {
    uint64_t calls, bytes;
} MemcpyCount;

static const char *const memcpy_bucket_labels[] = {"0-16", "17-64", "65-256", "257-1024", "1025-4096", "4097+"};

static unsigned memcpy_hist_bucket(uint64_t n) {
    if (n <= 16) return 0;
    if (n <= 64) return 1;
    if (n <= 256) return 2;
    if (n <= 1024) return 3;
    if (n <= 4096) return 4;
    return 5;
}

static void memcpy_hist_add(MemcpyCount *count, uint64_t n) {
    ++count->calls;
    count->bytes += n;
}
#endif

#if ME1_FASE0_DIAG
#include "lift_hle_observer.h"
enum { FASE0_RAM, FASE0_VRAM, FASE0_CROSS, FASE0_DESTINATIONS };
static unsigned long long fase0_slot_calls[LIFT_HLE_OBSERVER_SLOTS];
static MemcpyCount fase0_memcpy[FASE0_DESTINATIONS][MH_BUCKETS];

static void fase0_memcpy_record(uint64_t dst, uint64_t n, int valid) {
    int slot = me1_current_slot ? me1_current_slot() : -1;
    if (slot < 0) return;
    unsigned index = slot < LIFT_HLE_OBSERVER_SLOTS - 1 ? (unsigned)slot + 1 : 0;
    __atomic_fetch_add(&fase0_slot_calls[index], 1, __ATOMIC_RELAXED);
    if (slot != 21 || !valid) return;
    /* Switch direct-memory window in the imported guest backing. */
    const uint64_t vram_begin = UINT64_C(0x40000000);
    unsigned kind = FASE0_RAM;
    if (dst >= vram_begin) kind = FASE0_VRAM;
    else if (dst + n > vram_begin) kind = FASE0_CROSS;
    MemcpyCount *bucket = &fase0_memcpy[kind][memcpy_hist_bucket(n)];
    __atomic_fetch_add(&bucket->calls, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&bucket->bytes, n, __ATOMIC_RELAXED);
}

void lift_fase0_memcpy_dump(FILE *out, unsigned long long submits) {
    MemcpyCount snapshot[FASE0_DESTINATIONS][MH_BUCKETS];
    unsigned long long calls[LIFT_HLE_OBSERVER_SLOTS];
    for (unsigned i = 0; i < LIFT_HLE_OBSERVER_SLOTS; ++i)
        calls[i] = __atomic_exchange_n(&fase0_slot_calls[i], 0, __ATOMIC_RELAXED);
    for (unsigned kind = 0; kind < FASE0_DESTINATIONS; ++kind) {
        for (unsigned b = 0; b < MH_BUCKETS; ++b) {
            snapshot[kind][b].calls = __atomic_exchange_n(&fase0_memcpy[kind][b].calls, 0, __ATOMIC_RELAXED);
            snapshot[kind][b].bytes = __atomic_exchange_n(&fase0_memcpy[kind][b].bytes, 0, __ATOMIC_RELAXED);
        }
    }

    unsigned long long total = 0, t21_calls = calls[22];
    int top_slots[4] = {-1, -1, -1, -1};
    unsigned long long top_calls[4] = {0};
    for (unsigned i = 0; i < LIFT_HLE_OBSERVER_SLOTS; ++i) total += calls[i];
    for (unsigned rank = 0; rank < 4; ++rank) {
        unsigned best = 0;
        for (unsigned i = 1; i < LIFT_HLE_OBSERVER_SLOTS; ++i)
            if (calls[i] > calls[best]) best = i;
        if (!calls[best]) break;
        top_slots[rank] = (int)best - 1;
        top_calls[rank] = calls[best];
        calls[best] = 0;
    }
    fprintf(out, "FASE0_MEMCPY_SLOTS last_submit=%llu total_calls=%llu t21_calls=%llu "
                 "slot1=%d calls1=%llu slot2=%d calls2=%llu slot3=%d calls3=%llu slot4=%d calls4=%llu\n",
            submits, total, t21_calls, top_slots[0], top_calls[0], top_slots[1], top_calls[1],
            top_slots[2], top_calls[2], top_slots[3], top_calls[3]);

    const char *const destinations[] = {"ram_stack", "vram", "cross"};
    for (unsigned kind = 0; kind < FASE0_DESTINATIONS; ++kind)
        for (unsigned bucket = 0; bucket < MH_BUCKETS; ++bucket)
            fprintf(out, "FASE0_MEMCPY last_submit=%llu thread=t21 dst=%s bucket=%s calls=%llu bytes=%llu\n",
                    submits, destinations[kind], memcpy_bucket_labels[bucket],
                    (unsigned long long)snapshot[kind][bucket].calls,
                    (unsigned long long)snapshot[kind][bucket].bytes);
}
#endif

#if LIFT_DIAG_MEMCPY_HIST

enum { MH_CAPACITY = 256, MH_PROBES = 8, MH_TOP = 12 };

typedef struct {
    uint64_t caller;
    unsigned bucket;
    MemcpyCount count;
} MemcpyEntry;

static struct {
    unsigned lock;
    MemcpyCount buckets[MH_BUCKETS], overflow;
    MemcpyEntry entries[MH_CAPACITY];
} g_mh[2];
static unsigned g_mh_active;

void lift_memcpy_hist_start(void) {
    __atomic_store_n(&g_mh_active, 1, __ATOMIC_RELEASE);
}

static void memcpy_hist_lock(unsigned thread) {
    while (__atomic_exchange_n(&g_mh[thread].lock, 1, __ATOMIC_ACQUIRE)) {}
}

static void memcpy_hist_unlock(unsigned thread) {
    __atomic_store_n(&g_mh[thread].lock, 0, __ATOMIC_RELEASE);
}

void lift_memcpy_hist_stop(void) {
    __atomic_store_n(&g_mh_active, 0, __ATOMIC_RELEASE);
    for (unsigned thread = 0; thread < 2; ++thread) {
        memcpy_hist_lock(thread);
        memcpy_hist_unlock(thread);
    }
}

static inline uint64_t fast_memcpy_caller_pc(const uint8_t *guest) {
    uint64_t caller = 0;
#if defined(__aarch64__)
    /* -ffixed-x26 keeps the guest stack pointer available in this unit. */
    uint64_t gsp;
    __asm__ volatile("mov %0, x26" : "=r"(gsp));
    if (gsp && gsp <= FAST_GUEST_SIZE - sizeof caller)
        memcpy(&caller, guest + gsp, sizeof caller);
#else
    (void)guest;
#endif
    return caller;
}

static void memcpy_hist_record(const uint8_t *guest, uint64_t n) {
    int slot = me1_current_slot ? me1_current_slot() : -1;
    if (slot != -1 && slot != 21) return;
    unsigned thread = slot == 21;
    memcpy_hist_lock(thread);
    if (__atomic_load_n(&g_mh_active, __ATOMIC_ACQUIRE)) {
        const uint64_t caller = fast_memcpy_caller_pc(guest);
        const unsigned bucket = memcpy_hist_bucket(n);
        const uint64_t key = caller ^ ((uint64_t)bucket << 32);
        const unsigned index = (unsigned)((key * UINT64_C(0xff51afd7ed558ccd)) >> 56);
        MemcpyCount *count = &g_mh[thread].overflow;
        for (unsigned probe = 0; probe < MH_PROBES; ++probe) {
            MemcpyEntry *entry = &g_mh[thread].entries[(index + probe) & (MH_CAPACITY - 1)];
            if (!entry->count.calls || (entry->caller == caller && entry->bucket == bucket)) {
                entry->caller = caller;
                entry->bucket = bucket;
                count = &entry->count;
                break;
            }
        }
        memcpy_hist_add(count, n);
        memcpy_hist_add(&g_mh[thread].buckets[bucket], n);
    }
    memcpy_hist_unlock(thread);
}

void lift_memcpy_hist_dump(void (*log_line)(const char *)) {
    for (unsigned thread = 0; thread < 2; ++thread) {
        const char *name = thread ? "t21" : "main";
        char line[192];
        for (unsigned i = 0; i < MH_BUCKETS; ++i) {
            MemcpyCount count = g_mh[thread].buckets[i];
            snprintf(line, sizeof line, "MEMCPY_HIST thread=%s bucket=%s calls=%llu bytes=%llu",
                     name, memcpy_bucket_labels[i], (unsigned long long)count.calls, (unsigned long long)count.bytes);
            log_line(line);
        }
        uint8_t emitted[MH_CAPACITY] = {0};
        for (unsigned rank = 0; rank < MH_TOP; ++rank) {
            unsigned best = MH_CAPACITY;
            for (unsigned i = 0; i < MH_CAPACITY; ++i) {
                uint64_t calls = g_mh[thread].entries[i].count.calls;
                if (!emitted[i] && calls && (best == MH_CAPACITY || calls > g_mh[thread].entries[best].count.calls))
                    best = i;
            }
            if (best == MH_CAPACITY) break;
            emitted[best] = 1;
            const MemcpyEntry *entry = &g_mh[thread].entries[best];
            snprintf(line, sizeof line,
                     "MEMCPY_HIST thread=%s caller=0x%llx bucket=%s calls=%llu bytes=%llu",
                     name, (unsigned long long)entry->caller, memcpy_bucket_labels[entry->bucket],
                     (unsigned long long)entry->count.calls, (unsigned long long)entry->count.bytes);
            log_line(line);
        }
        snprintf(line, sizeof line, "MEMCPY_HIST thread=%s overflow_calls=%llu overflow_bytes=%llu",
                 name, (unsigned long long)g_mh[thread].overflow.calls,
                 (unsigned long long)g_mh[thread].overflow.bytes);
        log_line(line);
    }
}
#endif

extern unsigned hle_guard_hits;
static int fast_gok(uint64_t off, uint64_t len) {
    if (off >= FAST_GUEST_SIZE || len > FAST_GUEST_SIZE - off) {
        __atomic_fetch_add(&hle_guard_hits, 1, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}
uint64_t lift_fast_memcpy(uint8_t *guest, uint64_t dst, uint64_t src, uint64_t n) {
    if (!fast_gok(dst,n) || !fast_gok(src,n)) {
#if ME1_FASE0_DIAG
        fase0_memcpy_record(dst, n, 0);
#endif
        return 0;
    }
#if LIFT_DIAG_MEMCPY_HIST
    if (__builtin_expect(__atomic_load_n(&g_mh_active, __ATOMIC_ACQUIRE), 0))
        memcpy_hist_record(guest, n);
#endif
#if LIFT_VC_INVAL_TLS_COALESCE
    if (dst + n <= src || src + n <= dst) memcpy(guest + dst, guest + src, (size_t)n);
    else memmove(guest + dst, guest + src, (size_t)n);
#else
    memmove(guest+dst,guest+src,(size_t)n);
#endif
#if ME1_FASE0_DIAG
    fase0_memcpy_record(dst, n, 1);
#endif
    lift_vc_invalidate_fast(dst,n);
    return dst;
}
uint64_t lift_fast_memmove(uint8_t *guest, uint64_t dst, uint64_t src, uint64_t n) {
    return lift_fast_memcpy(guest,dst,src,n);
}
uint64_t lift_fast_memset(uint8_t *guest, uint64_t dst, uint64_t byte, uint64_t n) {
    if (!fast_gok(dst,n)) return 0;
    memset(guest+dst,(uint8_t)byte,(size_t)n);
    lift_vc_invalidate_fast(dst,n);
    return dst;
}
uint64_t lift_fast_wcscmp(uint8_t *guest, uint64_t a, uint64_t b, uint64_t unused) {
    (void)unused;
    if (!fast_gok(a,2) || !fast_gok(b,2)) return 0;
    uint64_t limit_a = (FAST_GUEST_SIZE - a) / 2;
    uint64_t limit_b = (FAST_GUEST_SIZE - b) / 2;
    uint64_t limit = limit_a < limit_b ? limit_a : limit_b;
    if (limit > UINT64_C(0x100000)) limit = UINT64_C(0x100000);
    for (uint64_t i=0; i<limit; ++i) {
        uint16_t x,y; memcpy(&x,guest+a+i*2,2); memcpy(&y,guest+b+i*2,2);
        if (x!=y) return (uint64_t)((int)x-(int)y);
        if (!x) return 0;
    }
    if (limit < UINT64_C(0x100000)) {
        if (!fast_gok(a+limit*2,2) || !fast_gok(b+limit*2,2)) return 0;
    }
    return 0;
}

/* Tier 2 counts only calls actually served by a native wrapper. */
unsigned long long lift_tier2_counts[7];
#define TIER2_COUNT(i) __atomic_fetch_add(&lift_tier2_counts[(i)], 1, __ATOMIC_RELAXED)
extern int me1_current_slot(void) __attribute__((weak));
extern void me1_time_yield(uint64_t) __attribute__((weak));
extern void lift_hle_enter(void) __attribute__((weak));
extern void lift_hle_leave(void) __attribute__((weak));
extern int me1_wait_concurrent(void) __attribute__((weak));
extern void me1_yield(void) __attribute__((weak));
uint64_t lift_fast_threadid(uint8_t *g,uint64_t a,uint64_t b,uint64_t c) {
    (void)g;(void)a;(void)b;(void)c;
    if (!me1_current_slot) return UINT64_MAX;
    uint64_t id=(uint64_t)(0x100+me1_current_slot()); TIER2_COUNT(0); return id;
}
extern uint64_t me1_sync_state[] __attribute__((weak));

static inline uint64_t fast_read_cnt(void) {
    uint64_t value;
#if defined(__SWITCH__)
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(value));
#elif defined(__aarch64__)
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(value));
#else
    value = 0;
#endif
    return value;
}

static _Thread_local unsigned fast_time_reads;

uint64_t lift_fast_timecounter(uint8_t *g,uint64_t a,uint64_t b,uint64_t c) {
    (void)g;(void)a;(void)b;(void)c;
    if (me1_wait_concurrent && me1_wait_concurrent()) {
        uint64_t value = fast_read_cnt();
        /* Space periodic yields to every 1024 reads per thread to cut counter-poll overhead while preserving anti-starvation. */
        if ((++fast_time_reads & 1023u) == 0 && me1_yield) me1_yield();
        TIER2_COUNT(1);
        return value;
    }
    if (!me1_time_yield || !lift_hle_enter || !lift_hle_leave) return UINT64_MAX;
    lift_hle_enter();
    uint64_t value = fast_read_cnt();
    me1_time_yield(value); lift_hle_leave(); TIER2_COUNT(1); return value;
}

uint64_t lift_fast_towctrans(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)g; (void)rdx;
    return lift_fast_towctrans_eval(rdi, rsi);
}
uint64_t lift_fast_towlower(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)g; (void)rsi; (void)rdx;
    return lift_fast_towctrans_eval(rdi, 1u);
}
uint64_t lift_fast_towupper(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)g; (void)rsi; (void)rdx;
    return lift_fast_towctrans_eval(rdi, 2u);
}

static inline uint64_t lift_fast_mutex_lock_common(uint8_t *g, uint64_t rdi) {
    if (!me1_current_slot) return UINT64_MAX;
    return lift_fast_mutex_lock_state(me1_sync_state, (int32_t)me1_current_slot(), g, FAST_GUEST_SIZE, rdi);
}
static inline uint64_t lift_fast_mutex_unlock_common(uint8_t *g, uint64_t rdi) {
    if (!me1_current_slot) return UINT64_MAX;
    return lift_fast_mutex_unlock_state(me1_sync_state, (int32_t)me1_current_slot(), g, FAST_GUEST_SIZE, rdi);
}
static inline uint64_t lift_fast_mutex_trylock_common(uint8_t *g, uint64_t rdi, uint64_t ebusy) {
    if (!me1_current_slot) return UINT64_MAX;
    return lift_fast_mutex_trylock_state(me1_sync_state, (int32_t)me1_current_slot(), g, FAST_GUEST_SIZE, rdi, ebusy);
}

uint64_t lift_fast_pthread_mutex_lock(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)rsi; (void)rdx;
    return lift_fast_mutex_lock_common(g, rdi);
}
uint64_t lift_fast_pthread_mutex_unlock(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)rsi; (void)rdx;
    return lift_fast_mutex_unlock_common(g, rdi);
}
uint64_t lift_fast_pthread_mutex_trylock(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)rsi; (void)rdx;
    return lift_fast_mutex_trylock_common(g, rdi, 16u);
}
uint64_t lift_fast_sce_mutex_lock(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)rsi; (void)rdx;
    return lift_fast_mutex_lock_common(g, rdi);
}
uint64_t lift_fast_sce_mutex_unlock(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)rsi; (void)rdx;
    return lift_fast_mutex_unlock_common(g, rdi);
}
uint64_t lift_fast_sce_mutex_trylock(uint8_t *g, uint64_t rdi, uint64_t rsi, uint64_t rdx) {
    (void)rsi; (void)rdx;
    return lift_fast_mutex_trylock_common(g, rdi, 0x80020010ull);
}
uint64_t lift_fast_memcmp(uint8_t *g,uint64_t a,uint64_t b,uint64_t n) {
    TIER2_COUNT(4);
    if (!fast_gok(a,n) || !fast_gok(b,n)) return 0;
    if (memcmp(g+a,g+b,(size_t)n)==0) return 0;
    for (uint64_t i=0;i<n;i++) if (g[a+i]!=g[b+i]) return (uint64_t)((int)g[a+i]-(int)g[b+i]);
    return 0;
}
uint64_t lift_fast_strlen(uint8_t *g,uint64_t a,uint64_t b,uint64_t c) {
    (void)b;(void)c; if (!fast_gok(a,1)) { TIER2_COUNT(5); return 0; }
    uint64_t limit=FAST_GUEST_SIZE-a; if (limit>0x100000) limit=0x100000;
    size_t length=strnlen((const char *)(g+a),(size_t)limit);
    if (length<limit) { TIER2_COUNT(5); return (uint64_t)length; }
    if (limit<0x100000) return UINT64_MAX;
    TIER2_COUNT(5); return limit;
}
uint64_t lift_fast_wcslen(uint8_t *g,uint64_t a,uint64_t b,uint64_t c) {
    (void)b;(void)c; if (!fast_gok(a,2)) { TIER2_COUNT(6); return 0; }
    uint64_t limit=(FAST_GUEST_SIZE-a)/2; if (limit>0x100000) limit=0x100000;
    for (uint64_t i=0;i<limit;i++) { uint16_t ch; memcpy(&ch,g+a+i*2,2); if (!ch) { TIER2_COUNT(6); return i; } }
    TIER2_COUNT(6); return limit;
}
