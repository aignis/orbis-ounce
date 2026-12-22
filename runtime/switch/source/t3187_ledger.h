// SPDX-License-Identifier: MIT
#pragma once
#include "lift_frame_accounting.h"
#include <array>
namespace T3187 {
struct Totals {std::array<uint64_t,LF_KINDS> wall{},cpu{};uint64_t errors{},segments{};};
class Ledger {
public:
 Totals sums{};LiftFrameThread previous{};bool have{},broken{};uint64_t next{};unsigned depth{};struct Scope {uint64_t token;unsigned kind;};std::array<Scope,32> stack{};
 bool Split(const LiftFrameThread& p){
  bool valid=have&&!p.rc&&!previous.rc&&p.handle&&p.handle==previous.handle&&p.tid==previous.tid&&p.generation==previous.generation&&p.frequency&&p.frequency==previous.frequency&&p.ticks>=previous.ticks&&p.wall_end>=previous.wall_end;
  if(have){if(valid){unsigned k=broken?LF_REST:depth?stack[depth-1].kind:LF_REST;if(broken)++sums.errors;sums.wall[k]+=p.wall_end-previous.wall_end;sums.cpu[k]+=p.ticks-previous.ticks;++sums.segments;}else ++sums.errors;}
  previous=p;have=true;return valid;
 }
 uint64_t Enter(unsigned kind,const LiftFrameThread& p){Split(p);if(kind>=LF_KINDS||depth==stack.size()){++sums.errors;broken=true;return 0;}uint64_t t=++next;stack[depth++]={t,kind};return t;}
 void Leave(uint64_t token,const LiftFrameThread& p){Split(p);if(!depth||stack[depth-1].token!=token){++sums.errors;broken=true;depth=0;}else --depth;}
 Totals Cut(const LiftFrameThread& p){Split(p);auto out=sums;sums={};return out;}
};
}
