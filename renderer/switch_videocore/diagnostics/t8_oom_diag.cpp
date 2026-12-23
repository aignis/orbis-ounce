#include "../../../runtime/switch/source/lift_session.h"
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
 #ifndef ME1_DISABLE_SD_LOGS
 char path[512];if(!lift_session_path(path,sizeof path,"sdmc:/me1/t8-oom.log"))return;
 fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
 #endif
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
#include "t32_drain.h"
extern "C" uint64_t t33_active_bytes(void);
extern "C" uint64_t t33_cached_vma(void);
namespace {
struct T33Row { uint64_t seq,tick,tick_ms,gfx,compute,vma,type0,active,pending,tex; unsigned drain; };
std::mutex t33_mutex;
T33Row t33_rows[32]{}; uint64_t t33_seq;
std::atomic<uint64_t> t33_gfx{},t33_compute_hash{};
std::atomic_flag t33_dumped=ATOMIC_FLAG_INIT;
}
extern "C" void t33_graphics(uint64_t h) { t33_gfx.store(h); }
extern "C" void t33_compute(uint64_t h) { t33_compute_hash.store(h); }
extern "C" void t33_submit(uint64_t tick,unsigned drain) {
 auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
 auto vma=t33_cached_vma();
 std::lock_guard lock(t33_mutex); auto seq=++t33_seq;
 t33_rows[(seq-1)%32]={seq,tick,(uint64_t)ms,t33_gfx.load(),t33_compute_hash.load(),vma,T31::type_used[0].load(),t33_active_bytes(),t32_pending_bytes(),T32::image_bytes.load(),drain};
}
extern "C" void t33_fatal(const char* op,int32_t result) {
 if(t33_dumped.test_and_set()) return;
 T33Row rows[32]{}; uint64_t count;
 {std::lock_guard lock(t33_mutex); count=t33_seq; for(unsigned i=0;i<32;++i)rows[i]=t33_rows[i];}
 char line[512]; auto emit=[&](int n){if(n<=0 || n>=(int)sizeof line)return; (void)write(2,line,n); (void)lift_session_fatal_write(line,(unsigned long)n);};
 emit(snprintf(line,sizeof line,"T33_FATAL operation=%s result=%d\n",op,result));
 uint64_t start=count>32?count-31:1;
 for(uint64_t i=start;i<=count;++i){auto &r=rows[(i-1)%32];emit(snprintf(line,sizeof line,"T33_SUBMIT seq=%llu tick=%llu tick_ms=%llu graphics_hash=%016llx compute_hash=%016llx vma_block_bytes=%llu type0_used=%llu active_bytes=%llu pending_bytes=%llu tex_image_bytes=%llu preventive=%u\n",(unsigned long long)r.seq,(unsigned long long)r.tick,(unsigned long long)r.tick_ms,(unsigned long long)r.gfx,(unsigned long long)r.compute,(unsigned long long)r.vma,(unsigned long long)r.type0,(unsigned long long)r.active,(unsigned long long)r.pending,(unsigned long long)r.tex,r.drain));}

}
