// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "blackbox116.h"
namespace Blackbox116 {
// Flags: bit0 unknown resource, bit1 range exceeds capacity, bit2 arithmetic
// overflow, bit3 unknown contemporaneous scheduler tick, bit4 parameter overflow.
inline uint64_t Bounds(uint64_t offset,uint64_t size,const Resource& r) {
 if(size>UINT64_MAX-offset)return 4;
 if(!r.generation || !r.size)return 1;
 return offset>r.size || size>r.size-offset ? 2:0;
}
template<class P> void RecordCommand(uint64_t op,uint64_t sk,uint64_t sh,uint64_t dk,uint64_t dh,const P& p,uint64_t flags=0) {
 if(!Recording())return;
 CommandRow row{.cpu_ns=ClockNs(),.tick=current_tick.load(),.completed=completed_tick.load(),.opcode=op,.flags=flags|8,.bytes=sizeof(P)};
 row.src=Lookup(sk,sh);row.dst=Lookup(dk,dh);
 if((sh&&!row.src.generation)||(dh&&!row.dst.generation))row.flags|=1;
 if(sizeof(P)>row.parameters.size())row.flags|=16;
 std::memcpy(row.parameters.data(),&p,std::min(sizeof(P),row.parameters.size()));commands.Publish(row);
}
// Forward the original Vulkan call exactly once, with identical arguments.
// ArrayProxy also accepts single regions; no allocation or GPU query is added.
struct Command {
 vk::CommandBuffer cb;
 explicit Command(vk::CommandBuffer c):cb(c){}
 void copyBuffer(vk::Buffer s,vk::Buffer d,vk::ArrayProxy<const vk::BufferCopy> regions) {
  auto sr=Lookup(1,Id(s)),dr=Lookup(1,Id(d));
  for(const auto& r:regions)RecordCommand(1,1,Id(s),1,Id(d),r,Bounds(r.srcOffset,r.size,sr)|Bounds(r.dstOffset,r.size,dr));
  cb.copyBuffer(s,d,regions);
 }
 void fillBuffer(vk::Buffer d,vk::DeviceSize offset,vk::DeviceSize size,uint32_t value) {
  auto r=Lookup(1,Id(d));uint64_t n=size==VK_WHOLE_SIZE && offset<=r.size ? r.size-offset:size;
  std::array<uint64_t,3> p={offset,size,value};RecordCommand(2,0,0,1,Id(d),p,Bounds(offset,n,r));cb.fillBuffer(d,offset,size,value);
 }
 void updateBuffer(vk::Buffer d,vk::DeviceSize offset,vk::DeviceSize size,const void* data) {
  std::array<uint64_t,2> p={offset,size};RecordCommand(3,0,0,1,Id(d),p,Bounds(offset,size,Lookup(1,Id(d))));cb.updateBuffer(d,offset,size,data);
 }
 void copyImage(vk::Image s,vk::ImageLayout sl,vk::Image d,vk::ImageLayout dl,vk::ArrayProxy<const vk::ImageCopy> rs) {
  for(const auto& r:rs){struct P{vk::ImageCopy r;vk::ImageLayout s,d;}p{r,sl,dl};RecordCommand(4,3,Id(s),3,Id(d),p);}cb.copyImage(s,sl,d,dl,rs);
 }
 void copyBufferToImage(vk::Buffer s,vk::Image d,vk::ImageLayout layout,vk::ArrayProxy<const vk::BufferImageCopy> rs) {
  for(const auto& r:rs){struct P{vk::BufferImageCopy r;vk::ImageLayout l;}p{r,layout};RecordCommand(5,1,Id(s),3,Id(d),p);}cb.copyBufferToImage(s,d,layout,rs);
 }
 void copyImageToBuffer(vk::Image s,vk::ImageLayout layout,vk::Buffer d,vk::ArrayProxy<const vk::BufferImageCopy> rs) {
  for(const auto& r:rs){struct P{vk::BufferImageCopy r;vk::ImageLayout l;}p{r,layout};RecordCommand(6,3,Id(s),1,Id(d),p);}cb.copyImageToBuffer(s,layout,d,rs);
 }
 void blitImage(vk::Image s,vk::ImageLayout sl,vk::Image d,vk::ImageLayout dl,vk::ArrayProxy<const vk::ImageBlit> rs,vk::Filter filter) {
  for(const auto& r:rs){struct P{vk::ImageBlit r;vk::ImageLayout s,d;vk::Filter f;}p{r,sl,dl,filter};RecordCommand(7,3,Id(s),3,Id(d),p);}cb.blitImage(s,sl,d,dl,rs,filter);
 }
 void clearColorImage(vk::Image d,vk::ImageLayout layout,const vk::ClearColorValue& value,vk::ArrayProxy<const vk::ImageSubresourceRange> rs) {
  for(const auto& r:rs){struct P{vk::ImageSubresourceRange r;vk::ClearColorValue v;vk::ImageLayout l;}p{r,value,layout};RecordCommand(8,0,0,3,Id(d),p);}cb.clearColorImage(d,layout,value,rs);
 }
 void clearDepthStencilImage(vk::Image d,vk::ImageLayout layout,const vk::ClearDepthStencilValue& value,vk::ArrayProxy<const vk::ImageSubresourceRange> rs) {
  for(const auto& r:rs){struct P{vk::ImageSubresourceRange r;vk::ClearDepthStencilValue v;vk::ImageLayout l;}p{r,value,layout};RecordCommand(9,0,0,3,Id(d),p);}cb.clearDepthStencilImage(d,layout,value,rs);
 }
 void pipelineBarrier2(const vk::DependencyInfo& info) {
  for(uint32_t i=0;i<info.imageMemoryBarrierCount;++i){const auto& r=info.pImageMemoryBarriers[i];RecordCommand(10,3,Id(r.image),3,Id(r.image),r,r.pNext?16:0);}
  for(uint32_t i=0;i<info.bufferMemoryBarrierCount;++i){const auto& r=info.pBufferMemoryBarriers[i];RecordCommand(11,1,Id(r.buffer),1,Id(r.buffer),r,r.pNext?16:0);}
  cb.pipelineBarrier2(info);
 }
};
}
