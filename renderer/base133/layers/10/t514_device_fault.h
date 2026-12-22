// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include "t8_diag_switches.h"
#ifdef __SWITCH__
#include "lift_session.h"
#include "../../../../runtime/switch/source/o2o_config.h"
#endif
namespace T514 {
inline bool fault_enabled{}, checkpoints_enabled{};
inline constexpr char checkpoint[] = "guest command buffer submission";
inline void Checkpoint(VkCommandBuffer cmd) {
 if (checkpoints_enabled && VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdSetCheckpointNV)
  VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdSetCheckpointNV(cmd, checkpoint);
}
inline void DeviceLost(VkDevice device, VkQueue queue, const char* site) {
 char path[512] = "t8-fatal.log";
#ifdef __SWITCH__
 if (!lift_session_path(path, sizeof path, O2O_DATA_ROOT "t8-fatal.log")) return;
#endif
 const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
 if (fd < 0) return;
 dprintf(fd, "T514 device_lost site=%s EOP=%u Hash=%u fault=%u checkpoints=%u\n",
  site, T8::Diag::Get(T8_DIAG_EOP), T8::Diag::Get(T8_DIAG_HASH), fault_enabled, checkpoints_enabled);
 if (fault_enabled && VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceFaultInfoEXT) {
  VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
  auto query = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceFaultInfoEXT;
  VkResult rc = query(device, &counts, nullptr);
  dprintf(fd, "T514 fault_counts rc=%d addresses=%u vendors=%u\n", rc, counts.addressInfoCount, counts.vendorInfoCount);
  if (rc == VK_SUCCESS) {
   VkDeviceFaultAddressInfoEXT addresses[64]{};
   VkDeviceFaultVendorInfoEXT vendors[16]{};
   counts.addressInfoCount = counts.addressInfoCount < 64 ? counts.addressInfoCount : 64;
   counts.vendorInfoCount = counts.vendorInfoCount < 16 ? counts.vendorInfoCount : 16;
   counts.vendorBinarySize = 0;
   VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
   info.pAddressInfos = addresses; info.pVendorInfos = vendors;
   rc = query(device, &counts, &info);
   dprintf(fd, "T514 fault_info rc=%d description=%.*s\n", rc, VK_MAX_DESCRIPTION_SIZE, info.description);
   for (unsigned i=0; i<counts.addressInfoCount && i<64; ++i)
    dprintf(fd, "T514 VA=0x%llx precision=%llu type=%u\n", (unsigned long long)addresses[i].reportedAddress,
     (unsigned long long)addresses[i].addressPrecision, addresses[i].addressType);
   for (unsigned i=0; i<counts.vendorInfoCount && i<16; ++i)
    dprintf(fd, "T514 vendor=%.*s code=%llu data=%llu\n", VK_MAX_DESCRIPTION_SIZE, vendors[i].description,
     (unsigned long long)vendors[i].vendorFaultCode, (unsigned long long)vendors[i].vendorFaultData);
  }
 }
 if (checkpoints_enabled && VULKAN_HPP_DEFAULT_DISPATCHER.vkGetQueueCheckpointDataNV) {
  VkCheckpointDataNV data[64]{};
  for(auto& item:data) item.sType=VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
  uint32_t count=64;
  VULKAN_HPP_DEFAULT_DISPATCHER.vkGetQueueCheckpointDataNV(queue, &count, data);
  for(unsigned i=0;i<count && i<64;++i)
   dprintf(fd,"T514 checkpoint stage=%u marker=%p\n",data[i].stage,data[i].pCheckpointMarker);
 }
 fsync(fd); close(fd);
}
}
