/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <vk_mem_alloc.h>
extern "C" void t8_oom_init(VmaAllocator allocator, VkDevice device, int budget_extension,
                             VmaAllocatorCreateFlags allocator_flags,
                             PFN_vkGetDeviceBufferMemoryRequirements requirements);
extern "C" void t8_oom_report(VmaAllocator allocator, const VkBufferCreateInfo *buffer,
                               const VmaAllocationCreateInfo *allocation, VkResult result);
