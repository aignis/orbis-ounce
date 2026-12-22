// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <algorithm>
#ifndef T8_INVAL_QUEUE_LARGE
#define T8_INVAL_QUEUE_LARGE 1
#endif
#ifndef T8_INVAL_QUEUE_CAP
#define T8_INVAL_QUEUE_CAP (T8_INVAL_QUEUE_LARGE ? 4096 : 64)
#endif
#ifndef T8_INVAL_DIAG
#define T8_INVAL_DIAG 0
#endif
namespace T8 {
class InvalidationQueue {
public:
 static constexpr size_t kCapacity = T8_INVAL_QUEUE_CAP;
 struct Range { uint64_t begin,end; };
 struct Batch { std::array<Range,kCapacity> ranges{}; size_t count=0; bool failed=false; };
 enum class State { Accepted, Full, Invalid, Closed };
 struct Attempt {State state; uint64_t session;};
#if T8_INVAL_DIAG
 struct Diag {
  uint64_t calls=0;
  uint64_t merged=0;
  uint64_t full=0;
  uint64_t overflow_ns=0;
  uint64_t takes=0;
  uint64_t take_ranges=0;
  uint64_t max_depth=0;
 };
 void RecordOverflowNs(uint64_t ns) noexcept { diag_overflow_ns.fetch_add(ns, std::memory_order_relaxed); }
 Diag DiagSnapshot() const noexcept {
  return {
   diag_calls.load(std::memory_order_relaxed),
   diag_merged.load(std::memory_order_relaxed),
   diag_full.load(std::memory_order_relaxed),
   diag_overflow_ns.load(std::memory_order_relaxed),
   diag_takes.load(std::memory_order_relaxed),
   diag_take_ranges.load(std::memory_order_relaxed),
   diag_max_depth.load(std::memory_order_relaxed),
  };
 }
#endif
 void Open(uint64_t lo,uint64_t hi) { std::lock_guard lock(mutex); pending.count=0; pending.failed=false; lower=lo;upper=hi; accepting=true;failed=false;++session; }
 Attempt Push(uint64_t addr,uint64_t size) {
#if T8_INVAL_DIAG
  diag_calls.fetch_add(1, std::memory_order_relaxed);
#endif
  std::lock_guard lock(mutex);
  if(!accepting)return {State::Closed,session};
  if(!size)return {State::Accepted,session};
  if(addr<lower || addr>upper || size>upper-addr){failed=true;return {State::Invalid,session};}
  Range r{addr,addr+size};
  if(pending.count) {
   auto& tail=pending.ranges[pending.count-1];
   // Only merge connected ranges: NEVER synthesize an unrequested gap.
   if(r.begin<=tail.end && tail.begin<=r.end) {
    tail={std::min(tail.begin,r.begin),std::max(tail.end,r.end)};
#if T8_INVAL_DIAG
    diag_merged.fetch_add(1, std::memory_order_relaxed);
#endif
    return {State::Accepted,session};
   }
  }
  if(pending.count==pending.ranges.size()) {
#if T8_INVAL_DIAG
   diag_full.fetch_add(1, std::memory_order_relaxed);
#endif
   return {State::Full,session};
  }
  pending.ranges[pending.count++]=r;
#if T8_INVAL_DIAG
  const uint64_t cur_depth=static_cast<uint64_t>(pending.count);
  if(cur_depth>diag_max_depth.load(std::memory_order_relaxed)) {
   diag_max_depth.store(cur_depth, std::memory_order_relaxed);
  }
#endif
  return {State::Accepted,session};
 }
 void TakeInto(Batch& out, bool close=false) {
  std::lock_guard lock(mutex);
  out.failed=failed;
  const size_t n=pending.count;
#if T8_INVAL_QUEUE_LARGE
  if(n>1) {
   std::sort(pending.ranges.begin(), pending.ranges.begin()+n, [](const Range& a, const Range& b) {
    return a.begin<b.begin || (a.begin==b.begin && a.end<b.end);
   });
   size_t w=0;
   for(size_t i=1;i<n;++i) {
    const Range& cur=pending.ranges[i];
    // Sorted by begin: only merge contiguous or overlapping ranges; NEVER merge across gaps.
    if(cur.begin<=pending.ranges[w].end) {
     if(cur.end>pending.ranges[w].end) pending.ranges[w].end=cur.end;
    } else {
     pending.ranges[++w]=cur;
    }
   }
   const size_t merged_n=w+1;
#if T8_INVAL_DIAG
   if(n>merged_n) diag_merged.fetch_add(n-merged_n, std::memory_order_relaxed);
#endif
   for(size_t i=0;i<merged_n;++i) out.ranges[i]=pending.ranges[i];
   out.count=merged_n;
  } else {
   if(n==1) out.ranges[0]=pending.ranges[0];
   out.count=n;
  }
#else
  for(size_t i=0;i<n;++i) out.ranges[i]=pending.ranges[i];
  out.count=n;
#endif
#if T8_INVAL_DIAG
  if(out.count>0) {
   diag_takes.fetch_add(1, std::memory_order_relaxed);
   diag_take_ranges.fetch_add(out.count, std::memory_order_relaxed);
  }
#endif
  pending.count=0;
  pending.failed=false;
  if(close)accepting=false;
 }
 Batch Take(bool close=false) { Batch out; TakeInto(out, close); return out; }
 bool Current(uint64_t id) {std::lock_guard lock(mutex);return accepting && session==id;}
private:
 std::mutex mutex; Batch pending{}; uint64_t lower=0,upper=0,session=0;bool accepting=false,failed=false;
#if T8_INVAL_DIAG
 std::atomic<uint64_t> diag_calls{0},diag_merged{0},diag_full{0},diag_overflow_ns{0},diag_takes{0},diag_take_ranges{0},diag_max_depth{0};
#endif
};
}
