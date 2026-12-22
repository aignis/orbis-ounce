// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vk_mem_alloc.h>
#include "t718_image_recovery.h"
#include "t514_budget.h"
#include "lift_session.h"
namespace T881 {
// Only the allocating thread records requests. No allocation, locks, or GPU work.
struct Request { uint64_t size, committed; uint32_t type; int32_t result; bool admitted; };
struct Context {
 Request requests[32]{}; unsigned count{}, omitted{};
};
inline thread_local Context* active{};
struct Scope {
 Context* previous;
 explicit Scope(Context& c):previous(active){active=&c;}
 ~Scope(){active=previous;}
};
inline void Observe(uint64_t size, uint32_t type, int32_t result, bool admitted, uint64_t committed) {
 if(!active)return;
 if(active->count==32){++active->omitted;return;}
 active->requests[active->count++]={size,committed,type,result,admitted};
}
inline void Persist(const Context& c, const VkImageCreateInfo& image,
 const VmaAllocationCreateInfo& alloc, const VkMemoryRequirements& req,
 VkResult query, VkResult result, const T718::Summary& s, uint64_t returned) {
 char line[2048], batch[8192]; size_t used=0;
 auto append=[&](int n){if(n>0 && n<int(sizeof line) && used+size_t(n)<=sizeof batch){std::memcpy(batch+used,line,n);used+=n;}};
 int n=std::snprintf(line,sizeof line,
 "T881_IMAGE schema=1 build=%s run=%s width=%u height=%u depth=%u type=%u fmt=%u flags=%u usage=%u tiling=%u samples=%u mips=%u layers=%u sharing=%u initial_layout=%u alloc_flags=%u alloc_usage=%u required_flags=%u preferred_flags=%u requested_types=%u pool_present=%u query=%d req_valid=%u req=%llu align=%llu req_types=%u result=%d visited=%llu candidates=%llu retired=%llu current=%llu download=%llu modified=%llu overlap=%llu scan_limit=%u retire_limit=%u ns=%llu returned=%llu requests=%u omitted=%u limit=%llu\n",
 lift_session_build(),lift_session_run(),image.extent.width,image.extent.height,image.extent.depth,
 unsigned(image.imageType),unsigned(image.format),image.flags,image.usage,unsigned(image.tiling),unsigned(image.samples),image.mipLevels,image.arrayLayers,unsigned(image.sharingMode),unsigned(image.initialLayout),alloc.flags,unsigned(alloc.usage),alloc.requiredFlags,alloc.preferredFlags,alloc.memoryTypeBits,unsigned(alloc.pool!=nullptr),int(query),unsigned(query==VK_SUCCESS),
 (unsigned long long)req.size,(unsigned long long)req.alignment,req.memoryTypeBits,int(result),
 (unsigned long long)s.visited,(unsigned long long)s.candidates,(unsigned long long)s.retired,
 (unsigned long long)s.excluded[T718::Current],(unsigned long long)s.excluded[T718::Download],
 (unsigned long long)s.excluded[T718::Modified],(unsigned long long)s.excluded[T718::Overlap],
 unsigned(s.scan_limited),unsigned(s.retire_limited),(unsigned long long)s.elapsed_ns,
 (unsigned long long)returned,c.count,c.omitted,(unsigned long long)T514::Limit);
 append(n);
 for(unsigned i=0;i<c.count;++i){const auto& q=c.requests[i];
  n=std::snprintf(line,sizeof line,"T881_REQUEST schema=1 index=%u size=%llu type=%u result=%d admitted=%u committed=%llu\n",i,(unsigned long long)q.size,q.type,q.result,unsigned(q.admitted),(unsigned long long)q.committed);
  append(n);
 }
 if(used)lift_session_fatal_write(batch,used);
}
}
