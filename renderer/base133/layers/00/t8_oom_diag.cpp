#include "blackbox116.h"
#ifdef __SWITCH__
#include "ouncevk_channel_tap.h"
#endif
#include "t662_eos.h"
#include "t63_submit_gate.h"
#include "t577_progress.h"
#include "lift_session.h"
#include "../../../../runtime/switch/source/o2o_config.h"
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "t8_oom_diag.h"
#include "t31_metrics.h"
#include "t196_buffer_diag.cpp"
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifdef __SWITCH__
static uint64_t oom_tick() { uint64_t v; __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(v)); return v; }
static uint64_t oom_tick_freq() { uint64_t v; __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(v)); return v; }
#else
extern "C" uint64_t t8_oom_test_tick(void);
extern "C" uint64_t t8_oom_test_tick_freq(void);
static uint64_t oom_tick() { return t8_oom_test_tick(); }
static uint64_t oom_tick_freq() { return t8_oom_test_tick_freq(); }
#endif
extern "C" const char *lift_session_build(void);
extern "C" const char *lift_session_run(void);
static int fd = -1, ext_budget, allocator_budget;
static char build_id[33], run_id[33];
static uint64_t tick_freq;
static uint32_t max_allocation_count;
static bool physical_properties_available;
static VmaAllocator owner;
static VkDevice dev;
static PFN_vkGetDeviceBufferMemoryRequirements requirements;
static unsigned busy;
static VmaTotalStatistics stats;
static VmaBudget budgets[VK_MAX_MEMORY_HEAPS];
static char text[32768];
struct Writer { size_t n; bool overflow; };
static void str(Writer &w, const char *s) { while (*s) { if (w.n == sizeof text) { w.overflow=true; return; } text[w.n++]=*s++; } }
static void number(Writer &w, const char *key, uint64_t value) {
 str(w,key); char b[20]; unsigned n=0; do { b[n++]=(char)('0'+value%10); value/=10; } while(value);
 while(n) { if(w.n==sizeof text) {w.overflow=true;return;} text[w.n++]=b[--n]; }
}
static void write_all(const char *p,size_t n) { unsigned attempts=0; while(n && attempts++ < 512) { ssize_t k=write(fd,p,n); if(k<0 && errno==EINTR) continue; if(k<=0) break; p+=k;n-=(size_t)k; } }
static void sync_dump() { for(unsigned i=0;i<16;i++) { if(fsync(fd)==0 || errno!=EINTR) break; } }
static bool copy_id(char out[33],const char *in) { if(!in)return false; for(unsigned i=0;i<32;i++) { char c=in[i]; if(!((c>='0' && c<='9')||(c>='a' && c<='f')))return false; out[i]=c; } if(in[32])return false; out[32]=0; return true; }
static uint64_t t305_vma_block_bytes_cb(void* a) {
 VmaTotalStatistics s{}; vmaCalculateStatistics(static_cast<VmaAllocator>(a),&s);
 for(unsigned i=0;i<3;++i) {
  T31::type_used[i]=s.memoryType[i].statistics.allocationBytes;
  T31::type_blocks[i]=s.memoryType[i].statistics.blockCount;
  T31::type_block_bytes[i]=s.memoryType[i].statistics.blockBytes;
 }
 return s.total.statistics.blockBytes;
}
extern "C" void t8_oom_init(VmaAllocator allocator,VkDevice device,int ext,VmaAllocatorCreateFlags flags,PFN_vkGetDeviceBufferMemoryRequirements query) {
 t196_init();
 fd=-1; owner=allocator; t305_vma_register(allocator,t305_vma_block_bytes_cb); dev=device; ext_budget=ext!=0; allocator_budget=(flags & VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT)!=0; requirements=query;
 if(!copy_id(build_id,lift_session_build()) || !copy_id(run_id,lift_session_run())) return;
 tick_freq=oom_tick_freq();
 const VkPhysicalDeviceProperties *properties=nullptr; vmaGetPhysicalDeviceProperties(allocator,&properties);
 physical_properties_available=properties!=nullptr;
 max_allocation_count=properties ? properties->limits.maxMemoryAllocationCount : 0;
 char path[512];if(!lift_session_path(path,sizeof path,O2O_DATA_ROOT "t8-oom.log"))return;
 fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
}
extern "C" void t8_oom_report(VmaAllocator allocator,const VkBufferCreateInfo *buffer,const VmaAllocationCreateInfo *alloc,VkResult result) {
 /* Persist the actual Vulkan failure before optional diagnostics, locks or
  * allocator statistics. This path also works when busy/diagnostics disable the dump. */
 if(buffer && alloc && result!=VK_SUCCESS)(void)lift_session_failure("buffer_allocate","vmaCreateBuffer",result,buffer->size,-1,alloc->memoryTypeBits);
 if(fd<0 || !allocator || allocator!=owner || !buffer || !alloc || __atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE))return;
 const VkPhysicalDeviceMemoryProperties *props=nullptr; vmaGetMemoryProperties(allocator,&props);
 vmaCalculateStatistics(allocator,&stats); vmaGetHeapBudgets(allocator,budgets);
 VkMemoryRequirements2 req{}; req.sType=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
 if(requirements) { VkDeviceBufferMemoryRequirements info{};info.sType=VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS;info.pCreateInfo=buffer;requirements(dev,&info,&req); }
 Writer w{};str(w,"T8_OOM schema=2 build=");str(w,build_id);str(w," run=");str(w,run_id);number(w," tick=",oom_tick());number(w," tick_freq=",tick_freq);number(w," physical_properties_available=",physical_properties_available);number(w," max_memory_allocation_count=",max_allocation_count);number(w," total_allocation_size_max=",stats.total.allocationSizeMax);number(w," total_vma_blocks=",stats.total.statistics.blockCount);number(w," total_vma_allocations=",stats.total.statistics.allocationCount);number(w," result_u32=",(uint32_t)result);number(w," size=",buffer->size);number(w," buffer_flags=",buffer->flags);number(w," usage_flags=",buffer->usage);number(w," sharing=",buffer->sharingMode);number(w," alloc_flags=",alloc->flags);number(w," alloc_usage=",alloc->usage);number(w," required_flags=",alloc->requiredFlags);number(w," preferred_flags=",alloc->preferredFlags);number(w," memory_type_bits=",alloc->memoryTypeBits);number(w," budget_extension=",ext_budget);number(w," vma_budget_enabled=",allocator_budget);number(w," requirements_available=",requirements!=nullptr);
 if(requirements) {number(w," req_size=",req.memoryRequirements.size);number(w," req_alignment=",req.memoryRequirements.alignment);number(w," req_types=",req.memoryRequirements.memoryTypeBits);}str(w,"\n");
 if(props) for(uint32_t i=0;i<props->memoryHeapCount && i<VK_MAX_MEMORY_HEAPS;i++) {const auto &h=props->memoryHeaps[i];const auto &s=stats.memoryHeap[i]; const auto &b=budgets[i];str(w,"T8_OOM_HEAP");number(w," index=",i);number(w," size=",h.size);number(w," flags=",h.flags);number(w," blocks=",s.statistics.blockCount);number(w," allocations=",s.statistics.allocationCount);number(w," block_bytes=",s.statistics.blockBytes);number(w," allocation_bytes=",s.statistics.allocationBytes);number(w," unused_ranges=",s.unusedRangeCount);number(w," largest_unused=",s.unusedRangeSizeMax);number(w," allocation_size_max=",s.allocationSizeMax);number(w," budget_estimate=",b.budget);number(w," usage_estimate=",b.usage);str(w,"\n");}
 if(props) for(uint32_t i=0;i<props->memoryTypeCount && i<VK_MAX_MEMORY_TYPES;i++) { const auto &t=props->memoryTypes[i];const auto &s=stats.memoryType[i];str(w,"T8_OOM_TYPE");number(w," index=",i);number(w," heap=",t.heapIndex);number(w," flags=",t.propertyFlags);number(w," blocks=",s.statistics.blockCount);number(w," allocations=",s.statistics.allocationCount);number(w," block_bytes=",s.statistics.blockBytes);number(w," allocation_bytes=",s.statistics.allocationBytes);number(w," largest_unused=",s.unusedRangeSizeMax);number(w," allocation_size_max=",s.allocationSizeMax);str(w,"\n"); }
 if(!w.overflow) { write_all(text,w.n); sync_dump(); }
 __atomic_store_n(&busy,0,__ATOMIC_RELEASE);
}

