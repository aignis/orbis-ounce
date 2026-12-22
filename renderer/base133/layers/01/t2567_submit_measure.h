// Aggregate submit decisions; API state is protected by the existing api_mutex.
#pragma once
#include <cstdint>
#include <cstdio>
namespace T2567 {
struct Counts { uint64_t total{}, live_wait{}, flips{}; };
inline Counts api;
inline void Submitted(bool live) { ++api.total; if(live)++api.live_wait; }
inline Counts Presented() { ++api.flips;return api; }
struct Reporter {
 uint64_t previous_ns{}, attempt_ns{}, failed{}; Counts previous{};
 template<class Sink> bool Publish(uint64_t ns,Counts c,Sink sink) {
  if(attempt_ns && ns-attempt_ns<10000000000ull)return false;
  attempt_ns=ns;
  const auto total=c.total-previous.total,live=c.live_wait-previous.live_wait;
  char line[640];
  int n=std::snprintf(line,sizeof(line),"T2567 submit_window timestamp_ns=%llu elapsed_ns=%llu total=%llu live_wait=%llu live_percent_x100=%llu flips=%llu cumulative_total=%llu cumulative_live_wait=%llu cumulative_flips=%llu enqueue_failures=%llu status=%s\n",
   (unsigned long long)ns,(unsigned long long)(previous_ns?ns-previous_ns:0),
   (unsigned long long)total,(unsigned long long)live,(unsigned long long)(total?live*10000/total:0),
   (unsigned long long)(c.flips-previous.flips),(unsigned long long)c.total,(unsigned long long)c.live_wait,
   (unsigned long long)c.flips,(unsigned long long)failed,previous_ns?"window":"baseline");
  if(n<=0 || size_t(n)>=sizeof(line) || !sink(line,size_t(n))){++failed;return false;}
  previous_ns=ns;previous=c;return true;
 }
};
// CP-thread owned; never enqueue from the API producer (the sink is SPSC).
inline Reporter cp;
}
