// SPDX-License-Identifier: MIT
// Included by cpu_sample.cpp to use the exact T3049 CP reader. CP never writes files.
#include "t3116_segments.h"
#include "t3147_capture.h"
#include <map>
#include <cerrno>
#include "../lift_capture_exit.h"
#include <thread>
namespace T3116 {

struct Point {uint64_t cpu{},wall{},frequency{};uint32_t handle{},rc{};LiftClockPoint clock{};};
void breakdown_boundary(Point,Point,uint64_t,bool);
struct Segment {uint64_t generation{},ticket{},task{},sequence{};unsigned kind{},first_frame{},last_frame{};Point begin{},end{};bool closed{},partial{};};
constexpr unsigned Capacity=32768;
std::array<Segment,Capacity> records;
std::atomic_flag gate=ATOMIC_FLAG_INIT;
std::atomic<bool> accepting{},cut{},loss{},closed_ok{};
std::atomic<unsigned> frame{};
unsigned used{};uint64_t generation{},sequence{};int active=-1;
bool previous_valid{},first_valid{},export_pending{};Point previous{},first{},last{};
std::string path;
#ifdef R0V3_TEST
Point (*injected)(){};
#endif
Point read(){
#ifdef R0V3_TEST
 if(injected)return injected();
#endif
 auto r=lift_clock_read(true);return {r.cpu,r.frequency?uint64_t((__uint128_t(r.after)*1000000000)/r.frequency):0,r.frequency,uint32_t(r.handle),r.rc,r};
}
bool valid(const Point& a,const Point& b){return a.clock.phase==b.clock.phase&&a.clock.epoch==b.clock.epoch&&a.clock.generation==b.clock.generation&&!a.rc&&!b.rc&&a.handle&&a.handle==b.handle&&a.frequency&&a.frequency==b.frequency&&b.cpu>=a.cpu&&b.wall>=a.wall;}
uint64_t ns(const Point& a,const Point& b){return uint64_t((__uint128_t(b.cpu-a.cpu)*1000000000)/a.frequency);}
int append(unsigned kind,uint64_t ticket,uint64_t task,Point a){
 if(used==Capacity){loss=true;return -1;}
 int i=used++;records[i]={generation,ticket,task,++sequence,kind,frame.load(),frame.load(),a,{},false,false};return i;
}
void close(int i,Point b,bool partial=false){if(i<0)return;auto& r=records[i];r.end=b;r.closed=true;r.partial=partial;r.last_frame=frame.load();}
void boundary(uint64_t ticket,uint64_t task,bool running){
 auto a=read();if(!first_valid){first=a;first_valid=true;}
 if(active>=0){close(active,a);active=-1;}
 else if(previous_valid){int i=append(1,0,0,previous);close(i,a);}
 int overhead=append(2,0,0,a);
 auto b=read();breakdown_boundary(a,b,ticket,running);close(overhead,b);previous=b;previous_valid=true;last=b;
 if(running&&!cut)active=append(0,ticket,task,b);
}
struct Total {uint64_t cpu{},wall{},count{},first=UINT64_MAX,last{};bool complete=true;};
void point(FILE* f,const Point& p){fprintf(f,"{\"common_endpoint\":");lift_clock_json(f,p.clock);fprintf(f,",");fprintf(f,"\"cpu_ticks\":%llu,\"wall_ns\":%llu,\"frequency_hz\":%llu,\"handle\":%u,\"result\":%u}",(unsigned long long)p.cpu,(unsigned long long)p.wall,(unsigned long long)p.frequency,p.handle,p.rc);}
extern "C" void r0seg_begin(const char* p,unsigned manual) noexcept {

 while(gate.test_and_set(std::memory_order_acquire))std::this_thread::yield();
 export_pending=true;closed_ok=false;accepting=false;used=0;active=-1;sequence=0;++generation;frame=0;cut=false;loss=false;first_valid=previous_valid=false;path=std::string(p)+".segments.json";accepting=manual!=0;
 gate.clear(std::memory_order_release);
}
extern "C" uint64_t r0seg_generation_value() noexcept {return generation;}
extern "C" void r0seg_frame() noexcept {if(T3116::accepting){++T3116::frame;if(T3116::frame>=3&&!lift_r0v3_ticket_capture())T3116::cut=true;}}
extern "C" void r0seg_switch(uint64_t ticket,uint64_t task,unsigned running) noexcept {
if(!accepting)return;
 if(!lift_r0v3_ticket_allowed(ticket))return;
 if(gate.test_and_set(std::memory_order_acquire)){if(accepting)loss=true;return;}
 if(accepting){boundary(ticket,task,running!=0);if(cut)accepting=false;}
 gate.clear(std::memory_order_release);
}
extern "C" void r0seg_abort() noexcept {cut=true;}
extern "C" int r0seg_ticket_ok(uint64_t t) noexcept {
 if(gate.test_and_set(std::memory_order_acquire)){loss=true;return 0;}
 bool seen=false,ok=!loss;for(unsigned i=0;i<used;++i){auto& r=records[i];if(r.kind==0&&r.ticket==t){seen=true;ok=ok&&r.closed&&!r.partial&&valid(r.begin,r.end);}}
 gate.clear(std::memory_order_release);return seen&&ok;
}
extern "C" int r0seg_closed_ok() noexcept {return closed_ok;}
extern "C" void r0seg_end() noexcept {

 while(gate.test_and_set(std::memory_order_acquire))std::this_thread::yield();
 if(!export_pending){gate.clear(std::memory_order_release);return;}export_pending=false;
 accepting=false;
 if(!first_valid){FILE* f=lift_capture_io_open(path.c_str(),"wx");if(f){fprintf(f,"{\"schema\":1,\"generation\":%llu,\"loss\":true,\"reason\":\"no_CP_observations\",\"segments\":[],\"tickets\":[],\"global\":{\"complete\":false,\"cpu_valid\":false},\"limits\":[\"No CP observations; not zero CPU\"]}\n",(unsigned long long)generation);lift_capture_io_close(f);}lift_capture_io_report("segments_no_observation",ENODATA);gate.clear(std::memory_order_release);return;}
 if(active>=0){records[active].partial=true;active=-1;} // foreign-thread close: no CP reading fabricated
 FILE* f=lift_capture_io_open(path.c_str(),"wx");if(!f){fprintf(stderr,"T3116 SEGMENTS_WRITE_FAILED\n");first_valid=false;gate.clear(std::memory_order_release);return;}
 std::map<uint64_t,Total> totals;uint64_t resumed=0,gaps=0,instrument=0,wall_sum=0;bool complete=!loss&&!cut;
 fprintf(f,"{\"schema\":1,\"generation\":%llu,\"loss\":%s,\"segments\":[",(unsigned long long)generation,loss?"true":"false");
 for(unsigned i=0;i<used;++i){auto& r=records[i];bool ok=r.closed&&!r.partial&&valid(r.begin,r.end);complete&=ok;
 uint64_t cpu=ok?ns(r.begin,r.end):0,w=r.closed&&r.end.wall>=r.begin.wall?r.end.wall-r.begin.wall:0;wall_sum+=w;
 if(r.kind==0){auto& t=totals[r.ticket];t.cpu+=cpu;t.wall+=w;++t.count;t.complete&=ok&&!loss&&r.ticket!=0;t.first=std::min(t.first,r.begin.wall);if(r.closed)t.last=std::max(t.last,r.end.wall);resumed+=cpu;}else if(r.kind==1)gaps+=cpu;else instrument+=cpu;
 fprintf(f,"%s{\"generation\":%llu,\"ticket\":%llu,\"task\":%llu,\"sequence\":%llu,\"kind\":%u,\"first_frame\":%u,\"last_frame\":%u,\"closed\":%s,\"partial\":%s,\"cpu_valid\":%s,\"cpu_ns\":",i?",":"",(unsigned long long)r.generation,(unsigned long long)r.ticket,(unsigned long long)r.task,(unsigned long long)r.sequence,r.kind,r.first_frame,r.last_frame,r.closed?"true":"false",r.partial?"true":"false",ok?"true":"false");
 if(ok)fprintf(f,"%llu",(unsigned long long)cpu);else fprintf(f,"null");fprintf(f,",\"wall_ns\":%llu,\"begin\":",(unsigned long long)w);point(f,r.begin);fprintf(f,",\"end\":");if(r.closed)point(f,r.end);else fprintf(f,"null");fprintf(f,"}");
 }
 fprintf(f,"],\"tickets\":[");bool comma=false;for(auto& [id,t]:totals){fprintf(f,"%s{\"ticket\":%llu,\"known_cpu_ns\":%llu,\"resumed_wall_ns\":%llu,\"latency_ns\":%llu,\"segments\":%llu,\"complete\":%s}",comma?",":"",(unsigned long long)id,(unsigned long long)t.cpu,(unsigned long long)t.wall,(unsigned long long)(t.last>=t.first?t.last-t.first:0),(unsigned long long)t.count,t.complete?"true":"false");comma=true;}
 bool global_valid=valid(first,last);bool global_ok=complete&&global_valid;
 uint64_t global_cpu=global_valid?ns(first,last):0;
 // Rounding is per interval; expose residual instead of silently changing a ticket sum.
 fprintf(f,"],\"global\":{\"complete\":%s,\"cpu_valid\":%s,\"delta_cpu_ns\":%llu,\"resumed_cpu_ns\":%llu,\"gap_cpu_ns\":%llu,\"instrumentation_cpu_ns\":%llu,\"wall_ns\":%llu,\"interval_wall_ns\":%llu,\"begin\":",global_ok?"true":"false",global_valid?"true":"false",(unsigned long long)global_cpu,(unsigned long long)resumed,(unsigned long long)gaps,(unsigned long long)instrument,(unsigned long long)(last.wall-first.wall),(unsigned long long)wall_sum);point(f,first);fprintf(f,",\"end\":");point(f,last);fprintf(f,"},\"limits\":[\"kind 0 resumed, 1 gap, 2 measured boundary instrumentation; raw CPU includes reader costs\",\"Unknown ticket remains unattributed; partial/open or invalid intervals invalidate affected totals\",\"Per-interval integer ns conversion can leave rounding residual below interval count\",\"CP prefix only; no Owners replay, physical validation or GPU coverage\"]}\n");
 bool io_ok=lift_capture_io_close(f)==0;closed_ok=io_ok&&global_ok;
 if(!io_ok)fprintf(stderr,"T3116 SEGMENTS_CLOSE_FAILED\n");else fprintf(stderr,"T3116 SEGMENTS_CLOSED complete=%u intervals=%u\n",global_ok,used);
 first_valid=false;gate.clear(std::memory_order_release);
}

}

#include "breakdown.inc"
