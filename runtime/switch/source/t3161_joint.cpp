#include "lift_capture_context.h"
#include "lift_capture_exit.h"
#include <cerrno>
#include "lift_frame_accounting.h"
// SPDX-License-Identifier: MIT
#include "t3161_joint.h"
#include "lift_vc_profile.h"
#include <cstdio>
extern "C" uint64_t lift_r0v3_done3_cut_count() noexcept;
extern "C" int lift_session_path(char*,size_t,const char*);
namespace {T3161::Recorder recorder;bool closing{};
void List(FILE* f,const T3161::List& l){std::fprintf(f,"[");for(unsigned i=0;i<l.count;++i)std::fprintf(f,"%s%llu",i?",":"",(unsigned long long)l.ids[i]);std::fprintf(f,"]");}
void Finish(){lift_frame_end();auto& r=recorder;char path[1024]{};if(!lift_session_path(path,sizeof path,"joint-main.jsonl")){lift_capture_io_fail("joint_main_path",errno?errno:ENOENT);r.active=false;return;}FILE* f=lift_capture_io_open(path,"wx");if(!f){r.active=false;return;}
 const uint64_t done3_cuts=lift_r0v3_done3_cut_count();const bool post_done_cut=done3_cuts!=UINT64_MAX&&r.cut_count>done3_cuts;
 if(r.loss)lift_capture_io_report("joint_loss",22);
 if(r.cut_count<4||!post_done_cut)lift_capture_io_report("joint_cut_contract",22);
 bool error=!lift_capture_write_identity(f);
 for(unsigned i=0;i<r.cut_count;++i){const auto& c=r.cuts[i];std::fprintf(f,"{\"kind\":\"common_endpoint\",\"cut\":%llu,\"endpoint\":",(unsigned long long)c.cut);lift_clock_json(f,c.clock);std::fprintf(f,"}\n");error|=std::fprintf(f,"{\"kind\":\"cut\",\"capture\":%llu,\"cut\":%llu,\"generation\":%llu,\"present_id\":%llu,\"state\":%llu,\"pending\":%llu,\"pending_generation\":%llu,\"pending_id\":%llu,\"handle\":%llu,\"ticks\":%llu,\"frequency\":%llu,\"wall_ns\":%llu,\"rc\":%d}\n",(unsigned long long)c.capture,(unsigned long long)c.cut,(unsigned long long)c.generation,(unsigned long long)c.present_id,(unsigned long long)c.state,(unsigned long long)c.pending,(unsigned long long)c.pending_generation,(unsigned long long)c.pending_id,(unsigned long long)c.main.handle,(unsigned long long)c.main.ticks,(unsigned long long)c.main.frequency,(unsigned long long)c.main.wall_ns,c.main.rc)<0;}
 for(unsigned i=0;i<r.present_count;++i){const auto& p=r.presents[i];std::fprintf(f,"{\"kind\":\"present\",\"generation\":%llu,\"present_id\":%llu,\"state\":%llu,\"admitted\":",(unsigned long long)p.generation,(unsigned long long)p.id,(unsigned long long)p.state);List(f,p.admitted);std::fprintf(f,",\"waited\":");List(f,p.waited);std::fprintf(f,",\"admitted_overflow\":%llu,\"waited_overflow\":%llu}\n",(unsigned long long)p.admitted.overflow,(unsigned long long)p.waited.overflow);}
 for(unsigned i=0;i<r.event_count;i++){auto& e=r.events[i];std::fprintf(f,"{\"kind\":\"capture_event\",\"event\":\"%s\",\"sequence\":%llu,\"ticket\":%llu,\"cut\":%llu}\n",e.kind==1?"DONE":"RV_FRAME",(unsigned long long)e.sequence,(unsigned long long)e.ticket,(unsigned long long)e.cut);}
 std::fprintf(f,"{\"kind\":\"event_close\",\"count\":%llu,\"loss\":%llu,\"closed\":true}\n",(unsigned long long)r.event_count,(unsigned long long)r.event_loss);
 std::fprintf(f,"{\"kind\":\"closed\",\"capture\":%llu,\"loss\":%llu,\"pending\":%u,\"unassigned_admissions\":%llu,\"unassigned_overflow\":%llu,\"required_cuts\":4,\"cut_count\":%llu,\"done3_cut_count\":%llu,\"post_done_cut\":%s}\n",(unsigned long long)r.capture,(unsigned long long)r.loss,unsigned(r.pending),(unsigned long long)r.admissions.count,(unsigned long long)r.admissions.overflow,(unsigned long long)r.cut_count,(unsigned long long)done3_cuts,post_done_cut?"true":"false");
 error|=std::ferror(f)!=0;error|=lift_capture_io_close(f)!=0;r.active=false;std::fprintf(stderr,"JOINT MAIN %s path=%s\n",error?"WRITE FAILED":"CLOSED",path);
}
}
extern "C" void lift_joint_begin(uint64_t id){lift_frame_begin(id);recorder.Begin(id);std::lock_guard g(recorder.mutex);closing=false;}
extern "C" void lift_joint_admit(uint64_t ticket){recorder.Admit(ticket);}
extern "C" void lift_joint_present_begin(uint64_t gen,uint64_t id){recorder.PresentBegin(gen,id);}
extern "C" void lift_joint_wait(uint64_t ticket){recorder.Wait(ticket);}
extern "C" void lift_joint_present_end(uint64_t gen,uint64_t id,uint64_t state){recorder.PresentEnd(gen,id,state);std::lock_guard g(recorder.mutex);if(closing&&recorder.active&&!recorder.pending)Finish();}
extern "C" void lift_joint_cut(uint64_t capture,uint64_t cut){lift_frame_cut(capture,cut);T3161::Cut c{};c.capture=capture;c.cut=cut;if(!lift_frame_clock_endpoint(capture,cut,&c.clock))c.clock.rc=0xffff3324;c.main={c.clock.handle,c.clock.cpu,c.clock.frequency,c.clock.frequency?uint64_t((__uint128_t(c.clock.after)*1000000000)/c.clock.frequency):0,int32_t(c.clock.rc)};LiftVcPresentSnapshot s{};lift_vc_present_snapshot(&s);c.generation=s.generation;c.present_id=s.present_id;c.state=s.state;recorder.Frame(c);}
extern "C" void lift_joint_end(){std::lock_guard g(recorder.mutex);if(!recorder.active)return;closing=true;if(!recorder.pending)Finish();}

extern "C" void lift_joint_event_done(uint64_t ticket){recorder.Done(ticket);}
