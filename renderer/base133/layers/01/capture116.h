// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "blackbox116.h"
namespace Blackbox116 {
// Thread local scratch avoids a large recording-thread stack frame and allocations.
inline thread_local Dispatch scratch;
template<class Writes,class Push> void Capture(uint64_t tick,uint64_t done,vk::Pipeline pipeline,uint64_t shader,
 const Writes& writes,const Push& push,bool indirect,uint64_t x,uint64_t y,uint64_t z,
 vk::Buffer args={},uint64_t base=0,uint64_t argsize=0,bool direct_addresses=false) {
 if(!Recording())return;
 auto& d=scratch;
 d.cpu_ns=ClockNs();
 d.tick=tick;d.completed=done;d.pipeline=Id(pipeline);d.shader=shader;d.indirect=indirect;
 d.x=x;d.y=y;d.z=z;d.count=0;d.flags=0;d.push_size=sizeof(Push);
 current_tick=tick;completed_tick=done;
 d.arguments=Use(1,Id(args),tick,d.flags);d.arguments.offset=base;d.arguments.size=argsize;
 if(sizeof(Push)>PushBytes)d.flags|=PushOverflow;
 std::memcpy(d.push.data(),&push,std::min(sizeof(Push),PushBytes));
 for(const auto& w:writes) for(uint32_t i=0;i<w.descriptorCount;++i) {
  if(d.count==MaxBindings){d.flags|=Overflow;continue;}
  auto& b=d.bindings[d.count++];b={};b.binding=w.dstBinding;b.element=w.dstArrayElement+i;b.type=uint64_t(w.descriptorType);
  if(w.pBufferInfo) {
   const auto& v=w.pBufferInfo[i];b.resource=Use(1,Id(v.buffer),tick,d.flags);b.resource.offset=v.offset;b.resource.size=v.range;
  } else if(w.pImageInfo) {
   const auto& v=w.pImageInfo[i];b.resource=Use(2,Id(v.imageView),tick,d.flags);b.sampler=Id(v.sampler);b.layout=uint64_t(v.imageLayout);
  } else d.flags|=UnknownResource;
 }
 // BDA page-table content is GPU-addressed mutable data, not a descriptor array.
 // This flag prevents an apparently complete row from asserting BDA coverage.
 if(direct_addresses)d.flags|=DirectAddresses;
 // Clear stale tails so the persisted fixed-size record never includes old bindings.
 for(size_t i=d.count;i<MaxBindings;++i)d.bindings[i]={};
 dispatches.Publish(d);
}
}
