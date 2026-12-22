#include "lift_job_memory.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

static LiftMemorySample totals;
static unsigned char memory_lock;

static void lock(void) {
    while (__atomic_test_and_set(&memory_lock, __ATOMIC_ACQUIRE)) svcSleepThread(1000);
}
static void unlock(void) { __atomic_clear(&memory_lock, __ATOMIC_RELEASE); }

void lift_memory_sample(LiftMemorySample *sample) {
    lock();
    *sample = totals;
    unlock();
}

/* The installed libounce routes both entry point families directly into
 * mimalloc inside malloc.o. Use its actual usable sizes, not requested sizes. */
static void *heap_change(void *p, size_t old_size) {
    const size_t new_size = p ? malloc_usable_size(p) : 0;
    lock();
    if (p) {
        totals.heap.allocated += new_size;
        totals.heap.freed += old_size;
    } else {
        ++totals.heap_failures;
    }
    unlock();
    return p;
}

static void heap_free(void *p) {
    if (!p) return;
    const size_t bytes = malloc_usable_size(p);
    lock();
    totals.heap.freed += bytes;
    unlock();
}

#define WRAP_ALLOC(name, parameters, args) \
    void *__real_##name parameters; \
    void *__wrap_##name parameters { return heap_change(__real_##name args, 0); }

#define WRAP_REALLOC(name, parameters, args) \
    void *__real_##name parameters; \
    void *__wrap_##name parameters { \
        const size_t old_size = p ? malloc_usable_size(p) : 0; \
        return heap_change(__real_##name args, old_size); \
    }

#define WRAP_FREE(name, parameters, args) \
    void __real_##name parameters; \
    void __wrap_##name parameters { heap_free(p); __real_##name args; }

WRAP_ALLOC(malloc, (size_t n), (n))
WRAP_ALLOC(calloc, (size_t n, size_t size), (n, size))
WRAP_ALLOC(aligned_alloc, (size_t align, size_t n), (align, n))
WRAP_ALLOC(memalign, (size_t align, size_t n), (align, n))
WRAP_ALLOC(valloc, (size_t n), (n))
WRAP_ALLOC(pvalloc, (size_t n), (n))
WRAP_ALLOC(_malloc_r, (struct _reent *r, size_t n), (r, n))
WRAP_ALLOC(_calloc_r, (struct _reent *r, size_t n, size_t size), (r, n, size))
WRAP_ALLOC(_memalign_r, (struct _reent *r, size_t align, size_t n), (r, align, n))
WRAP_REALLOC(realloc, (void *p, size_t n), (p, n))
WRAP_REALLOC(reallocarray, (void *p, size_t n, size_t size), (p, n, size))
WRAP_REALLOC(_realloc_r, (struct _reent *r, void *p, size_t n), (r, p, n))
WRAP_FREE(free, (void *p), (p))
WRAP_FREE(_free_r, (struct _reent *r, void *p), (r, p))

int __real_posix_memalign(void **out, size_t align, size_t bytes);
int __wrap_posix_memalign(void **out, size_t align, size_t bytes) {
    const int rc = __real_posix_memalign(out, align, bytes);
    heap_change(rc == 0 ? *out : NULL, 0);
    return rc;
}

/* Fixed storage so exhaustion can be observed without allocating. */
enum { VK_SLOTS = 8192 };
typedef struct {
    uint64_t device, handle, bytes;
    LiftVkOwner owner;
} VkAllocation;
static VkAllocation vk_live[VK_SLOTS];
static size_t vk_home(uint64_t device, uint64_t handle) {
    uint64_t hash = device ^ handle;
    hash ^= hash >> 33;
    hash *= UINT64_C(0xff51afd7ed558ccd);
    hash ^= hash >> 33;
    return hash % VK_SLOTS;
}

static size_t vk_slot(uint64_t device, uint64_t handle) {
    const size_t home = vk_home(device, handle);
    for (size_t i = 0; i < VK_SLOTS; ++i) {
        const size_t slot = (home + i) % VK_SLOTS;
        const VkAllocation *entry = &vk_live[slot];
        if (!entry->device || (entry->device == device && entry->handle == handle)) return slot;
    }
    return VK_SLOTS;
}

