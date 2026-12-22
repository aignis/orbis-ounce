#pragma once
#include <algorithm>
#include "t514_budget.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <unordered_map>
#include <vk_mem_alloc.h>
#ifdef __SWITCH__
extern "C" size_t heapGetTotalSize(void);
#endif
#ifndef T292_BUFFER_GC
#define T292_BUFFER_GC 1
#endif
#ifndef T292_BUDGET_MIB
#define T292_BUDGET_MIB 0
#endif
extern "C" void t305_budget_register(uint64_t budget) __attribute__((weak));
extern "C" void t305_gc_record_evicted(uint64_t bytes) __attribute__((weak));
namespace T292 {
#ifdef T292_PC_BANK
inline std::function<void(bool)> bank;
inline bool bank_pending = false;
#endif
inline uint64_t Budget() {
    static const uint64_t result = [] {
#ifdef __SWITCH__
        const uint64_t heap = heapGetTotalSize();
#else
        const uint64_t heap = 8ull << 30;
#endif
        const uint64_t budget = T292_BUDGET_MIB ? uint64_t(T292_BUDGET_MIB) * 1024 * 1024
                                              : std::min<uint64_t>(heap / 4, 2ull << 30);
        std::fprintf(stderr, "T292_BUDGET heap=%llu soft=%llu vma_limit=%llu gc=%d\n",
                     (unsigned long long)heap, (unsigned long long)budget,
                     (unsigned long long)T514::Limit, T292_BUFFER_GC);
        if (t305_budget_register) t305_budget_register(budget);
        return budget;
    }();
    return result;
}
inline uint64_t BlockBytes(VmaAllocator allocator) {
    VmaTotalStatistics stats{};
    vmaCalculateStatistics(allocator, &stats);
    return stats.total.statistics.blockBytes;
}
// GPU thread only. Separate side table preserves the exact27 Buffer ABI.
inline std::unordered_map<const void*, uint64_t> last_use;
inline void Touch(const void* buffer, uint64_t tick) { last_use[buffer] = tick; }
inline bool Old(const void* buffer, uint64_t tick) {
    const auto it = last_use.find(buffer);
    return it != last_use.end() && it->second < tick;
}
inline void RecordEvicted(uint64_t bytes) {
    if (bytes && t305_gc_record_evicted) t305_gc_record_evicted(bytes);
}
}
