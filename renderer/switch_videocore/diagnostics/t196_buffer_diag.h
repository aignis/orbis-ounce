// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>
extern "C" {
void t196_init(void);
void t196_range(uint64_t original, uint64_t wanted, uint64_t aligned_begin, uint64_t aligned_end,
                 uint64_t union_begin, uint64_t union_end, uint64_t final_begin, uint64_t final_end,
                 uint64_t overlap_count, uint64_t overlap_bytes, int leap, uint64_t cpu, uint64_t gpu);
void t196_lifetime(const char* event, uint64_t id, uint64_t address, uint64_t size,
                    uint64_t cpu, uint64_t gpu, uint64_t retirement_tick);
void t196_vma_begin(uint64_t size);
void t196_vma_end(int32_t result);
PFN_vkAllocateMemory t196_wrap_allocate(PFN_vkAllocateMemory real);
}
