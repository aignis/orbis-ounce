// SPDX-License-Identifier: MIT
#pragma once
#if defined(LIFT_DIAG_OVERLAP) && LIFT_DIAG_OVERLAP
#include "lift_overlap.h"
#define T3694_EVENT(k,v) lift_overlap_event(k,v)
#define T3694_MARK() lift_overlap_mark()
#define T3694_DUMP(f) lift_overlap_dump(f)
#define T3694_ON_TEXT "PRESENT TRACE + OVERLAP ON"
#else
#define T3694_EVENT(k,v) ((void)0)
#define T3694_MARK() ((void)0)
#define T3694_DUMP(f) 0
#define T3694_ON_TEXT "PRESENT TRACE ON"
#endif
#include <array>
#include <mutex>
#include <cstdio>
#include <cstdint>
#include <atomic>
#include "lift_capture_exit.h"
#include "t3985_slow_frames.h"
namespace T3059 {
using Clock=uint64_t(*)();
struct Span {uint64_t& value;Clock clock;uint64_t start;Span(uint64_t& v,Clock c):value(v),clock(c),start(c()){}~Span(){value+=clock()-start;}};
struct Ticket {uint64_t id{},ns{};};
struct Identity {uint64_t generation{},id{},state{};};
inline uint64_t generation{};
struct Frame {
 uint64_t generation{};
 uint64_t frame{},start{},total_ns{},ticket_ns{},gpu_idle_ns{};Clock clock{};bool recorded{};
 std::array<Ticket,4> tickets{};unsigned ticket_count{},ticket_overflow{},stage{};int result{};
 template<class F> bool WaitTicket(uint64_t id,F&& f){
  Ticket t{id,0};bool ok;T3694_EVENT(OV_TICKET_BEGIN,id);try {Span s(t.ns,clock);ok=f();} catch(...) {T3694_EVENT(OV_TICKET_END,id);AddTicket(t);throw;}
  T3694_EVENT(OV_TICKET_END,id);
  AddTicket(t);return ok;
 }
 void AddTicket(Ticket t){ticket_ns+=t.ns;if(ticket_count<tickets.size())tickets[ticket_count++]=t;else ++ticket_overflow;}
 template<class F> void WaitGpu(F&& f){stage=3;Span s(gpu_idle_ns,clock);f();}
};
inline constexpr size_t Capacity=40000; // > ten minutes at 60 presents/s.
inline std::array<Frame,Capacity> rows;
inline std::mutex mutex;
inline std::atomic<uint64_t> sequence{};
inline bool capture_tracked{};inline FILE* file{};inline size_t used{};inline uint64_t dropped{},total_frames{},total_ns{},ticket_ns{},gpu_ns{};
inline uint64_t active{},completed{},failed{};
inline bool armed{},pending{},closing{},closed{};
inline const char* status="PRESENT TRACE INACTIVE";
inline void Activate(){if(pending&&!active){pending=false;armed=true;T3694_MARK();++generation;sequence=0;completed=failed=0;used=0;dropped=total_frames=total_ns=ticket_ns=gpu_ns=0;status=T3694_ON_TEXT;}}
inline void Start(const char* path){
 T3985::SlowFrames::Instance().StartFromPresentPath(path);
 std::lock_guard g(mutex);if(file)return;
 file=path?std::fopen(path,"wx"):nullptr;used=0;dropped=total_frames=total_ns=ticket_ns=gpu_ns=0;sequence=0;
 active=completed=failed=0;armed=pending=closing=closed=false;status=file?"PRESENT TRACE ARMED AT MARK":"PRESENT TRACE OPEN FAILED";
 if(file){std::fprintf(file,"{\"schema\":1,\"state\":\"recording\",\"capacity\":%zu,\"gfx_diag_required\":false,\"scope\":\"host wall lift_vc_present including API lock; ticket ends after CP OnSubmit/Flush, not GPU completion; WaitGpuIdle is upstream wait, not GPU execution time\"}\n",Capacity);std::fflush(file);}
 std::fprintf(stderr,"T3059 %s\n",status);
}
inline void Mark(){std::lock_guard g(mutex);if(file&&!armed&&!pending&&!closed){pending=true;Activate();}}
inline void Stop();
inline Frame Begin(Clock clock){std::lock_guard g(mutex);Activate();++active;Frame r{};r.generation=generation;r.clock=clock;r.start=clock();r.recorded=armed&&!closing;r.frame=r.recorded?sequence.fetch_add(1)+1:0;return r;}
inline Identity End(Frame r,int rc){T3694_EVENT(OV_PRESENT_END,(uint64_t)(int64_t)rc);r.total_ns=r.clock()-r.start;r.result=rc;
 T3985::SlowFrames::Instance().SetLastPresent(r.total_ns,r.ticket_ns);
 std::unique_lock g(mutex);--active;if(!r.recorded){Activate();if(closing&&!active&&file){g.unlock();Stop();}return {};}completed=r.frame;if(rc || r.stage!=5)++failed;++total_frames;total_ns+=r.total_ns;ticket_ns+=r.ticket_ns;gpu_ns+=r.gpu_idle_ns;
 if(file&&used<Capacity)rows[used++]=r;else ++dropped;
 if(dropped)status=file?"PRESENT TRACE FULL":"PRESENT TRACE OPEN FAILED";
 Identity identity{r.generation,r.frame,failed?2u:dropped?4u:1u};
 if(closing&&!active&&file){g.unlock();Stop();}
 return identity;
}
inline int Boundary(uint64_t* id){std::lock_guard g(mutex);*id=completed;return (file||closed) && armed && !active && !failed && !dropped && completed==sequence.load() ? 1:0;}
inline void Stop(){T3985::SlowFrames::Instance().Stop();std::lock_guard g(mutex);if(!file)return;closing=true;
 if(dropped||T3059::failed)lift_capture_io_report("present_trace_loss",5);
 bool failed=false;
 if(T3694_DUMP(file)){failed=true;lift_capture_io_report("overlap_trace_loss",5);}
 failed|=std::ferror(file)!=0;
 for(size_t i=0;i<used;++i){const auto& r=rows[i];
  failed|=std::fprintf(file,"{\"frame\":%llu,\"present_ns\":%llu,\"ticket_wait_ns\":%llu,\"wait_gpu_idle_ns\":%llu,\"other_ns\":%llu,\"stage\":%u,\"result\":%d,\"ticket_overflow\":%u,\"tickets\":[",(unsigned long long)r.frame,(unsigned long long)r.total_ns,(unsigned long long)r.ticket_ns,(unsigned long long)r.gpu_idle_ns,(unsigned long long)(r.total_ns-r.ticket_ns-r.gpu_idle_ns),r.stage,r.result,r.ticket_overflow)<0;
  for(unsigned j=0;j<r.ticket_count;++j)failed|=std::fprintf(file,"%s{\"ticket\":%llu,\"wait_ns\":%llu}",j?",":"",(unsigned long long)r.tickets[j].id,(unsigned long long)r.tickets[j].ns)<0;
  failed|=std::fprintf(file,"]}\n")<0;
 }
 failed|=std::fprintf(file,"{\"state\":\"closed\",\"frames\":%llu,\"retained\":%zu,\"dropped\":%llu,\"present_ns\":%llu,\"ticket_wait_ns\":%llu,\"wait_gpu_idle_ns\":%llu}\n",(unsigned long long)total_frames,used,(unsigned long long)dropped,(unsigned long long)total_ns,(unsigned long long)ticket_ns,(unsigned long long)gpu_ns)<0;
 failed|=(capture_tracked?lift_capture_io_close(file):lift_capture_io_close_untracked(file))!=0;file=nullptr;closed=true;status=failed?"PRESENT TRACE WRITE FAILED":"PRESENT TRACE CLOSED";std::fprintf(stderr,"T3059 %s dropped=%llu\n",status,(unsigned long long)dropped);
}
inline void Close(){ {std::lock_guard g(mutex);if(!armed&&!capture_tracked)return;closing=true;if(active)return;} Stop();}
} // namespace T3059

#undef T3694_EVENT
#undef T3694_MARK
#undef T3694_ON_TEXT
#undef T3694_DUMP