#include <mutex>
#include <chrono>
#include <thread>
#include "t32_drain.h"
extern "C" uint64_t t33_active_bytes(void);
extern "C" uint64_t t33_cached_vma(void);
namespace {
struct T33Row { uint64_t seq,tick,tick_ms,gfx,compute,vma,type0,active,pending,tex; unsigned drain; uint64_t draws,dispatches; char bink[48]; };
std::mutex t33_mutex;
T33Row t33_rows[512]{}; uint64_t t33_seq; char t33_bink[48]="none";
std::atomic<uint64_t> t33_gfx{},t33_compute_hash{};
uint64_t t537_draws{},t537_dispatches{};
struct Allocation { uint64_t seq,ns,submit,delta_ns,size,duration_ns; uint32_t type; int32_t result; };
Allocation allocations[4096]{}; uint64_t alloc_seq{},last_submit_ns{};
uint64_t now_ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
std::atomic<unsigned> t33_dump_state{}; // 0 idle, 1 emitting, 2 complete
thread_local bool t33_in_dump{};
}
extern "C" void t33_bink_read(const char* name) {
 if(!name) return; size_t n=strnlen(name,48); if(n<4 || n>=48 || name[n-4]!='.' || (name[n-3]|32)!='b' || (name[n-2]|32)!='i' || (name[n-1]|32)!='k') return;
 std::lock_guard lock(t33_mutex); for(size_t i=0;i<n;++i) { unsigned char c=name[i]; t33_bink[i]=(c<=32 || c>=127 || c=='=')?'_':c; } t33_bink[n]=0;
}
// Tracks handles that have actually read Bink bytes, until their close.
static bool bink_handles[1024]{};
static unsigned bink_active{};
extern "C" void t537_bink_handle(unsigned h,int active) {
 if(h>=1024)return;
 std::lock_guard lock(t33_mutex);
 if(bink_handles[h]!=bool(active)){bink_handles[h]=active; if(active){Blackbox116::Create(4,uint64_t(h)+1);++bink_active;++T63::opens;}else {Blackbox116::Life(6,4,uint64_t(h)+1);--bink_active;++T63::closes;}}
}
extern "C" int t537_bink_active(){std::lock_guard lock(t33_mutex);return bink_active!=0;}
extern "C" void t537_work(int compute) {std::lock_guard lock(t33_mutex);if(compute)++t537_dispatches;else ++t537_draws;}
extern "C" void t537_allocate(uint64_t size,uint32_t type,int32_t result,uint64_t duration) {
 auto ns=now_ns();std::lock_guard lock(t33_mutex);auto seq=++alloc_seq;
 allocations[(seq-1)%4096]={seq,ns,t33_seq,last_submit_ns?ns-last_submit_ns:0,size,duration,type,result};
}
extern "C" void t33_graphics(uint64_t h) { t33_gfx.store(h); }
extern "C" void t33_compute(uint64_t h) { t33_compute_hash.store(h); }
extern "C" void t33_submit(uint64_t tick,unsigned drain) {
 auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
 auto vma=t33_cached_vma();
 std::lock_guard lock(t33_mutex); auto seq=++t33_seq; last_submit_ns=now_ns();
 t33_rows[(seq-1)%512]={seq,tick,(uint64_t)ms,t33_gfx.load(),t33_compute_hash.load(),vma,T31::type_used[0].load(),t33_active_bytes(),t32_pending_bytes(),T32::image_bytes.load(),drain,t537_draws,t537_dispatches,{}};
 t537_draws=t537_dispatches=0;
  memcpy(t33_rows[(seq-1)%512].bink,t33_bink,sizeof t33_bink);
}
extern "C" void t33_fatal(const char* op,int32_t result) {
 // A second fatal caller must not abort the process while the owner is writing.
 // Reentry never waits on itself; other callers have a finite emergency grace.
 unsigned idle=0;
 if(!t33_dump_state.compare_exchange_strong(idle,1)) {
  if(t33_in_dump)return;
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
  while(t33_dump_state.load(std::memory_order_acquire)==1 &&
        std::chrono::steady_clock::now()<deadline) std::this_thread::yield();
  return;
 }
 t33_in_dump=true;
#ifdef __SWITCH__
 lo_ouncevk_channel_dump();
#endif
 T577::Freeze();
 static T33Row rows[512]{}; static Allocation allocs[4096]{};
 uint64_t acount=0,count=0; char bink[48]="unavailable";
 // Never hang the fatal path on a diagnostic producer that cannot release its lock.
 bool snapshot=false;
 auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(20);
 do { if(t33_mutex.try_lock()) {snapshot=true;break;} std::this_thread::yield(); }
 while(std::chrono::steady_clock::now()<deadline);
 if(snapshot) {
  count=t33_seq; acount=alloc_seq; memcpy(allocs,allocations,sizeof allocs);
  memcpy(bink,t33_bink,sizeof bink); memcpy(rows,t33_rows,sizeof rows); t33_mutex.unlock();
 }
 // One bounded batch, one durability barrier. No stderr before persistence: it
 // can block behind the very logger whose assert is terminating another thread.
 // Newest submit, newest allocations, then remaining newest submits. Explicit
 // omission counts distinguish the output budget from ring overwrites.
 static char batch[65536]; size_t used=0;
 char line[768]; auto emit=[&](int n){if(n>0 && n<(int)sizeof line && used+size_t(n)<=sizeof batch){memcpy(batch+used,line,n);used+=n;}};
 for(const auto& w:T577::windows) if(w.initialized.load(std::memory_order_acquire)) w.Dump([&](const char* text,int n){if(n>0 && used+size_t(n)<=sizeof batch){memcpy(batch+used,text,n);used+=n;}});
 const uint64_t ns=count<64?count:64, na=acount<128?acount:128;
 emit(snprintf(line,sizeof line,"T537_DUMP snapshot=%u order=newest_first submit_kept=%llu allocation_kept=%llu submit_omitted=%llu allocation_omitted=%llu\n",unsigned(snapshot),(unsigned long long)ns,(unsigned long long)na,(unsigned long long)(count-ns),(unsigned long long)(acount-na)));

 emit(snprintf(line,sizeof line,"T662_EOS mode=%s cs_done=%llu ps_done=%llu other=%llu signal=%llu gds=%llu gds_sync=%llu null_gds=%llu queued=%llu published=%llu pending=%llu tick=%llu\n",T662::Name(T662::mode.load()),(unsigned long long)T662::cs_done.load(),(unsigned long long)T662::ps_done.load(),(unsigned long long)T662::other.load(),(unsigned long long)T662::signal.load(),(unsigned long long)T662::gds.load(),(unsigned long long)T662::gds_sync.load(),(unsigned long long)T662::null_gds.load(),(unsigned long long)T662::queued.load(),(unsigned long long)T662::published.load(),(unsigned long long)T662::pending.load(),(unsigned long long)T662::last_tick.load()));
  emit(snprintf(line,sizeof line,"T33_FATAL operation=%.96s result=%d bink=%s submit_total=%llu allocation_total=%llu allocation_overwritten=%llu\n",op?op:"unknown",result,bink,(unsigned long long)count,(unsigned long long)acount,(unsigned long long)(acount>4096?acount-4096:0)));
 auto submit=[&](uint64_t i){auto &r=rows[(i-1)%512];emit(snprintf(line,sizeof line,"T33_SUBMIT seq=%llu tick=%llu tick_ms=%llu graphics_hash=%016llx compute_hash=%016llx vma_block_bytes=%llu type0_used=%llu active_bytes=%llu pending_bytes=%llu tex_image_bytes=%llu preventive=%u draws=%llu dispatches=%llu bink=%s\n",(unsigned long long)r.seq,(unsigned long long)r.tick,(unsigned long long)r.tick_ms,(unsigned long long)r.gfx,(unsigned long long)r.compute,(unsigned long long)r.vma,(unsigned long long)r.type0,(unsigned long long)r.active,(unsigned long long)r.pending,(unsigned long long)r.tex,r.drain,(unsigned long long)r.draws,(unsigned long long)r.dispatches,r.bink));};
 if(ns)submit(count);
 for(uint64_t j=0;j<na;++j){auto &a=allocs[(acount-j-1)%4096];
 emit(snprintf(line,sizeof line,"T537_ALLOC seq=%llu ns=%llu last_submit_seq=%llu since_submit_ns=%llu size=%llu duration_ns=%llu type=%u result=%d\n",(unsigned long long)a.seq,(unsigned long long)a.ns,(unsigned long long)a.submit,(unsigned long long)a.delta_ns,(unsigned long long)a.size,(unsigned long long)a.duration_ns,a.type,a.result));}
 for(uint64_t j=1;j<ns;++j)submit(count-j);
 emit(snprintf(line,sizeof line,"T537_DUMP_END submit_latest=%llu allocation_latest=%llu\n",(unsigned long long)count,(unsigned long long)acount));
 (void)lift_session_fatal_write(batch,(unsigned long)used);
 t33_in_dump=false;
 t33_dump_state.store(2,std::memory_order_release);
}
