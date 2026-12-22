#include "sparse1357.h"
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <fcntl.h>
#include <unistd.h>
namespace VA1354 {
struct Intersection { uint64_t begin{},end{},guest_begin{},guest_end{};bool guest_valid{}; };
inline Intersection Intersect(uint64_t va,uint64_t size,uint64_t guest,bool mapped) {
 Intersection r{};constexpr uint64_t lo=0xfe000000ull,hi=0x100000000ull;
 if(!va||!size||va>=hi)return r;
 const auto start=va>lo?va:lo;
 if(start<va || start-va>=size)return r;
 const auto count=(size-(start-va)<hi-start)?size-(start-va):hi-start;
 if(!count)return r;r.begin=start;r.end=start+count;
 const auto delta=start-va;
 if(mapped && guest<=UINT64_MAX-delta && guest+delta<=UINT64_MAX-count){r.guest_valid=true;r.guest_begin=guest+delta;r.guest_end=r.guest_begin+count;}
 return r;
}
struct Row {uint64_t handle{},generation{},size{},va{},memory{},offset{},allocation_size{},usage{},guest{};bool live{},mapped{},queried{},eligible{};const char* kind="VMA";};
inline std::array<Row,8192> rows{};inline std::mutex mutex;inline uint64_t generation{},dropped{};
inline std::atomic<bool> enabled{},allocator_bda{},lost{};inline int fd=-1;inline char driver[256]="unknown";
inline void Write(const char* p,size_t n){if(fd<0)return;while(n){auto k=::write(fd,p,n);if(k<=0)return;p+=k;n-=k;}}
inline void Emit(const Row& r,const char* phase){
 auto x=Intersect(r.va,r.size,r.guest,r.mapped);char line[1400];int n=snprintf(line,sizeof line,"T1354 phase=%s kind=%s buffer=0x%llx generation=%llu live=%u size=%llu buffer_va=0x%llx queried=%u eligible=%u feature=%u usage=0x%llx memory_id=0x%llx allocation_offset=%llu allocation_size=%llu block_va=UNKNOWN guest_mapping=%u guest=0x%llx overlap=[0x%llx,0x%llx) overlap_guest_valid=%u overlap_guest=[0x%llx,0x%llx)\n",phase,r.kind,(unsigned long long)r.handle,(unsigned long long)r.generation,r.live,(unsigned long long)r.size,(unsigned long long)r.va,r.queried,r.eligible,unsigned(enabled.load()),(unsigned long long)r.usage,(unsigned long long)r.memory,(unsigned long long)r.offset,(unsigned long long)r.allocation_size,r.mapped,(unsigned long long)r.guest,(unsigned long long)x.begin,(unsigned long long)x.end,x.guest_valid,(unsigned long long)x.guest_begin,(unsigned long long)x.guest_end);if(n>0)Write(line,size_t(n)<sizeof line?size_t(n):sizeof line-1);
}
inline void Dump(const char* phase){
 std::unique_lock lock(mutex,std::try_to_lock);if(!lock.owns_lock()){Write("T1354 table_busy=1\n",19);return;}
 char line[512];auto n=snprintf(line,sizeof line,"T1354 phase=%s driver=%s feature=%u allocator_bda=%u dropped=%llu block_va=UNKNOWN no_memory_address_inference=1\n",phase,driver,unsigned(enabled.load()),unsigned(allocator_bda.load()),(unsigned long long)dropped);if(n>0)Write(line,size_t(n));for(auto& r:rows)if(r.handle)Emit(r,phase);if(fd>=0)::fsync(fd);
}
inline void Start(const char* path){fd=::open(path,O_CREAT|O_WRONLY|O_APPEND,0666);Dump("startup");}
inline bool Eligible(uint64_t usage,bool allocation){return !lost && enabled && (usage&0x20000u) && allocation;}
inline void Add(uint64_t h,uint64_t size,uint64_t va,uint64_t mem,uint64_t off,uint64_t allocsize,uint64_t usage,bool eligible,bool queried,const char* kind){
 std::lock_guard lock(mutex);Row* p=nullptr;for(auto& r:rows)if(!r.live){p=&r;break;}if(!p){++dropped;return;}
 *p=Row{h,++generation,size,va,mem,off,allocsize,usage,0,true,false,queried,eligible,kind};Emit(*p,"create");
}

inline void GuardLog(const char* phase){
 char line[1200];int n=snprintf(line,sizeof line,"T1357 phase=%s frozen=%u requested=%u cfg_valid=%u supported=%u enabled=%u rc=%d created=%u buffer=0x%llx size=0x%llx queried_va=0x%llx va_valid=%u reserved_candidate=[0x%llx,0x%llx) sparse_space=0x%llx max_buffer=0x%llx backing=NONE bind=NONE covers_window=%u import_seen=%u import_ge4g=%u guard_accredited=%u\n",phase,Guard1357::frozen,Guard1357::requested,Guard1357::cfg_valid,Guard1357::supported,Guard1357::feature_enabled,Guard1357::rc,Guard1357::created,(unsigned long long)Guard1357::handle,(unsigned long long)Guard1357::bytes,(unsigned long long)Guard1357::va,Guard1357::va_valid,(unsigned long long)Guard1357::va,(unsigned long long)(Guard1357::va_valid?Guard1357::va+Guard1357::bytes:0),(unsigned long long)Guard1357::sparse_space,(unsigned long long)Guard1357::max_buffer,Guard1357::CoversWindow(Guard1357::va),Guard1357::import_seen,Guard1357::import_above,Guard1357::coverage);if(n>0)Write(line,size_t(n)<sizeof line?size_t(n):sizeof line-1);if(fd>=0)::fsync(fd);
}
inline void FreezeGuard(const char* path){std::call_once(Guard1357::freeze_once,[&]{auto* f=fopen(path,"r");Guard1357::requested=Guard1357::Parse(f,Guard1357::cfg_valid);if(f)fclose(f);Guard1357::frozen=true;GuardLog("cfg_frozen");});}

inline void Guest(uint64_t h,uint64_t guest,bool mapped,const char* kind=nullptr){std::lock_guard lock(mutex);for(auto& r:rows)if(r.live&&r.handle==h){r.guest=guest;r.mapped=mapped;if(kind)r.kind=kind;Emit(r,"mapping");if(std::strcmp(r.kind,"T351")==0){Guard1357::Import(r.va);GuardLog("after_T351");}return;}}
inline void Retire(uint64_t h){std::lock_guard lock(mutex);for(auto& r:rows)if(r.live&&r.handle==h){r.live=false;return;}}
}
