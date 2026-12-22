// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "terminal_record.h"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include "gc1403.h"
extern "C" void lift_terminal_gpu_initialized();
namespace TerminalGPU {
inline std::atomic<uint64_t> reserve_failures{},vma_failures{},image_failures{};
inline std::atomic<int> first_result{};
inline std::atomic<uint64_t> first_ns{};
inline std::atomic<const char*> first_origin{"none"};
inline std::atomic<bool> first_ready{};
inline void Error(const char* origin,int rc,uint64_t bytes=0,uint32_t type=~0u){
 if(rc>=0)return;
 const int saved_errno=errno;
 const auto ns=lift_terminal_clock_ns();
 char line[512];int n=snprintf(line,sizeof line,"ns=%llu origin=%s result=%d bytes=%llu type=%u",(unsigned long long)ns,origin,rc,(unsigned long long)bytes,type);
 int expected=0;
 if(first_result.compare_exchange_strong(expected,rc)){
  first_ns.store(ns);first_origin.store(origin);first_ready.store(true,std::memory_order_release);
  if(n>0)lift_terminal_record("gpu.first_error",line,size_t(n)<sizeof line?size_t(n):sizeof line-1);
 }
 if(n>0)lift_terminal_record(origin,line,size_t(n)<sizeof line?size_t(n):sizeof line-1);
 errno=saved_errno;
}
inline void Reservation(bool admitted,int rc,uint64_t bytes,uint32_t type){
 if(rc>=0)return;
 ++reserve_failures;Error(admitted?"gpu.reserve.driver":"gpu.reserve.admission",rc,bytes,type);
}
inline void Vma(int rc,uint64_t bytes){if(rc<0){++vma_failures;Error("gpu.vma.failure",rc,bytes);}}
inline void Image(int rc,uint64_t bytes){if(rc<0){++image_failures;Error("gpu.image.failure",rc,bytes);}}
}

namespace TerminalGPU {
// Contention is not an empty budget: omit all numerical samples.
inline size_t Unavailable(char* out,size_t capacity){
 if(!out || !capacity)return 0;
 int n=snprintf(out,capacity,"gpu_valid=0 gpu_state=unavailable reason=budget_contended truncated=0");
 if(n<0){out[0]=0;return 0;}
 if(size_t(n)>=capacity){constexpr char suffix[]=" truncated=1";if(capacity>sizeof suffix)std::memcpy(out+capacity-sizeof suffix,suffix,sizeof suffix);return capacity-1;}
 return size_t(n);
}
struct Values {uint64_t total_limit{},host_limit{},total{},host{},rejected{},accounting_errors{},live{},peak{},returned{},tracking_errors{};unsigned valid{},mode{};};
inline size_t Format(char* out,size_t capacity,const Values& v){
 if(!capacity || !out)return 0;
 const auto all=Recovery1403::Compute(v.total_limit,v.mode),host=Recovery1403::Compute(v.host_limit,v.mode);
 const bool ready=first_ready.load(std::memory_order_acquire);
 int n=snprintf(out,capacity,"gpu_valid=%u scope=VMA_admission_including_inflight total=%llu host_visible=%llu total_limit=%llu host_visible_limit=%llu rejected=%llu accounting_errors=%llu driver_live=%llu driver_peak=%llu returned_to_driver=%llu tracking_errors=%llu reserve_failures=%llu vma_failures=%llu image_failures=%llu first_valid=%u first_result=%d first_ns=%llu first_origin=%s gc_mode=%u gc_total=%llu/%llu/%llu gc_host=%llu/%llu/%llu gc_legacy=%llu/%llu/%llu truncated=0",v.valid,(unsigned long long)v.total,(unsigned long long)v.host,(unsigned long long)v.total_limit,(unsigned long long)v.host_limit,(unsigned long long)v.rejected,(unsigned long long)v.accounting_errors,(unsigned long long)v.live,(unsigned long long)v.peak,(unsigned long long)v.returned,(unsigned long long)v.tracking_errors,(unsigned long long)reserve_failures.load(),(unsigned long long)vma_failures.load(),(unsigned long long)image_failures.load(),ready,ready?first_result.load():0,(unsigned long long)(ready?first_ns.load():0),ready?first_origin.load():"unavailable",v.mode,(unsigned long long)all.trigger,(unsigned long long)all.pressure,(unsigned long long)all.critical,(unsigned long long)host.trigger,(unsigned long long)host.pressure,(unsigned long long)host.critical,(unsigned long long)Recovery1403::Scale(1900*Recovery1403::MiB,v.mode),(unsigned long long)Recovery1403::Scale(2050*Recovery1403::MiB,v.mode),(unsigned long long)Recovery1403::Scale(2200*Recovery1403::MiB,v.mode));
 if(n<0){out[0]=0;return 0;}
 if(size_t(n)>=capacity){constexpr char suffix[]=" truncated=1";if(capacity>sizeof suffix)std::memcpy(out+capacity-sizeof suffix,suffix,sizeof suffix);return capacity-1;}
 return size_t(n);
}
}
