#include "va1354.h"
#pragma once
#include "t351_host_import_plan.h"
#include "t376_metrics.h"
#include "t8_frame_profile.h"
#include <vk_mem_alloc.h>
#include <cstdint>
#include <cstdio>
#include <mutex>
#ifdef __SWITCH__
#include "common/logging/log.h"
#include "lift_session.h"
#include "ouncevk_channel_tap.h"
#endif
namespace T351 {
struct Imported { VkDevice dev{}; VkDeviceMemory mem{}; VkBuffer buffer{}; VkDeviceSize size{},atom{}; bool mapped{}; bool host_coherent{}; VkBufferUsageFlags va_usage{}; };
inline Imported imported;
inline bool enabled=false;
inline bool Create(VkPhysicalDevice physical,VkDevice device,void* host,uint64_t size,VkBufferUsageFlags usage,bool available=true) {
 auto &d=VULKAN_HPP_DEFAULT_DISPATCHER;
 VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
 VkPhysicalDeviceMaintenance3Properties m3{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES,&hp};
 VkPhysicalDeviceMaintenance4Properties m4{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES,&m3};
 VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&m4};
 d.vkGetPhysicalDeviceProperties2(physical,&props);
 Limits limits{m4.maxBufferSize,m3.maxMemoryAllocationSize,hp.minImportedHostPointerAlignment,props.properties.limits.nonCoherentAtomSize,props.properties.limits.minStorageBufferOffsetAlignment,props.properties.limits.maxStorageBufferRange,props.properties.limits.maxUniformBufferRange,props.properties.limits.minUniformBufferOffsetAlignment};
 VkMemoryRequirements req{}; VkMemoryHostPointerPropertiesEXT ptr{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT}; uint32_t type=UINT32_MAX;
 auto report=[&](const char* step,VkResult result,bool success) {
  char line[512]; int n=std::snprintf(line,sizeof line,"T351_HOST_IMPORT success=%d step=%s VkResult=%d ptr=%p size=%llu host_alignment=%llu maxBufferSize=%llu maxMemoryAllocationSize=%llu req.size=%llu req.memoryTypeBits=0x%x hostPointerMemoryTypeBits=0x%x type_index=%u\n",success,step,(int)result,host,(unsigned long long)size,(unsigned long long)limits.host_alignment,(unsigned long long)limits.max_buffer,(unsigned long long)limits.max_allocation,(unsigned long long)req.size,req.memoryTypeBits,ptr.memoryTypeBits,type);
#ifdef __SWITCH__
  if(success) { LOG_INFO(Render_Vulkan, "{}", line); }
  else { LOG_ERROR(Render_Vulkan, "{}", line); }
  if(n>0) lift_session_fatal_write(line,(unsigned long)(n<(int)sizeof line?n:(int)sizeof line-1));
#else
  if(n>0) std::fputs(line,stderr);
#endif
  return success;
 };
 if(!available)return report("extension_unavailable",VK_ERROR_EXTENSION_NOT_PRESENT,false);
 if(!host || size>UINT32_MAX || !SingleBufferSupported(size,(uintptr_t)host,limits))return report("input_limits",VK_ERROR_INITIALIZATION_FAILED,false);
 auto query=(PFN_vkGetMemoryHostPointerPropertiesEXT)d.vkGetDeviceProcAddr(device,"vkGetMemoryHostPointerPropertiesEXT");if(!query)return report("get_device_proc_addr",VK_ERROR_EXTENSION_NOT_PRESENT,false);
 VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,nullptr,VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
 VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,&ext};bc.size=size;bc.usage=usage;bc.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 VkBuffer b{}; VkResult result=d.vkCreateBuffer(device,&bc,nullptr,&b);if(result!=VK_SUCCESS)return report("vkCreateBuffer",result,false);
 VkMemoryDedicatedRequirements dedicated_req{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
 VkMemoryRequirements2 req2{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,&dedicated_req};
 VkBufferMemoryRequirementsInfo2 req_info{VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,nullptr,b};
 d.vkGetBufferMemoryRequirements2(device,&req_info,&req2);req=req2.memoryRequirements;
 if(dedicated_req.requiresDedicatedAllocation){d.vkDestroyBuffer(device,b,nullptr);return report("requires_dedicated_allocation",VK_ERROR_FEATURE_NOT_PRESENT,false);}
 if(req.size>size){d.vkDestroyBuffer(device,b,nullptr);return report("requirements_exceed_arena",VK_ERROR_INITIALIZATION_FAILED,false);}
 result=query(device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,host,&ptr);
 if(result!=VK_SUCCESS){d.vkDestroyBuffer(device,b,nullptr);return report("vkGetMemoryHostPointerPropertiesEXT",result,false);}
 VkPhysicalDeviceMemoryProperties mp{};d.vkGetPhysicalDeviceMemoryProperties(physical,&mp);uint32_t bits=req.memoryTypeBits&ptr.memoryTypeBits;
 bool host_coherent=false;
 for(uint32_t i=0;i<mp.memoryTypeCount;i++)if((bits&(1u<<i))&&(mp.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)){type=i;host_coherent=(mp.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)!=0;if(host_coherent)break;}
 if(type==UINT32_MAX){d.vkDestroyBuffer(device,b,nullptr);return report("memory_type",VK_ERROR_FEATURE_NOT_PRESENT,false);}
 VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,nullptr,VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
 VkImportMemoryHostPointerInfoEXT imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,&flags,VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,host};
 VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,&imp,req.size,type};VkDeviceMemory mem{};
 result=d.vkAllocateMemory(device,&ai,nullptr,&mem);if(result!=VK_SUCCESS){d.vkDestroyBuffer(device,b,nullptr);return report("vkAllocateMemory",result,false);}
 result=d.vkBindBufferMemory(device,b,mem,0);if(result!=VK_SUCCESS){d.vkDestroyBuffer(device,b,nullptr);d.vkFreeMemory(device,mem,nullptr);return report("vkBindBufferMemory",result,false);}
 void* map{};result=d.vkMapMemory(device,mem,0,req.size,0,&map);if(result!=VK_SUCCESS){d.vkDestroyBuffer(device,b,nullptr);d.vkFreeMemory(device,mem,nullptr);return report("vkMapMemory",result,false);}
 imported={device,mem,b,req.size,limits.atom,true,host_coherent,bc.usage};
 static std::once_flag host_coherent_log_once;
 std::call_once(host_coherent_log_once, [host_coherent] {
  char hc_line[64];
  int hc_n=std::snprintf(hc_line,sizeof hc_line,"t351.host_coherent=%d\n",host_coherent?1:0);
#ifdef __SWITCH__
  LOG_INFO(Render_Vulkan, "t351.host_coherent={}", host_coherent?1:0);
  if(hc_n>0) lift_session_fatal_write(hc_line,(unsigned long)(hc_n<(int)sizeof hc_line?hc_n:(int)sizeof hc_line-1));
#else
  if(hc_n>0) std::fputs(hc_line,stderr);
#endif
 });
