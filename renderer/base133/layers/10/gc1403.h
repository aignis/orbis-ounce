// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
namespace Recovery1403 {
constexpr uint64_t MiB=1024ull*1024;
struct Thresholds {uint64_t trigger,pressure,critical;};
constexpr uint64_t Sub(uint64_t a,uint64_t b){return a>b?a-b:0;}
constexpr uint64_t Scale(uint64_t base,unsigned mode){
 // Same presets as T8, with overflow-safe integer arithmetic.
 return mode==1?base/4*3+(base%4)*3/4:mode==2?base+std::min(base/10,std::numeric_limits<uint64_t>::max()-base):base;
}
constexpr Thresholds Compute(uint64_t ceiling,unsigned mode){
 uint64_t a=Sub(ceiling,600*MiB),b=Sub(ceiling,400*MiB),c=Sub(ceiling,200*MiB);
 // Relaxed cannot consume the mandated minimum headroom.
 return {std::min(a,Scale(a,mode)),std::min(b,Scale(b,mode)),std::min(c,Scale(c,mode))};
}
struct Levels {bool trigger{},pressure{},critical{},host_pressure{};};
// Receives values from ONE coherent admission snapshot, not parallel counters.
constexpr Levels Classify(uint64_t total, uint64_t host, uint64_t logical,
                          Thresholds all, Thresholds visible, Thresholds legacy) {
 return {total>=all.trigger || host>=visible.trigger || logical>=legacy.trigger,
         total>=all.pressure || host>=visible.pressure || logical>=legacy.pressure,
         total>=all.critical || host>=visible.critical || logical>=legacy.critical,
         host>=visible.pressure};
}

}
