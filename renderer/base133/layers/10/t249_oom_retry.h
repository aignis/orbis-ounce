// SPDX-License-Identifier: GPL-2.0-or-later
// T249 M1: one bounded recovery attempt after VK_ERROR_OUT_OF_DEVICE_MEMORY.
//
// Sequence: submit pending work (Flush), wait for that tick with a deadline,
// drain completed deferred retirements (PopPendingOperations), retry once.
//
// Safety rules (all checked on the allocating thread, no new locks):
//  * Never inside a scheduler callback (pending or priority): the queue front
//    is still executing there, and the priority thread may hold GPU waits.
//  * Never nested in another recovery.
//  * Retirements deferred since this thread's last normal draw-start pop
//    ("young": the current draw may still hold Buffer*/ImageView ids) are
//    re-deferred to a later tick instead of destroyed.
//  * After BindVertexBuffers recorded vertex state into the current command
//    buffer, switching command buffers would lose it: only already-submitted
//    ticks are awaited, no Flush.
// The wait is a timeline-semaphore wait with timeout; it needs no CPU lock.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <utility>
#include <vk_mem_alloc.h>
#include "t198_prealloc_drain.h"
#include "t272_stage_diag.h"
#ifndef T249_OOM_RETRY
#define T249_OOM_RETRY 1
#endif
#ifndef T249_WAIT_NS
#define T249_WAIT_NS 500000000ull
#endif
namespace T249 {
// Allocating texture-cache scope supplies a collector that already owns its lock.
inline thread_local std::function<void()> evict_old;
inline thread_local std::function<void()> discard_completed;
inline thread_local bool retiring_old{};
struct EvictionScope {
 std::function<void()> previous, previous_completed;
 explicit EvictionScope(std::function<void()> fn, std::function<void()> completed = {}) : previous(std::move(evict_old)), previous_completed(std::move(discard_completed)) { evict_old=std::move(fn); discard_completed=std::move(completed); }
 ~EvictionScope() { evict_old=std::move(previous); discard_completed=std::move(previous_completed); }
};
inline std::atomic<uint64_t> epoch_source{1};
inline thread_local uint64_t epoch = 0;        // current draw-start epoch of this thread
inline thread_local uint64_t bind_epoch = 0;   // epoch in which vertex state was recorded
inline thread_local unsigned callback_depth = 0, submit_depth = 0;
inline thread_local bool recovering = false;
inline thread_local uint64_t young = 0;        // epoch protected during recovery
inline std::atomic<uint64_t> kept_young{}, attempts{}, recovered{};
struct CallbackScope {
    CallbackScope() { ++callback_depth; }
    ~CallbackScope() { --callback_depth; }
};
struct SubmitScope {
    SubmitScope() { ++submit_depth; }
    ~SubmitScope() { --submit_depth; }
};
inline uint64_t Epoch() {
    if (!epoch) epoch = epoch_source.fetch_add(1) + 1;
    return epoch;
}
// Called at the top of every PopPendingOperations. Only a pop that is neither
// nested in a submission, a callback nor a recovery is a draw boundary.
inline void OnPop() {
    if (!submit_depth && !callback_depth && !recovering) epoch = epoch_source.fetch_add(1) + 1;
}
inline void OnVertexStateRecorded() { bind_epoch = Epoch(); }
inline bool KeepYoung(uint64_t deferred_epoch) {
    return recovering && young && deferred_epoch == young;
}
struct Report {
    uint64_t size, cpu_before, cpu_after, target, gpu_before, gpu_after;
    uint64_t wait_ns, duration_ns, allocs_before, allocs_after, blocks_before, blocks_after;
    uint64_t kept_young;
    int32_t first, wait, retry;
    unsigned flushed, skipped;
    T198::Snapshot before, after;
};
void t249_record(const Report& report);

inline uint64_t Now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline void Stats(VmaAllocator allocator, uint64_t& allocs, uint64_t& blocks) {
    VmaTotalStatistics s{};
    vmaCalculateStatistics(allocator, &s);
    allocs = s.total.statistics.allocationCount;
    blocks = s.total.statistics.blockCount;
}
// attempt(): performs the allocation and returns VkResult.
// wait(tick, timeout_ns): bounded timeline wait, returns VkResult.
template <class Scheduler, class Attempt, class Wait>
VkResult CreateWithRetry(Scheduler* scheduler, VmaAllocator allocator, uint64_t size,
                         Attempt&& attempt, Wait&& wait) {
    const VkResult first = attempt();
    if (first != VK_ERROR_OUT_OF_DEVICE_MEMORY) return first;
    T272::Active trace_active;
    T272::Stage("m1_enter","allocation_minus2",uintptr_t(scheduler),int32_t(first));
    if (!T249_OOM_RETRY || !scheduler) {
        T272::Stage("m1_skip",!T249_OOM_RETRY?"disabled":"no_scheduler",uintptr_t(scheduler),int32_t(first));
        return first;
    }
    Report r{};
    r.size = size;
    r.first = first;
    r.retry = first;
    r.wait = VK_NOT_READY;
    r.before = T198::Capture();
    r.cpu_before = scheduler->CurrentTick();
    r.gpu_before = scheduler->GetMasterSemaphore()->KnownGpuTick();
    if (callback_depth || recovering) {
        T272::Stage("m1_skip",callback_depth?"callback":"nested",uintptr_t(scheduler),int32_t(first));
        r.skipped = 1;
        r.after = r.before;
        r.cpu_after = r.cpu_before;
        r.gpu_after = r.gpu_before;
        t249_record(r);
        return first;
    }
    ++attempts;
    const uint64_t start = Now();
    const uint64_t kept0 = kept_young.load();
    Stats(allocator, r.allocs_before, r.blocks_before);
    recovering = true;
    young = Epoch();
    // Prioritize completed scratch and confirmed staging retirements.
    if (discard_completed) discard_completed();
    scheduler->PopPendingOperations();
    if (evict_old) {
        retiring_old = true;
        evict_old();
        retiring_old = false;
    }
    r.flushed = bind_epoch != Epoch();
    // Retirements of the current tick become visible only after submission.
    r.target = r.flushed ? r.cpu_before : r.cpu_before - 1;
    if (r.flushed) {
        T272::Stage("before_flush","submit_pending",uintptr_t(scheduler),0,r.target);
        scheduler->Flush();
        T272::Stage("after_flush","submit_pending",uintptr_t(scheduler),0,r.target);
    } else T272::Stage("flush_skip","vertex_state_bound",uintptr_t(scheduler),0,r.target);
    T272::Stage("before_wait","bounded_timeline",uintptr_t(scheduler),0,r.target);
    const uint64_t wait_start = Now();
    r.wait = r.target ? int32_t(wait(r.target, uint64_t(T249_WAIT_NS))) : VK_SUCCESS;
    r.wait_ns = Now() - wait_start;
    T272::Stage("after_wait","bounded_timeline",uintptr_t(scheduler),r.wait,r.target);
    if (r.wait == VK_ERROR_DEVICE_LOST) {
        recovering = false;
        young = 0;
        r.retry = r.wait;
        t249_record(r);
        return VK_ERROR_DEVICE_LOST;
    }
    T272::Stage("before_pop","completed_retirements",uintptr_t(scheduler),0,r.target);
    scheduler->PopPendingOperations();
    if (discard_completed) discard_completed();
    T272::Stage("after_pop","completed_retirements",uintptr_t(scheduler),0,r.target);
    recovering = false;
    young = 0;
    Stats(allocator, r.allocs_after, r.blocks_after);
    r.after = T198::Capture();
    r.cpu_after = scheduler->CurrentTick();
    r.gpu_after = scheduler->GetMasterSemaphore()->KnownGpuTick();
    r.kept_young = kept_young.load() - kept0;
    T272::Stage("before_retry","single_retry",uintptr_t(scheduler),0,r.target);
    r.retry = attempt();
    T272::Stage("after_retry","single_retry",uintptr_t(scheduler),r.retry,r.target);
    r.duration_ns = Now() - start;
    if (r.retry == VK_SUCCESS) ++recovered;
    t249_record(r);
    T272::Stage("m1_exit","oom_record_returned",uintptr_t(scheduler),r.retry,r.target);
    return VkResult(r.retry);
}
} // namespace T249