#ifdef __SWITCH__
 lo_ouncevk_channel_range((uintptr_t)host,req.size,(uint64_t)b,1);
#endif
 return report("complete",VK_SUCCESS,true);
}
inline std::vector<Range> pending_ranges;
inline std::mutex pending_mutex;
inline bool QueueFlush(uint64_t offset,uint64_t size) {
 if(imported.host_coherent)return true;
 T8::Profile::CpScope timer{T8::Profile::cp_t351_flush_ns};
 if(!size)return true;
 Range r{};if(!AlignRange(offset,size,imported.size,imported.atom,r))return false;
 std::lock_guard lock(pending_mutex);pending_ranges.push_back(r);return true;
}
inline bool FlushPending(std::vector<Range>& local) {
 if(imported.host_coherent){local.clear();return true;}
 T8::Profile::CpScope timer{T8::Profile::cp_t351_flush_ns};
 {std::lock_guard lock(pending_mutex);local.swap(pending_ranges);}
 if(local.empty())return true;
 MergeRanges(local);std::vector<VkMappedMemoryRange> ranges;ranges.reserve(local.size());uint64_t bytes=0;
 for(auto r:local){ranges.push_back(VkMappedMemoryRange{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,nullptr,imported.mem,r.offset,r.size});bytes+=r.size;}
 if(VULKAN_HPP_DEFAULT_DISPATCHER.vkFlushMappedMemoryRanges(imported.dev,(uint32_t)ranges.size(),ranges.data())!=VK_SUCCESS){
  std::lock_guard lock(pending_mutex);pending_ranges.insert(pending_ranges.end(),local.begin(),local.end());return false;
 }
 ++T376::flushes;T376::flush_bytes+=bytes;return true;
}
inline void Submitted() {}
inline void SubmitFailed(const std::vector<Range>& local) {if(imported.host_coherent||local.empty())return;std::lock_guard lock(pending_mutex);pending_ranges.insert(pending_ranges.end(),local.begin(),local.end());}
inline void Destroy() { VA1354::Retire((uint64_t)imported.buffer);{std::lock_guard lock(pending_mutex);pending_ranges.clear();}auto &d=VULKAN_HPP_DEFAULT_DISPATCHER;if(!imported.buffer)return;
#ifdef __SWITCH__
 lo_ouncevk_channel_range(0,0,(uint64_t)imported.buffer,0);
#endif
 if(imported.mapped)d.vkUnmapMemory(imported.dev,imported.mem);d.vkDestroyBuffer(imported.dev,imported.buffer,nullptr);d.vkFreeMemory(imported.dev,imported.mem,nullptr);imported={};}
inline bool Sync(uint64_t offset,uint64_t size,bool flush) {Range r{};if(!AlignRange(offset,size,imported.size,imported.atom,r))return false;VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,nullptr,imported.mem,r.offset,r.size};auto &d=VULKAN_HPP_DEFAULT_DISPATCHER;auto result=flush?d.vkFlushMappedMemoryRanges(imported.dev,1,&range):d.vkInvalidateMappedMemoryRanges(imported.dev,1,&range);if(result==VK_SUCCESS){if(flush){++T376::flushes;T376::flush_bytes+=r.size;}else ++T376::invalidates;}return result==VK_SUCCESS;}
}
