// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <vk_mem_alloc.h>
#ifdef __SWITCH__
#include "lift_session.h"
#include <cstdio>
#endif
namespace M2 {
inline void Snapshot(VmaAllocator allocator, const char* event) {
#if defined(__SWITCH__) && !defined(ME1_DISABLE_SD_LOGS)
    VmaTotalStatistics stats{};
    vmaCalculateStatistics(allocator, &stats);
    char path[512];
    if (!lift_session_path(path, sizeof path, "sdmc:/me1/t251-memory.log")) return;
    auto* file = fopen(path, "a");
    if (!file) return;
    for (unsigned i=0; i<VK_MAX_MEMORY_TYPES; ++i) {
        const auto& s = stats.memoryType[i].statistics;
        if (!s.blockCount) continue;
        fprintf(file, "T251 build=%s run=%s event=%s memory_type=%u blocks=%u allocations=%u committed=%llu used=%llu idle=%llu\n",
            lift_session_build(), lift_session_run(), event, i, s.blockCount, s.allocationCount,
            (unsigned long long)s.blockBytes, (unsigned long long)s.allocationBytes,
            (unsigned long long)(s.blockBytes-s.allocationBytes));
    }
    fclose(file);
#endif
}

inline constexpr VkDeviceSize BlockBytes = 64ull * 1024 * 1024;
// BDA is enabled on the allocator; it does not require individual memory objects.
// VMA retains driver-required/preferred dedicated allocations and large resources.
inline VkResult CreateBuffer(VmaAllocator allocator, const VkBufferCreateInfo* buffer,
    const VmaAllocationCreateInfo* allocation, VkBuffer* handle,
    VmaAllocation* memory, VmaAllocationInfo* info) {
    auto result = vmaCreateBuffer(allocator, buffer, allocation, handle, memory, info);
    if ((result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY) &&
        !(allocation->flags & VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT)) {
        auto retry = *allocation;
        // A budget limit can reject a new block while an existing compatible hole fits.
        retry.flags &= ~VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
        retry.flags |= VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT;
        result = vmaCreateBuffer(allocator, buffer, &retry, handle, memory, info);
    }
    if (result != VK_SUCCESS) Snapshot(allocator, "failure");
    return result;
}
}
