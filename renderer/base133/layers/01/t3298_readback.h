// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from tests/t8b_native/readback.cpp, project contributors (Git history).
// Reuses Vulkan/VMA transfer + host visibility, without libpng dependency.
#include "lift_capture_exit.h"
static void switch_scene_readback(const Vulkan::Instance& instance,Vulkan::Scheduler& scheduler,
 vk::Image image,vk::Format format,u32 width,u32 height,uint64_t sequence,uint64_t ns){
 uint64_t mark=0;if(!lift_capture_image_claim(&mark))return;
 VkBuffer buffer{};VmaAllocation allocation{};auto allocator=instance.GetAllocator();
 try {
  if(format!=vk::Format::eB8G8R8A8Srgb && format!=vk::Format::eR8G8B8A8Srgb)throw std::runtime_error("image_format");
  if(!width||!height||width>8192||height>8192)throw std::runtime_error("image_dimensions");
  const size_t bytes=size_t(width)*height*4;
  VkBufferCreateInfo bi{.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
  VmaAllocationCreateInfo ai{.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT,.usage=VMA_MEMORY_USAGE_AUTO_PREFER_HOST};VmaAllocationInfo mapped{};
  if(vmaCreateBuffer(allocator,&bi,&ai,&buffer,&allocation,&mapped)!=VK_SUCCESS)throw std::runtime_error("image_allocation");
  scheduler.EndRendering();auto cmd=scheduler.CommandBuffer();
  vk::BufferImageCopy copy{.imageSubresource={vk::ImageAspectFlagBits::eColor,0,0,1},.imageExtent={width,height,1}};
  Blackbox116::Command(cmd).copyImageToBuffer(image,vk::ImageLayout::eTransferSrcOptimal,vk::Buffer(buffer),copy);
  vk::BufferMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eTransfer,.srcAccessMask=vk::AccessFlagBits2::eTransferWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer(buffer),.offset=0,.size=bytes};
  Blackbox116::Command(cmd).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&barrier});scheduler.Finish();
  if(vmaInvalidateAllocation(allocator,allocation,0,bytes)!=VK_SUCCESS||!mapped.pMappedData)throw std::runtime_error("image_invalidate");
  lift_capture_image_save(static_cast<const unsigned char*>(mapped.pMappedData),width,height,format==vk::Format::eB8G8R8A8Srgb,mark,ns,sequence);
 }catch(const std::exception& e){std::fprintf(stderr,"SCENE_READBACK_GPU_ERROR %s\n",e.what());lift_capture_image_fail("image_gpu",EIO);}
 if(buffer)vmaDestroyBuffer(allocator,buffer,allocation);
}
