// SPDX-License-Identifier: MIT
#pragma once
#include "lift_joint_capture.h"
#include "t3318_clock.h"
#include <array>
#include <mutex>
namespace T3161 {
constexpr unsigned MaxTickets=256,MaxPresents=16,MaxCuts=16;
struct List {std::array<uint64_t,MaxTickets> ids{};uint64_t count{},overflow{};bool Has(uint64_t id)const{for(uint64_t i=0;i<count;++i)if(ids[i]==id)return true;return false;}void Add(uint64_t id){if(count<ids.size())ids[count++]=id;else ++overflow;}};
struct Present {uint64_t generation{},id{},state{};List admitted{},waited{};};
struct Cut {uint64_t capture{},cut{},generation{},present_id{},state{},pending_generation{},pending_id{},pending{};LiftMainAbsolute main{};LiftClockPoint clock{};};
struct Event {unsigned kind;uint64_t sequence,ticket,cut;};
class Recorder {
public:
 std::mutex mutex;bool active{};uint64_t capture{},loss{},present_count{},cut_count{};List admissions{};Present current{};bool pending{};
 uint64_t event_count{},event_loss{};std::array<Event,64> events{};
 void EventLocked(unsigned kind,uint64_t ticket,uint64_t cut){if(event_count<events.size()){events[event_count]={kind,event_count,ticket,cut};++event_count;}else{++event_loss;++loss;}}
 void Done(uint64_t ticket){std::lock_guard g(mutex);if(active)EventLocked(1,ticket,0);}
 std::array<Present,MaxPresents> presents{};std::array<Cut,MaxCuts> cuts{};
 void Begin(uint64_t id){std::lock_guard g(mutex);active=true;capture=id;loss=present_count=cut_count=event_count=event_loss=0;admissions={};current={};pending=false;}
 void Admit(uint64_t id){std::lock_guard g(mutex);if(active){bool duplicate=admissions.Has(id)||(pending&&current.admitted.Has(id));for(uint64_t i=0;i<present_count;++i)duplicate|=presents[i].admitted.Has(id);if(!id||duplicate)++loss;admissions.Add(id);}}
 void PresentBegin(uint64_t gen,uint64_t id){std::lock_guard g(mutex);if(!active)return;if(pending)++loss;current={};current.generation=gen;current.id=id;current.admitted=admissions;admissions={};pending=true;}
 void Wait(uint64_t id){std::lock_guard g(mutex);if(active){if(pending){if(!id||current.waited.Has(id))++loss;current.waited.Add(id);}else ++loss;}}
 void PresentEnd(uint64_t gen,uint64_t id,uint64_t state){std::lock_guard g(mutex);if(!active)return;if(!pending||current.generation!=gen||current.id!=id)++loss;current.generation=gen;current.id=id;current.state=state;if(present_count<presents.size())presents[present_count++]=current;else ++loss;pending=false;}
 void Frame(Cut c){std::lock_guard g(mutex);if(!active)return;if(c.capture!=capture)++loss;EventLocked(2,0,c.cut);c.pending=pending;c.pending_generation=current.generation;c.pending_id=current.id;if(cut_count<cuts.size())cuts[cut_count++]=c;else ++loss;}
};
inline bool Delta(const Cut& a,const Cut& b,uint64_t& ticks,uint64_t& wall){
 if(!a.capture||a.capture!=b.capture||b.cut!=a.cut+1||a.main.rc||b.main.rc||!a.main.handle||a.main.handle!=b.main.handle||!a.main.frequency||a.main.frequency!=b.main.frequency||b.main.ticks<a.main.ticks||b.main.wall_ns<=a.main.wall_ns)return false;
 ticks=b.main.ticks-a.main.ticks;wall=b.main.wall_ns-a.main.wall_ns;return true;
}
}