static void vk_remove(size_t hole) {
    vk_live[hole] = (VkAllocation){0};
    size_t scan = (hole + 1) % VK_SLOTS;
    for (size_t i = 1; i < VK_SLOTS && vk_live[scan].device; ++i, scan = (scan + 1) % VK_SLOTS) {
        const VkAllocation entry = vk_live[scan];
        const size_t home = vk_home(entry.device, entry.handle);
        if ((hole - home) % VK_SLOTS >= (scan - home) % VK_SLOTS) continue;
        vk_live[hole] = entry;
        vk_live[scan] = (VkAllocation){0};
        hole = scan;
    }
}

void lift_memory_vk_attempt(int success) {
    lock(); totals.vk_alloc_attempts++; if (!success) totals.vk_alloc_failures++; unlock();
}

void lift_memory_vk_alloc(uint64_t device, uint64_t handle, uint64_t bytes, LiftVkOwner owner) {
    lock();
    const size_t slot = vk_slot(device, handle);
    if (slot == VK_SLOTS || vk_live[slot].device == device) {
        ++totals.vk_untracked;
    } else {
        vk_live[slot] = (VkAllocation){device, handle, bytes, owner};
        totals.vk[owner].allocated += bytes;
        totals.vk[owner].alloc_calls++;
        totals.vk_live_bytes += bytes;
        if (totals.vk_live_bytes > totals.vk_peak_live) totals.vk_peak_live = totals.vk_live_bytes;
        const uint64_t live = totals.vk[owner].allocated - totals.vk[owner].freed;
        if (live > totals.vk[owner].peak_live) totals.vk[owner].peak_live = live;
    }
    unlock();
}

void lift_memory_vk_free(uint64_t device, uint64_t handle) {
    lock();
    totals.vk_free_calls++;
    const size_t slot = vk_slot(device, handle);
    if (slot == VK_SLOTS || !vk_live[slot].device) {
        ++totals.vk_unknown_free;
    } else {
        VkAllocation *entry = &vk_live[slot];
        totals.vk[entry->owner].freed += entry->bytes;
        totals.vk[entry->owner].free_calls++;
        totals.vk_live_bytes -= entry->bytes;
        vk_remove(slot);
    }
    unlock();
}

void lift_memory_vk_destroy(uint64_t device) {
    lock();
    for (size_t i = 0; i < VK_SLOTS;) {
        VkAllocation *entry = &vk_live[i];
        if (entry->device != device) { ++i; continue; }
        totals.vk[entry->owner].freed += entry->bytes;
        totals.vk_device_release += entry->bytes;
        totals.vk_live_bytes -= entry->bytes;
        vk_remove(i);
    }
    unlock();
}

enum { JOB_SAMPLES = 16, FAIL_STREAKS = 8 };
typedef struct {
    uint64_t attempt, flip;
    LiftJobResult result;
    LiftMemorySample before, after;
} JobSample;
typedef struct {
    uint64_t flip;
    LiftJobFailure failure;
} StreakStart;
typedef struct {
    JobSample baseline, jobs[JOB_SAMPLES];
    StreakStart first, streaks[FAIL_STREAKS];
    uint64_t jobs_written, streaks_written;
} JobHistory;
static JobHistory history;

void lift_job_failure_note(LiftJobFailure *failure, const char *phase, const char *cause) {
    if (!failure || failure->phase) return;
    failure->phase = phase;
    size_t i = 0;
    for (; i + 1 < sizeof failure->cause && cause[i]; ++i)
        failure->cause[i] = cause[i] == '\n' || cause[i] == '\r' ? ' ' : cause[i];
    failure->cause[i] = '\0';
}

