// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <vector>
namespace T718 {
// These are work/time bounds, never an eviction target. No repeated scan or retry.
constexpr uint64_t MaxVisited = 65536, BudgetNs = 20000000;
enum Reason { Safe, Current, Download, Modified, Overlap, Reasons };
struct Summary {
 uint64_t visited{}, candidates{}, retired{}, excluded[Reasons]{}, elapsed_ns{};
 bool scan_limited{}, retire_limited{};
};
inline thread_local Summary* active{};
struct Scope {
 Summary* previous;
 explicit Scope(Summary& s):previous(active){active=&s;}
 ~Scope(){active=previous;}
};
inline uint64_t Now() {
 return std::chrono::duration_cast<std::chrono::nanoseconds>(
  std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Snapshot before mutating the LRU. Exclusions are rechecked before retirement.
// Clock injection is used only by the bank to check termination deterministically.
template<class Id, class Walk, class Classify, class Retire, class Clock>
Summary Collect(Walk walk, Classify classify, Retire retire, Clock clock) {
 Summary s; const auto start=clock(); std::vector<Id> ids;
 walk([&](Id id) {
  if(s.visited==MaxVisited || clock()-start>=BudgetNs){s.scan_limited=true;return true;}
  ++s.visited;auto reason=classify(id);
  if(reason==Safe) ids.push_back(id); else ++s.excluded[reason];
  return false;
 });
 s.candidates=ids.size();
 for(auto id:ids){
  if(clock()-start>=BudgetNs){s.retire_limited=true;break;}
  auto reason=classify(id);
  if(reason!=Safe){++s.excluded[reason];continue;}
  retire(id);++s.retired;
 }
 s.elapsed_ns=clock()-start;
 if(active)*active=s;
 return s;
}
template<class Id, class Walk, class Classify, class Retire>
Summary Collect(Walk walk, Classify classify, Retire retire) {
 return Collect<Id>(walk,classify,retire,Now);
}
}
