#include "terminal_gpu.h"
#include "t8_diag_switches.h"
#include "t376_metrics.h"
#include "t400_metrics.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#include "t196_buffer_diag.h"
#include "t198_prealloc_drain.h"
#include "t514_budget.h"
#include "t881_image_diag.h"
#include "t249_oom_retry.h"
#include "t209_growth.h"
#include "lift_session.h"
#include <cstring>
#include <chrono>
#include <atomic>
#include "t31_metrics.h"
#include "t32_drain.h"
#include <vk_mem_alloc.h>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#ifdef __SWITCH__
// libnx/libounce svc.h ABI, declared locally to avoid its u128 typedef
// colliding with shadPS4 common/types.h. Info IDs 6/7 are process total/used.
extern "C" uint32_t svcGetInfo(uint64_t*, uint32_t, uint32_t, uint64_t);
static constexpr uint32_t ProcessTotalMemory = 6, ProcessUsedMemory = 7;
static constexpr uint32_t CurrentProcessHandle = 0xffff8001u;
#endif
extern "C" void t537_allocate(uint64_t,uint32_t,int32_t,uint64_t);
namespace {
int trace_fd = -1;
std::atomic<uint64_t> sequence{}, active{}, pending{}, destroyed{};
std::atomic<uint64_t> gc_evicted_bytes{}, effective_budget_bytes{}, t33_vma_cached{};
std::atomic<void*> vma_allocator_handle{nullptr};
std::atomic<uint64_t(*)(void*)> vma_block_bytes_fn{nullptr};
std::atomic<unsigned> trace_init_lock{0};
thread_local uint64_t request{}, request_size{}, driver_calls{};
PFN_vkAllocateMemory allocate_real;
// One bounded unbuffered record per event. No heap, VMA query or logger mutex.
// O_APPEND prevents overlapping writers; fsync at failure persists prior events.
void record(const char* event, const char* fields, bool durable = false) {
 char line[2048];
 int n=snprintf(line,sizeof line,"T196 schema=1 build=%s run=%s seq=%llu request=%llu event=%s active_bytes=%llu pending_bytes=%llu destroyed_bytes=%llu %s\n",
  lift_session_build(),lift_session_run(),(unsigned long long)++sequence,
  (unsigned long long)request,event,(unsigned long long)active.load(),
  (unsigned long long)pending.load(),(unsigned long long)destroyed.load(),fields);
 if(trace_fd<0 || n<=0 || size_t(n)>=sizeof line)return;
 const char* p=line; size_t remaining=n;
 while(remaining) { ssize_t k=write(trace_fd,p,remaining); if(k<0 && errno==EINTR)continue; if(k<=0)break; p+=k; remaining-=k; }
 if(durable) { while(fsync(trace_fd)<0 && errno==EINTR){} }
}
VKAPI_ATTR VkResult VKAPI_CALL allocate_trace(VkDevice device,const VkMemoryAllocateInfo* info,
 const VkAllocationCallbacks* callbacks,VkDeviceMemory* memory) {
 // Reserve before entering the driver: independent VMA heaps share one ceiling.
 const auto begin=std::chrono::steady_clock::now();
 const bool admitted=T514::Reserve(info->allocationSize,info->memoryTypeIndex);
 if(!admitted) *memory=VK_NULL_HANDLE;
 if(admitted) ++driver_calls;
 VkResult result=admitted ? allocate_real(device,info,callbacks,memory)
                          : VK_ERROR_OUT_OF_DEVICE_MEMORY;
 if(admitted && result!=VK_SUCCESS) T514::Release(info->allocationSize,info->memoryTypeIndex);
 TerminalGPU::Reservation(admitted,int(result),info->allocationSize,info->memoryTypeIndex);
 if(result==VK_ERROR_OUT_OF_DEVICE_MEMORY) Blackbox116::Dump("reserve_minus2",[]{},true);
 const auto admission=T514::Capture();
 T881::Observe(info->allocationSize, info->memoryTypeIndex, int(result), admitted, admission.total_committed);
 t537_allocate(info->allocationSize,info->memoryTypeIndex,int(result),std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
 char fields[512]; snprintf(fields,sizeof fields,"call=%llu size=%llu memory_type=%u result=%d admitted=%u global_bytes=%llu limit_bytes=%llu host_visible_bytes=%llu host_visible_limit=%llu",
 (unsigned long long)driver_calls,(unsigned long long)info->allocationSize,info->memoryTypeIndex,int(result),unsigned(admitted),
 (unsigned long long)admission.total_committed,(unsigned long long)admission.total_limit,
 (unsigned long long)admission.host_visible_committed,(unsigned long long)admission.host_visible_limit);
 if(result!=VK_SUCCESS) record("vkAllocateMemory",fields,true);
 return result;
}
}
extern "C" std::atomic<unsigned long long> t419_eop_finishes;
extern "C" void t272_init();
extern "C" void t196_init() {
 while(trace_init_lock.exchange(1,std::memory_order_acquire)) {}
 t272_init();
 if(trace_fd<0) {
  char path[512]; if(lift_session_path(path,sizeof path,O2O_DATA_ROOT "t8-buffer.log"))
   trace_fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
  if(trace_fd<0) {
   (void)lift_session_failure("buffer_trace","open",-errno,0,-1,0);
  } else {
   record("begin","scope=buffer_cache known_gpu_tick_is_cached=1 counters_exclude_shutdown_teardown=1",true);
  }
 }
 trace_init_lock.store(0,std::memory_order_release);
}
extern "C" PFN_vkAllocateMemory t196_wrap_allocate(PFN_vkAllocateMemory real) {
 allocate_real=real; T514::enabled=real!=nullptr; return real ? allocate_trace : nullptr;
}
extern "C" void t196_range(uint64_t original,uint64_t wanted,uint64_t ab,uint64_t ae,
 uint64_t ub,uint64_t ue,uint64_t fb,uint64_t fe,uint64_t count,uint64_t bytes,int leap,uint64_t cpu,uint64_t gpu) {
 request=++sequence;
#ifdef T290_VERBOSE_BUFFER_TRACE
 char fields[1152]; snprintf(fields,sizeof fields,
 "original=%llu wanted=%llu aligned_begin=%llu aligned_end=%llu union_begin=%llu union_end=%llu final_begin=%llu final_end=%llu expand_left=%llu expand_right=%llu overlaps=%llu overlap_bytes=%llu stream_leap=%d cpu_tick=%llu known_gpu_tick=%llu required_begin=%llu required_end=%llu anticipation_bytes=%llu growth_allowed=%u pressure_bytes=%llu pressure_threshold=%llu",
 (unsigned long long)original,(unsigned long long)wanted,(unsigned long long)ab,(unsigned long long)ae,
 (unsigned long long)ub,(unsigned long long)ue,(unsigned long long)fb,(unsigned long long)fe,
 (unsigned long long)(ub-fb),(unsigned long long)(fe-ue),(unsigned long long)count,(unsigned long long)bytes,leap,
 (unsigned long long)cpu,(unsigned long long)gpu,
 (unsigned long long)T209::required.begin,(unsigned long long)T209::required.end,
 (unsigned long long)((fe-fb)-(T209::required.end-T209::required.begin)),unsigned(T209::policy.allow),
 (unsigned long long)T209::policy.committed,(unsigned long long)T209::policy.threshold);
 record("range",fields);
#endif
}
extern "C" void t196_lifetime(const char* event,uint64_t id,uint64_t address,uint64_t size,uint64_t cpu,uint64_t gpu,uint64_t retirement) {
 if(event[0]=='c')active+=size;
 else if(event[0]=='r') { active-=size; pending+=size; }
 else if(event[0]=='d') { pending-=size; destroyed+=size; }
 #ifdef T290_VERBOSE_BUFFER_TRACE
 char fields[384]; snprintf(fields,sizeof fields,"id=%llu address=%llu size=%llu cpu_tick=%llu known_gpu_tick=%llu retirement_tick=%llu",
 (unsigned long long)id,(unsigned long long)address,(unsigned long long)size,(unsigned long long)cpu,(unsigned long long)gpu,(unsigned long long)retirement);
 record(event,fields);
#endif
 if(event[0]=='c')request=0;
}
extern "C" void t196_vma_begin(uint64_t size) { request_size=size; driver_calls=0; }
extern "C" void t196_vma_end(int32_t result) {
 TerminalGPU::Vma(result,request_size);
 if(result==VK_SUCCESS)return;
 uint64_t total=0,used=0; uint32_t total_rc=~0u,used_rc=~0u;
#ifdef __SWITCH__
 total_rc=svcGetInfo(&total,ProcessTotalMemory,CurrentProcessHandle,0);
 used_rc=svcGetInfo(&used,ProcessUsedMemory,CurrentProcessHandle,0);
#endif
 bool available=total_rc==0 && used_rc==0 && total>=used;
 char fields[512]; snprintf(fields,sizeof fields,
 "size=%llu result=%d vk_calls=%llu driver_intercept_available=%u process_total_rc=%u process_used_rc=%u process_available_valid=%u process_total=%llu process_used=%llu process_available=%llu",
 (unsigned long long)request_size,int(result),(unsigned long long)driver_calls,unsigned(allocate_real!=nullptr),total_rc,used_rc,unsigned(available),
 (unsigned long long)total,(unsigned long long)used,(unsigned long long)(available?total-used:0));
 record("vma_failure",fields,true);
}

extern "C" void t198_drain_record(uint64_t cpu,uint64_t gpu_before,uint64_t gpu_after,
 unsigned enabled,unsigned skipped,T198::Snapshot before,T198::Snapshot after) {
 char fields[768]; snprintf(fields,sizeof fields,
 "cpu_tick=%llu known_gpu_before=%llu known_gpu_after=%llu enabled=%u callback_skip=%u live_before=%llu live_after=%llu peak_driver_bytes=%llu returned_before=%llu returned_after=%llu returned_delta=%llu tracking_errors=%llu free_intercept_available=%u",
 (unsigned long long)cpu,(unsigned long long)gpu_before,(unsigned long long)gpu_after,enabled,skipped,
 (unsigned long long)before.live,(unsigned long long)after.live,(unsigned long long)after.peak,
 (unsigned long long)before.returned,(unsigned long long)after.returned,
 (unsigned long long)(after.returned-before.returned),(unsigned long long)after.errors,unsigned(T198::real_free!=nullptr));
 record("prealloc_drain",fields);
}

// T249 M1: one record per recovery attempt, durable when the retry still fails.
void T249::t249_record(const T249::Report& r) {
 char fields[1024]; snprintf(fields,sizeof fields,
 "size=%llu first=%d retry=%d skipped=%u flushed=%u wait=%d wait_ns=%llu duration_ns=%llu deadline_ns=%llu cpu_before=%llu cpu_after=%llu target_tick=%llu known_gpu_before=%llu known_gpu_after=%llu suballocations_before=%llu suballocations_after=%llu suballocations_freed=%llu blocks_before=%llu blocks_after=%llu driver_live_before=%llu driver_live_after=%llu returned_to_driver=%llu kept_young=%llu tracking_errors=%llu free_intercept_available=%u",
 (unsigned long long)r.size,int(r.first),int(r.retry),r.skipped,r.flushed,int(r.wait),
 (unsigned long long)r.wait_ns,(unsigned long long)r.duration_ns,(unsigned long long)T249_WAIT_NS,
 (unsigned long long)r.cpu_before,(unsigned long long)r.cpu_after,(unsigned long long)r.target,
 (unsigned long long)r.gpu_before,(unsigned long long)r.gpu_after,
 (unsigned long long)r.allocs_before,(unsigned long long)r.allocs_after,
 (unsigned long long)(r.allocs_before>r.allocs_after?r.allocs_before-r.allocs_after:0),
 (unsigned long long)r.blocks_before,(unsigned long long)r.blocks_after,
 (unsigned long long)r.before.live,(unsigned long long)r.after.live,
 (unsigned long long)(r.after.returned-r.before.returned),(unsigned long long)r.kept_young,
 (unsigned long long)r.after.errors,unsigned(T198::real_free!=nullptr));
 record("oom_retry",fields,r.retry!=VK_SUCCESS);
}

#include "t272_stage_impl.h"

extern "C" void t305_gc_record_evicted(uint64_t bytes) {
 gc_evicted_bytes.fetch_add(bytes,std::memory_order_relaxed);
}
extern "C" void t305_budget_register(uint64_t budget) {
 effective_budget_bytes.store(budget,std::memory_order_relaxed);
}
extern "C" void t305_vma_register(void* allocator, uint64_t(*query_fn)(void*)) {
 vma_block_bytes_fn.store(query_fn,std::memory_order_release);
 vma_allocator_handle.store(allocator,std::memory_order_release);
}

// One low-rate sample, called by the existing runtime sampler, outside allocation paths.
extern "C" void t290_memory_sample(uint64_t tick_ms) {
 if(trace_fd<0 && lift_session_directory()) t196_init();
 uint64_t total=0,used=0; uint32_t tr=~0u,ur=~0u;
#ifdef __SWITCH__
 tr=svcGetInfo(&total,ProcessTotalMemory,CurrentProcessHandle,0);
 ur=svcGetInfo(&used,ProcessUsedMemory,CurrentProcessHandle,0);
#endif
 auto driver=T198::Capture();
 uint64_t vma_block_bytes=0; unsigned vma_valid=0;
 void* alloc=vma_allocator_handle.load(std::memory_order_acquire);
 auto fn=vma_block_bytes_fn.load(std::memory_order_acquire);
 if(alloc && fn) { vma_block_bytes=fn(alloc); t33_vma_cached.store(vma_block_bytes); vma_valid=1; }
 uint64_t budget=effective_budget_bytes.load(std::memory_order_relaxed);
 uint64_t evicted=gc_evicted_bytes.load(std::memory_order_relaxed);
 char fields[1700];snprintf(fields,sizeof fields,
 "tick_ms=%llu process_total_rc=%u process_used_rc=%u process_available_valid=%u process_total=%llu process_used=%llu process_available=%llu driver_live=%llu driver_peak=%llu returned_to_driver=%llu tracking_errors=%llu vma_block_bytes_valid=%u vma_block_bytes=%llu effective_budget_bytes=%llu gc_evicted_bytes=%llu",
 (unsigned long long)tick_ms,tr,ur,unsigned(!tr&&!ur&&total>=used),(unsigned long long)total,(unsigned long long)used,(unsigned long long)(!tr&&!ur&&total>=used?total-used:0),
 (unsigned long long)driver.live,(unsigned long long)driver.peak,(unsigned long long)driver.returned,(unsigned long long)driver.errors,
 vma_valid,(unsigned long long)vma_block_bytes,(unsigned long long)budget,(unsigned long long)evicted);

 auto n=strlen(fields);
 snprintf(fields+n,sizeof(fields)-n,
 " type0_used=%llu type0_blocks=%u type0_block_bytes=%llu type1_used=%llu type1_blocks=%u type1_block_bytes=%llu type2_used=%llu type2_blocks=%u type2_block_bytes=%llu tex_registered=%llu tex_visited=%llu tex_skipped=%llu tex_evicted=%llu staging_peak=%llu device_peak=%llu va_peak=%llu staging_fallbacks=%llu",
 (unsigned long long)T31::type_used[0].load(),unsigned(T31::type_blocks[0].load()),(unsigned long long)T31::type_block_bytes[0].load(),
 (unsigned long long)T31::type_used[1].load(),unsigned(T31::type_blocks[1].load()),(unsigned long long)T31::type_block_bytes[1].load(),
 (unsigned long long)T31::type_used[2].load(),unsigned(T31::type_blocks[2].load()),(unsigned long long)T31::type_block_bytes[2].load(),
 (unsigned long long)T31::registered.load(),(unsigned long long)T31::visited.load(),(unsigned long long)T31::skipped.load(),(unsigned long long)T31::evicted.load(),
 (unsigned long long)T31::staging_peak.load(),(unsigned long long)T31::device_peak.load(),(unsigned long long)T31::va_peak.load(),(unsigned long long)T31::fallback.load());
 auto extra=strlen(fields);
 snprintf(fields+extra,sizeof(fields)-extra," preventive_drains=%llu preventive_freed=%llu preventive_waits=%llu tex_image_bytes=%llu",
 (unsigned long long)T32::drains.load(),(unsigned long long)T32::freed.load(),(unsigned long long)T32::waits.load(),(unsigned long long)T32::image_bytes.load());
 auto metrics=strlen(fields);
 snprintf(fields+metrics,sizeof(fields)-metrics," t351_flushes=%llu t351_flush_bytes=%llu t351_read_memory_calls=%llu t351_invalidates=%llu",
 (unsigned long long)T376::flushes.load(),(unsigned long long)T376::flush_bytes.load(),(unsigned long long)T376::read_memory_calls.load(),(unsigned long long)T376::invalidates.load());
 record("memory_sample",fields,true);
 char t400[256]; snprintf(t400,sizeof t400,"staging=%llu finishes=%llu external_requests=%llu fast_requests=%llu scan_initial=%llu scan_changed=%llu",(unsigned long long)T400::staging.load(),(unsigned long long)T400::finishes.load(),(unsigned long long)T400::external.load(),(unsigned long long)T400::fast.load(),(unsigned long long)T400::scan_initial.load(),(unsigned long long)T400::scan_changed.load());
 record("t400_counts",t400);
 char t407[512]; snprintf(t407,sizeof t407,"finish_tracker=%llu finish_ranges=%llu finish_both=%llu imported_hit=%llu imported_bytes=%llu stream_hit=%llu stream_bytes=%llu staging_hit=%llu staging_bytes=%llu",(unsigned long long)T400::finish_tracker.load(),(unsigned long long)T400::finish_ranges.load(),(unsigned long long)T400::finish_both.load(),(unsigned long long)T400::imported_hit.load(),(unsigned long long)T400::imported_bytes.load(),(unsigned long long)T400::stream_hit.load(),(unsigned long long)T400::stream_bytes.load(),(unsigned long long)T400::staging_hit.load(),(unsigned long long)T400::staging_bytes.load());
 record("t407_counts",t407);
 char t419[80]; snprintf(t419,sizeof t419,"t419_eop_finishes=%llu",t419_eop_finishes.load(std::memory_order_relaxed));
 record("t419_counts",t419);
 unsigned rank=0; for(auto [addr,count]:T400::Top()) { snprintf(t400,sizeof t400,"rank=%u address=%llx uploads=%llu",++rank,(unsigned long long)addr,(unsigned long long)count); record("t400_top",t400); }
}

extern "C" uint64_t t32_pending_bytes(void) { return pending.load(); }

extern "C" uint64_t t33_active_bytes(void) { return active.load(); }
extern "C" uint64_t t33_cached_vma(void) {
 auto alloc=vma_allocator_handle.load(std::memory_order_acquire);
 auto fn=vma_block_bytes_fn.load(std::memory_order_acquire);
 return alloc && fn ? fn(alloc) : t33_vma_cached.load();
}

extern "C" int t514_budget_snapshot(uint32_t version,uint32_t size,T514BudgetSnapshot* output) {
 if(version!=1 || size!=sizeof(T514BudgetSnapshot) || !output) return -1;
 *output=T514::Capture(); return 0;
}

extern "C" size_t lift_terminal_gpu_snapshot(char* output,size_t capacity){
 if(T514::budget_lock.test_and_set(std::memory_order_acquire))
  return TerminalGPU::Unavailable(output,capacity);
 const auto b=T514::budget;
 T514::budget_lock.clear(std::memory_order_release);
 const auto m=T198::Capture();
 TerminalGPU::Values v{b.total_limit,b.host_visible_limit,b.total_committed,b.host_visible_committed,b.rejected,b.accounting_errors,m.live,m.peak,m.returned,m.errors,b.initialized,T8::Diag::Get(T8_DIAG_GC)};
 return TerminalGPU::Format(output,capacity,v);
}
extern "C" void lift_terminal_gpu_initialized(){
 char line[2048];int prefix=snprintf(line,sizeof line,"ns=%llu ",(unsigned long long)lift_terminal_clock_ns());
 if(prefix<0 || size_t(prefix)>=sizeof line)return;
 auto n=lift_terminal_gpu_snapshot(line+prefix,sizeof line-size_t(prefix));
 lift_terminal_record("gpu.initialized",line,size_t(prefix)+n);
}
