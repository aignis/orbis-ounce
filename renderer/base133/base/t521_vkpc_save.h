// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
namespace T521 {
// SAMPLER: successful periodic saves, cumulative snapshot+write nanoseconds,
// and payload bytes of the latest successful save (without the cache header).
inline std::atomic<uint64_t> pipelines{}, saves{}, save_ns{}, bytes{};
enum class Reason : uint64_t { None, EmptyDirectory, NoNewPipelines, Interval, WriteError, Busy, NoHandle, BlobError };
inline const char* ReasonName(Reason r) {
 switch(r) {case Reason::EmptyDirectory:return "empty_directory";case Reason::NoNewPipelines:return "no_new_pipelines";case Reason::Interval:return "interval";case Reason::WriteError:return "write_error";case Reason::Busy:return "busy";case Reason::NoHandle:return "no_handle";case Reason::BlobError:return "blob_error";default:return "none";}
}
inline std::atomic<Reason> first_skip{Reason::None}, last_skip{Reason::None};
inline std::atomic<uint64_t> skip_counts[8]{};
inline void Skip(Reason reason) { auto empty=Reason::None; first_skip.compare_exchange_strong(empty,reason,std::memory_order_relaxed); last_skip.store(reason,std::memory_order_relaxed); ++skip_counts[unsigned(reason)]; }
constexpr uint64_t IntervalNs=60ull*1000*1000*1000;
struct Cadence {
 uint64_t last_attempt{}, saved_generation{};
 explicit Cadence(uint64_t now):last_attempt(now){}
 bool Due(uint64_t now,uint64_t generation)const{return generation>saved_generation && now>=last_attempt && now-last_attempt>=IntervalNs;}
 void Attempt(uint64_t now){last_attempt=now;}
 void Saved(uint64_t generation){saved_generation=generation;}
};
}
