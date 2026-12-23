// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <utility>
#include <algorithm>
#include <vk_mem_alloc.h>
#ifndef T209_ADAPTIVE_GROWTH
#define T209_ADAPTIVE_GROWTH 1
#endif
namespace T209 {
struct Policy { uint64_t committed{},threshold{}; bool allow=true; };
struct Required {uint64_t begin{},end{};};
inline thread_local Policy policy;
inline thread_local Required required;
struct PolicyScope {
 Policy previous=policy;
 PolicyScope(VmaAllocator allocator,uint64_t threshold,uint64_t incoming) {
  const VkPhysicalDeviceMemoryProperties* properties=nullptr;
  vmaGetMemoryProperties(allocator,&properties);
  VmaBudget heaps[VK_MAX_MEMORY_HEAPS]{};vmaGetHeapBudgets(allocator,heaps);
  uint64_t committed=0;
  for(uint32_t i=0;i<properties->memoryHeapCount;++i)committed+=heaps[i].statistics.blockBytes;
  const bool pressure=committed>=threshold || incoming>=threshold-committed;
  policy={committed,threshold,!T209_ADAPTIVE_GROWTH || !pressure};
 }
 ~PolicyScope(){policy=previous;}
};
// Close the aligned request only over connected existing buffers, excluding
// sources reached solely through anticipation. Existing capacity is indivisible:
// no shrinking, readback, eviction or data-authority change is performed.
template<class Ids,class Get> Required RequiredUnion(uint64_t begin,uint64_t end,const Ids& ids,Get get) {
 bool changed;
 do {
  changed=false;
  for(auto id:ids) {
   const auto [address,bytes]=get(id);const auto limit=address+bytes;
   if(address<end && begin<limit) {
    const auto lo=std::min(begin,address),hi=std::max(end,limit);
    changed|=lo!=begin || hi!=end;begin=lo;end=hi;
   }
  }
 }while(changed);
 return {begin,end};
}
}
