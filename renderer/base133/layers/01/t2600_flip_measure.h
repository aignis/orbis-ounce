// CP-thread only: reuse the existing SPSC recorder without another producer.
#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include "lift_videocore_abi.h"
namespace T2600 {
struct Reporter {
 std::array<char,30000> batch{};
 size_t used{};
 unsigned frames{};
 uint64_t dropped_frames{};
 template<class Sink> void Frame(const LiftVcFlip& flip,uint64_t ticket,uint64_t wait_ns,Sink sink) {
  // One combined wait_pending + GPU-idle + present interval per completed flip.
  // labels_deferred counts label obligations admitted (0 blank, 1 indexed),
  // not physical clear writes: a repeated slot may remain held by a later flip.
  int n=std::snprintf(batch.data()+used,batch.size()-used,
   "T2600 flip generation=%llu sequence=%llu ticket=%llu labels_deferred=%u wait_samples=1 wait_max_ns=%llu dropped_frames=%llu\n",
   (unsigned long long)flip.generation,(unsigned long long)flip.sequence,
   (unsigned long long)ticket,flip.index>=0?1u:0u,(unsigned long long)wait_ns,
   (unsigned long long)dropped_frames);
  if(n<=0 || size_t(n)>=batch.size()-used){++dropped_frames;return;}
  used+=size_t(n);
  if(++frames==120) Flush(sink);
 }
 template<class Sink> void Flush(Sink sink) {
  if(!frames)return;
  if(!sink(batch.data(),used))dropped_frames+=frames;
  used=0;frames=0;
 }
};
inline Reporter cp;
}
