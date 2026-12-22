#include "lift_capture_exit.h"
#include "t3318_clock.h"
#include <cerrno>
// SPDX-License-Identifier: MIT
#include "t3187_ledger.h"
#include <atomic>
#include <mutex>
#include <cstdio>
extern "C" const char* lift_session_build(void);
extern "C" const char* lift_session_run(void);
extern "C" int lift_session_path(char*,size_t,const char*);
namespace {std::mutex mutex;std::atomic<bool> active{};std::atomic<unsigned> status{};T3187::Ledger ledger;uint64_t capture{},used{},events{},loss{},lives{};
struct Frame {LiftClockPoint clock;uint64_t id;int n;T3187::Totals totals;std::array<LiftFrameThread,128> threads;};std::array<Frame,16> frames;
struct Event {unsigned op,kind;uint64_t token,detail;LiftFrameThread point;};std::array<Event,8192> event;
struct Life {int exit;LiftFrameThread point;};std::array<Life,256> life;
void Note(unsigned op,unsigned kind,uint64_t token,const LiftFrameThread& p,uint64_t detail=0){if(events<event.size())event[events++]={op,kind,token,detail,p};else ++loss;}
void Point(FILE* f,const LiftFrameThread& p){fprintf(f,"\"handle\":%llu,\"tid\":%llu,\"generation\":%llu,\"ticks\":%llu,\"frequency\":%llu,\"wall_begin\":%llu,\"wall_end\":%llu,\"slot\":%d,\"role\":%d,\"rc\":%d,\"diagnostic\":%d,\"binding_role\":%d",(unsigned long long)p.handle,(unsigned long long)p.tid,(unsigned long long)p.generation,(unsigned long long)p.ticks,(unsigned long long)p.frequency,(unsigned long long)p.wall_begin,(unsigned long long)p.wall_end,p.slot,p.role,p.rc,p.diagnostic,p.binding_role);}
}
extern "C" void lift_frame_begin(uint64_t id){std::lock_guard g(mutex);if(active){++loss;status=4;return;}ledger={};capture=id;used=events=lives=0;loss=id?0:1;status=id?1:4;active=true;}
extern "C" uint64_t lift_frame_wait_begin_detail(unsigned kind,uint64_t detail){if(!active.load())return 0;std::lock_guard g(mutex);LiftFrameThread p{};if(!active)return 0;int read=lift_threads_frame_main(&p,1);if(!read)return 0;if(read<0){++ledger.sums.errors;ledger.broken=true;Note(4,kind,0,p,detail);return 0;}uint64_t token=ledger.Enter(kind,p);Note(token?1:5,kind,token,p,detail);return token;}
extern "C" uint64_t lift_frame_wait_begin(unsigned kind){return lift_frame_wait_begin_detail(kind,0);}
extern "C" void lift_frame_wait_end(uint64_t token){if(!token||!active.load())return;std::lock_guard g(mutex);LiftFrameThread p{};if(!active)return;int read=lift_threads_frame_main(&p,1);if(!read)return;if(read<0){++ledger.sums.errors;ledger.broken=true;Note(4,0,token,p);return;}unsigned kind=ledger.depth?ledger.stack[ledger.depth-1].kind:0;ledger.Leave(token,p);Note(2,kind,token,p);}
extern "C" void lift_frame_cut(uint64_t id,uint64_t cut){if(!active.load())return;std::lock_guard g(mutex);if(!active)return;if(id!=capture||used==frames.size()){++loss;return;}auto& f=frames[used++];f={};f.id=cut;f.n=lift_threads_frame_all(f.threads.data(),f.threads.size());if(f.n<1){++loss;++ledger.sums.errors;ledger.have=false;return;}f.clock=lift_clock_read(false);auto& main=f.threads[0];f.clock.thread_generation=main.generation;if(main.handle!=f.clock.handle||main.tid!=f.clock.tid)f.clock.rc=0xffff3325;main.ticks=f.clock.cpu;main.frequency=f.clock.frequency;main.rc=f.clock.rc;main.wall_begin=f.clock.frequency?uint64_t((__uint128_t(f.clock.before)*1000000000)/f.clock.frequency):0;main.wall_end=f.clock.frequency?uint64_t((__uint128_t(f.clock.after)*1000000000)/f.clock.frequency):0;f.totals=ledger.Cut(main);Note(3,0,cut,f.threads[0]);}
extern "C" void lift_frame_lifetime_result(int exited,int slot,int role,uint64_t generation,uint32_t handle,int result){if(!active.load())return;std::lock_guard g(mutex);if(!active)return;LiftFrameThread p{};lift_threads_frame_one(handle,slot,role,generation,&p);if(result)p.rc=result;if(lives<life.size())life[lives++]={exited,p};else ++loss;}
extern "C" void lift_frame_lifetime_role(int e,int s,int r,uint64_t g,uint32_t h){lift_frame_lifetime_result(e,s,r,g,h,0);}
extern "C" void lift_frame_lifetime(int e,int s,uint64_t g,uint32_t h){lift_frame_lifetime_role(e,s,0,g,h);}
extern "C" void lift_frame_end(){if(!active.exchange(false))return;std::lock_guard g(mutex);char path[1024]{};if(!lift_session_path(path,sizeof path,"frame-cpu-waits.jsonl")){lift_capture_io_fail("frame_path",errno?errno:ENOENT);status=3;fprintf(stderr,"FRAMECPU ERROR session path\n");return;}FILE* f=lift_capture_io_open(path,"wx");if(!f){status=3;fprintf(stderr,"FRAMECPU ERROR open %s\n",path);return;}
 fprintf(f,"{\"kind\":\"session\",\"schema\":1,\"build\":\"%s\",\"run\":\"%s\",\"capture\":%llu}\n",lift_session_build()?lift_session_build():"",lift_session_run()?lift_session_run():"",(unsigned long long)capture);
 for(unsigned i=0;i<used;i++){auto& r=frames[i];fprintf(f,"{\"kind\":\"cut\",\"capture\":%llu,\"cut\":%llu,\"registry_result\":%d,\"errors\":%llu,\"exclusive_wall_ns\":[",(unsigned long long)capture,(unsigned long long)r.id,r.n,(unsigned long long)r.totals.errors);for(unsigned k=0;k<LF_KINDS;k++)fprintf(f,"%s%llu",k?",":"",(unsigned long long)r.totals.wall[k]);fprintf(f,"],\"exclusive_cpu_ticks\":[");for(unsigned k=0;k<LF_KINDS;k++)fprintf(f,"%s%llu",k?",":"",(unsigned long long)r.totals.cpu[k]);fprintf(f,"],\"threads\":[");for(int k=0;k<r.n;k++){fprintf(f,"%s{",k?",":"");Point(f,r.threads[k]);fputc('}',f);}fprintf(f,"]}\n");}
 for(unsigned i=0;i<events;i++){auto& e=event[i];fprintf(f,"{\"kind\":\"wait_boundary\",\"op\":%u,\"type\":%u,\"token\":%llu,\"resource\":%llu,",e.op,e.kind,(unsigned long long)e.token,(unsigned long long)e.detail);Point(f,e.point);fprintf(f,"}\n");}
 for(unsigned i=0;i<lives;i++){fprintf(f,"{\"kind\":\"lifetime\",\"exit\":%d,",life[i].exit);Point(f,life[i].point);fprintf(f,"}\n");}
 fprintf(f,"{\"kind\":\"closed\",\"capture\":%llu,\"loss\":%llu,\"open_waits\":%u,\"tail_segments\":%llu}\n",(unsigned long long)capture,(unsigned long long)loss,ledger.depth,(unsigned long long)ledger.sums.segments);bool incomplete=loss||used<4;for(unsigned i=0;i<used;i++){incomplete|=frames[i].n<1||frames[i].totals.errors;for(int k=0;k<frames[i].n;k++)incomplete|=frames[i].threads[k].rc!=0;}bool error=ferror(f);error|=lift_capture_io_close(f)!=0;status=error?3:incomplete?4:2;fprintf(stderr,"FRAME CPU WAITS %s %s\n",error?"WRITE FAILED":"CLOSED",path);
}

extern "C" const char* lift_frame_status_text(){switch(status.load()){case 1:return "FRAMECPU: ACTIVO";case 2:return "FRAMECPU: CERRADO, limites/CPU en JSON";case 3:return "FRAMECPU: ERROR archivo";case 4:return "FRAMECPU: INCOMPLETO, consultar errores";default:return "FRAMECPU: OFF";}}

extern "C" int lift_frame_clock_endpoint(uint64_t id,uint64_t cut,LiftClockPoint* p){std::lock_guard g(mutex);if(!p||id!=capture||!used||frames[used-1].id!=cut)return 0;*p=frames[used-1].clock;return 1;}
