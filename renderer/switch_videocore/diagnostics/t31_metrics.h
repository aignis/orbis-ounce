#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
namespace T31 {
inline std::atomic<uint64_t> type_used[3]{}, type_blocks[3]{}, type_block_bytes[3]{};
inline std::atomic<uint64_t> staging_peak{}, device_peak{}, va_peak{}, registered{}, visited{}, skipped{}, evicted{}, fallback{};
inline void Peak(std::atomic<uint64_t>& p, uint64_t n) {
    auto old=p.load(std::memory_order_relaxed);
    while(old<n && !p.compare_exchange_weak(old,n,std::memory_order_relaxed)) {}
}
inline bool InRange(uint64_t addr, uint64_t size, uint64_t limit=1ull<<36) {
    return addr < limit && size <= limit-addr;
}
inline void CheckVA(uint64_t addr, uint64_t size, uint64_t limit) {
    if (!InRange(addr,size,limit)) {
        std::fprintf(stderr,"NRO31_BDA_RANGE addr=%llu size=%llu limit=%llu\n",
          (unsigned long long)addr,(unsigned long long)size,(unsigned long long)limit);
        std::abort();
    }
    Peak(va_peak,addr+size);
}
}
