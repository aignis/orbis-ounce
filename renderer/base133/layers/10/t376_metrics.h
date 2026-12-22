#pragma once
#include <atomic>
#include <cstdint>
namespace T376 {
inline std::atomic<uint64_t> flushes{}, flush_bytes{}, read_memory_calls{}, invalidates{};
}