void lift_job_memory_close(uint64_t attempt, uint64_t flip, LiftJobResult result, int first_in_streak,
                           const LiftMemorySample *before, const LiftJobFailure *failure) {
    if (!first_in_streak && attempt > 4 && attempt % 16) return;
    lock();
    const JobSample sample = {attempt, flip, result, *before, totals};
    if (!history.jobs_written) history.baseline = sample;
    history.jobs[history.jobs_written++ % JOB_SAMPLES] = sample;
    if (first_in_streak && failure->phase) {
        const StreakStart start = {flip, *failure};
        if (!history.first.failure.phase) history.first = start;
        history.streaks[history.streaks_written++ % FAIL_STREAKS] = start;
    }
    unlock();
}

size_t lift_job_memory_format(char *out, size_t capacity) {
    JobHistory saved;
    lock();
    saved = history;
    unlock();
    char *const base = out;
    const char *const owners[] = {"transient", "chain_rt", "chain_cache", "scene_copy", "compute_cache", "guest_cache",
                                  "texture", "staging", "upload_pool", "readback", "overlay"};
    const char *const results[] = {"ok", "dropped", "failed", "thread_failed"};
    #define APPEND(...) do { \
        const int n = snprintf(out, capacity, __VA_ARGS__); \
        if (n < 0 || (size_t)n >= capacity) return (size_t)(out - base); \
        out += n; capacity -= (size_t)n; \
    } while (0)
    if (saved.first.failure.phase) {
        APPEND("LIFT_PERF JOB_FIRST_EXCEPTION flip=%llu phase=%s cause=%s\n",
               (unsigned long long)saved.first.flip, saved.first.failure.phase, saved.first.failure.cause);
    }
    const uint64_t first_streak = saved.streaks_written > FAIL_STREAKS ? saved.streaks_written - FAIL_STREAKS : 0;
    for (uint64_t i = first_streak; i < saved.streaks_written; ++i) {
        const StreakStart *start = &saved.streaks[i % FAIL_STREAKS];
        APPEND("LIFT_PERF JOB_STREAK_EXCEPTION flip=%llu phase=%s cause=%s\n",
               (unsigned long long)start->flip, start->failure.phase, start->failure.cause);
    }
    const uint64_t first_job = saved.jobs_written > JOB_SAMPLES ? saved.jobs_written - JOB_SAMPLES : 0;
    for (uint64_t i = first_job ? first_job - 1 : 0; i < saved.jobs_written; ++i) {
        const JobSample *job = i < first_job ? &saved.baseline : &saved.jobs[i % JOB_SAMPLES];
        for (unsigned after = 0; after < 2; ++after) {
            const LiftMemorySample *m = after ? &job->after : &job->before;
            APPEND("LIFT_PERF JOB_MEMORY attempt=%llu flip=%llu result=%s edge=%s"
                   " heap_alloc=%llu heap_free=%llu heap_fail=%llu vk_untracked=%llu"
                   " vk_unknown_free=%llu vk_device_release=%llu",
                   (unsigned long long)job->attempt, (unsigned long long)job->flip, results[job->result],
                   after ? "after" : "before", (unsigned long long)m->heap.allocated,
                   (unsigned long long)m->heap.freed, (unsigned long long)m->heap_failures,
                   (unsigned long long)m->vk_untracked, (unsigned long long)m->vk_unknown_free,
                   (unsigned long long)m->vk_device_release);
            APPEND(" vk_alloc_attempts=%llu vk_alloc_failures=%llu vk_free_calls=%llu vk_live=%llu vk_peak=%llu",
                   (unsigned long long)m->vk_alloc_attempts, (unsigned long long)m->vk_alloc_failures,
                   (unsigned long long)m->vk_free_calls, (unsigned long long)m->vk_live_bytes,
                   (unsigned long long)m->vk_peak_live);
            for (unsigned owner = 0; owner < LIFT_VK_OWNER_COUNT; ++owner) {
                APPEND(" %s=%llu/%llu/peak:%llu/allocs:%llu/frees:%llu", owners[owner], (unsigned long long)m->vk[owner].allocated,
                       (unsigned long long)m->vk[owner].freed, (unsigned long long)m->vk[owner].peak_live,
                       (unsigned long long)m->vk[owner].alloc_calls, (unsigned long long)m->vk[owner].free_calls);
            }
            APPEND("\n");
        }
    }
    #undef APPEND
    return (size_t)(out - base);
}
