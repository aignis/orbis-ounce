// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef __SWITCH__
#include "common/types.h"
#include "t8_guest_memory.h"
namespace Vulkan {class Rasterizer;}
namespace Core {
class MemoryManager {
 Vulkan::Rasterizer* rasterizer{};
public:
 static MemoryManager* Instance(){static bool once=(T8::Note("contiguous guest Memory shim active"),true);(void)once;static MemoryManager m;return &m;}
 void SetRasterizer(Vulkan::Rasterizer* r){rasterizer=r;}
#ifdef LIFT_PROFILE_ME2
 static constexpr VAddr ManagedMinimum=0x100000; // ME2 places EUD/SRT rings at 0x00100000+
#else
 static constexpr VAddr ManagedMinimum=0x400000; // same contract as f952 AddressSpace
#endif
 bool IsValidMapping(VAddr a,u64 n=0){return a>=ManagedMinimum && T8::Mapped(a,n?n:1);}
 bool IsValidGpuMapping(VAddr a,u64 n){return IsValidMapping(a,n);}
 u64 ClampRangeSize(VAddr a,u64 n){
  if(a<ManagedMinimum)return 0;
  for(auto r:T8::mapped)if(r.begin<=a && a<r.end)return std::min(n,r.end-a);
  return 0;
 }
 void CopySparseMemory(VAddr source,u8* dest,u64 size){
  if(size>UINT64_MAX-source)throw std::runtime_error("sparse read range overflow");
  std::memset(dest,0,size);
  for(auto r:T8::mapped){const auto lo=std::max({source,r.begin,u64(ManagedMinimum)}),hi=std::min(source+size,r.end);
   if(lo<hi)std::memcpy(dest+lo-source,T8::GuestToHost(lo,hi-lo),hi-lo);
  }
 }
 bool TryWriteBacking(void* address,const void* data,u64 size){
  auto a=T8::GuestOffset(address);if(!IsValidMapping(a,size))throw std::runtime_error("writeback outside captured mapping");
  std::memcpy(T8::GuestToHost(a,size),data,size);return true;
 }
};
using Memory=MemoryManager;
}
#else
#include_next "core/memory.h"
#endif
