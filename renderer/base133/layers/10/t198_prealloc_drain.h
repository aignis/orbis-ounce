// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include "t514_budget.h"
#include <vk_mem_alloc.h>
#ifndef T198_PREALLOC_DRAIN
#define T198_PREALLOC_DRAIN 1
#endif
namespace T198 {
// All normal queue entry points mark callback execution. A fault callback may
// recursively create buffers: never pop its still-present queue front again.
inline std::atomic<unsigned> callbacks_running{};
struct CallbackScope {
 CallbackScope() { ++callbacks_running; }
 ~CallbackScope() { --callbacks_running; }
};
inline std::atomic<uint64_t> live{}, peak{}, returned{}, tracking_errors{};
inline PFN_vkFreeMemory real_free{};
struct PendingFree { VkDeviceMemory memory{}; uint64_t size{}; uint32_t type{}; };
inline thread_local PendingFree pending_free;
inline void VKAPI_PTR allocated(VmaAllocator,uint32_t,VkDeviceMemory,VkDeviceSize bytes,void*) {
 const auto now=live.fetch_add(bytes)+bytes; auto prior=peak.load();
 while(now>prior && !peak.compare_exchange_weak(prior,now)){}
}
inline void VKAPI_PTR freeing(VmaAllocator,uint32_t type,VkDeviceMemory memory,VkDeviceSize bytes,void*) {
 // VMA calls this immediately BEFORE vkFreeMemory; do not count a return yet.
 pending_free={memory,bytes,type};
}
inline void VKAPI_PTR free_memory(VkDevice device,VkDeviceMemory memory,const VkAllocationCallbacks* cb) {
 const auto pending=pending_free; pending_free={};
 real_free(device,memory,cb);
 // Only the return from the real void Vulkan call credits actual returned bytes.
 if(pending.memory==memory && pending.size) { live-=pending.size; returned+=pending.size; if(T514::enabled) T514::Release(pending.size,pending.type); }
 else ++tracking_errors;
}
inline PFN_vkFreeMemory WrapFree(PFN_vkFreeMemory real) { real_free=real; return real ? free_memory : nullptr; }
inline const VmaDeviceMemoryCallbacks memory_callbacks{allocated,freeing,nullptr};
struct Snapshot { uint64_t live,peak,returned,errors; };
inline Snapshot Capture() {return {live.load(),peak.load(),returned.load(),tracking_errors.load()};}
extern "C" void t198_drain_record(uint64_t cpu,uint64_t gpu_before,uint64_t gpu_after,
 unsigned enabled,unsigned skipped,Snapshot before,Snapshot after);
template<class Scheduler> void BeforeReserve(Scheduler& scheduler) {
 const auto before=Capture();
 const auto cpu=scheduler.CurrentTick();
 const auto gpu_before=scheduler.GetMasterSemaphore()->KnownGpuTick();
 const bool skipped=callbacks_running.load()!=0;
 if(T198_PREALLOC_DRAIN && !skipped) scheduler.PopPendingOperations();
 t198_drain_record(cpu,gpu_before,scheduler.GetMasterSemaphore()->KnownGpuTick(),
                   T198_PREALLOC_DRAIN,skipped,before,Capture());
}
}
