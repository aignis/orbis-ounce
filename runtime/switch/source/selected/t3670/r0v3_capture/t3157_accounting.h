// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>
#include <limits>
namespace T3157 {
enum Kind:unsigned {Gap,Rest,Packet,Draw,OnSubmit,Flush,Instrumentation,Pipeline,State,Textures,Upload,Detile,QueueFlush,SchedulerWait,WaitRegMem,Driver,RangePreparation,Kinds};
struct Point {uint64_t ticks{},wall{},frequency{},handle{};unsigned result{};};
struct Context {uint64_t ticket{},packet{},draw{};unsigned route{},opcode=257,kind=Gap;};
struct Bin {uint64_t ticks{},wall{},intervals{},calls{};};
struct Opcode {std::array<Bin,Kinds> exclusive{};uint64_t suspensions{},suspended_wall_ns{},packets{},draw_calls{},emitted_calls{},omitted_calls{},command_capacity{};bool dynamic_count{};};
struct Ticket {uint64_t id{};std::array<Opcode,4*258> opcodes{};};
struct Identity {uint64_t packet{},draw{},ticket{};unsigned route{},opcode{};uint64_t capacity{};bool emitted{},dynamic{},resolved{};};
// Timing is aggregated, never limited to the old 4096 sampled observations.
// IDs retain the full observed packet/draw association; overflow is explicit.
template<unsigned IdCapacity=262144> struct Ledger {
 std::array<Ticket,3> tickets{};std::array<Bin,Kinds> scope{};
 std::array<Identity,IdCapacity> identities{};unsigned identities_used{};
 uint64_t generation{},next_packet{},next_draw{};Context context{};Point first{},last{};
 bool started{},invalid{},overflow{},cut{},in_transition{};uint64_t unassigned_intervals{};
 void reset(uint64_t g){for(auto& t:tickets){t.id=0;for(auto& b:t.opcodes)b={};}scope={};identities_used=0;generation=g;next_packet=next_draw=0;context={};started=invalid=overflow=cut=in_transition=false;unassigned_intervals=0;}
 bool select(uint64_t t){if(!t){invalid=true;return false;}for(auto& x:tickets){if(x.id==t)return true;if(!x.id){x.id=t;return true;}}overflow=true;return false;}
 Opcode* bin(const Context& c){if(c.route>=4||c.opcode>=258){invalid=true;return nullptr;}for(auto& t:tickets)if(t.id&&t.id==c.ticket)return &t.opcodes[c.route*258+c.opcode];return nullptr;}
 bool valid(Point a,Point b){return !a.result&&!b.result&&a.frequency&&a.frequency==b.frequency&&a.handle&&a.handle==b.handle&&b.ticks>=a.ticks&&b.wall>=a.wall;}
 bool add(uint64_t& a,uint64_t n){if(n>std::numeric_limits<uint64_t>::max()-a){overflow=true;return false;}a+=n;return true;}
 void charge(Point p){
  if(!started){first=last=p;started=true;if(p.result||!p.frequency||!p.handle)invalid=true;return;}
  if(!valid(last,p)){invalid=true;last=p;return;}
  if(context.kind>=Kinds){invalid=true;last=p;return;}
  auto ticks=p.ticks-last.ticks,wall=p.wall-last.wall;auto update=[&](Bin& b){add(b.ticks,ticks);add(b.wall,wall);add(b.intervals,1);};update(scope[context.kind]);
  if(context.ticket){if(auto* b=bin(context))update(b->exclusive[context.kind]);else ++unassigned_intervals;}
  else if(context.kind!=Gap&&context.kind!=Instrumentation)++unassigned_intervals;
  last=p;
 }
 // Caller reads CP once at each boundary. No nanosecond rounding enters the sums.
 void begin(Point p){if(in_transition)invalid=true;charge(p);in_transition=true;context.kind=Instrumentation;add(scope[Instrumentation].calls,1);if(auto* b=bin(context))add(b->exclusive[Instrumentation].calls,1);}
 void end(Point p,Context next){if(!in_transition)invalid=true;charge(p);context=next;in_transition=false;}
 uint64_t packet(Context c){if(!bin(c)){invalid=true;return 0;}if(next_packet==UINT64_MAX){overflow=true;return 0;}uint64_t id=++next_packet;auto* b=bin(c);add(b->packets,1);identity({id,0,c.ticket,c.route,c.opcode,0,false,false});return id;}
 uint64_t draw(Context c,uint64_t capacity,bool dynamic){auto* b=bin(c);if(!b||!c.packet){invalid=true;return 0;}if(next_draw==UINT64_MAX){overflow=true;return 0;}uint64_t id=++next_draw;add(b->draw_calls,1);add(b->command_capacity,capacity);b->dynamic_count|=dynamic;identity({c.packet,id,c.ticket,c.route,c.opcode,capacity,false,dynamic});return id;}
 void identity(Identity id){if(identities_used==IdCapacity){overflow=true;return;}identities[identities_used++]=id;}
 void draw_result(Context c,bool emitted){auto* b=bin(c);if(!b||!c.draw){invalid=true;return;}bool found=false;for(unsigned i=identities_used;i;--i){auto& row=identities[i-1];if(row.draw==c.draw&&row.packet==c.packet&&row.ticket==c.ticket){if(row.resolved){invalid=true;return;}row.emitted=emitted;row.resolved=true;found=true;break;}}if(!found){invalid=true;return;}add(emitted?b->emitted_calls:b->omitted_calls,1);}

 void stop(Point p,bool aborted){charge(p);cut|=aborted;for(unsigned i=0;i<identities_used;++i)if(identities[i].draw&&!identities[i].resolved)invalid=true;if(in_transition)invalid=true;}
 bool reconciled() const {if(!started||invalid||overflow||cut||in_transition||unassigned_intervals||!first.frequency||first.handle!=last.handle||first.frequency!=last.frequency)return false;uint64_t cpu=0,wall=0;for(auto& b:scope){if(b.ticks>UINT64_MAX-cpu||b.wall>UINT64_MAX-wall)return false;cpu+=b.ticks;wall+=b.wall;}return cpu==last.ticks-first.ticks&&wall==last.wall-first.wall;}
};
}
