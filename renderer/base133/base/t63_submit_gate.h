// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
namespace T63 {
// Fixed storage; lifetime totals survive option reset. Not a per-command trace.
inline std::atomic<uint64_t> opens{}, closes{}, changes{}, submits{}, eligible{}, waits{}, returned{},
 attempts{}, success{}, timeout{}, errors{}, last_tick{}, wait_tick{}, duplicates{},
 dcb_begin{}, dcb_end{}, dcb_live{}, dcb_submits{}, dcb_waits{};
inline std::atomic<int32_t> last_result{};
struct Row { uint64_t tick{}, dcb{}, live{}, waits{}, attempts{}; int32_t result{}; };
inline Row rows[64]{}; inline uint64_t row_seq{}; inline std::mutex row_mutex;
inline thread_local bool gate_wait=false;
inline thread_local uint64_t gate_tick{};
inline Row Latest(){std::lock_guard lock(row_mutex);return row_seq?rows[(row_seq-1)%64]:Row{};}

inline void Submitted(uint64_t tick, bool active) {
 {std::lock_guard lock(row_mutex);rows[row_seq++%64]={tick,dcb_begin.load(),dcb_live.load(),0,0,0};}
 ++submits; last_tick=tick; if(active)++eligible; if(dcb_live.load())++dcb_submits;
}
struct WaitScope {
 bool previous=gate_wait; uint64_t previous_tick=gate_tick;
 explicit WaitScope(uint64_t tick) { gate_wait=true;gate_tick=tick; ++waits;
  {std::lock_guard lock(row_mutex);if(row_seq && rows[(row_seq-1)%64].tick==tick)++rows[(row_seq-1)%64].waits;}
  if(wait_tick.exchange(tick)==tick)++duplicates;
  if(dcb_live.load())++dcb_waits;
 }
 ~WaitScope(){gate_wait=previous;gate_tick=previous_tick;}
};
inline void Result(int32_t result) {
 if(!gate_wait)return; ++attempts;last_result=result;
 {std::lock_guard lock(row_mutex);for(auto& row:rows)if(row.tick==gate_tick){++row.attempts;row.result=result;break;}}
 if(result==0)++success;else if(result==2)++timeout;else ++errors;
}
}
