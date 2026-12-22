// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <mutex>
#include <cstdio>
#include "lift_vc_profile.h"
#include "t8_hud_measurements.h"
#include "t3985_slow_frames.h"
extern "C" uint64_t lift_overlay_guest_elapsed_ns(uint64_t* ts_ns_out) __attribute__((weak));
#ifdef __SWITCH__
#define u128 nx_u128
#include <switch.h>
#include "lift_2c0.h"
#undef u128
#endif
namespace T8::Profile {
inline uint64_t Now() {
#ifdef __SWITCH__
 return armTicksToNs(armGetSystemTick()); // existing platform clock: CNTPCT, not forbidden CNTVCT
#else
 return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
inline std::atomic<uint64_t> scan{},upload{},finish{},cp{};
inline std::atomic<uint64_t> cp_pm4_ns{}, cp_t351_flush_ns{}, cp_upload_ns{}, cp_detile_ns{}, cp_stencil_ns{}, cp_submit_ns{};
inline std::atomic<uint64_t> gpu_ns{}, gpu_ts_submits{}, unmap_bumps{}, pages_never{}, pages_known_rehash{};
inline std::atomic<uint64_t> cp_wall_ns{}, last_cp_elapsed_ns{}, last_cp_elapsed_ts_ns{};
inline uint64_t prev_cp_wall_ns{}, prev_gpu_ns{}, prev_gpu_submits{};
inline T3985::CauseSnapshot prev_causes{};
inline uint64_t fps_cur_s{}, fps_frames{}, fps_sum_ns{}, fps_max_ns{};
// Cumulative counters. Finish scopes are thread-local, never cross asynchronous callbacks.
enum class FinishSite { Other, Eop, Relmem, Buffer, Image, Present };
inline thread_local FinishSite finish_site = FinishSite::Other;
struct FinishScope { FinishSite old=finish_site; explicit FinishScope(FinishSite site){finish_site=site;} ~FinishScope(){finish_site=old;} };
inline std::atomic<uint64_t> submits{};
inline std::atomic<uint64_t> fin_eop{};
inline std::atomic<uint64_t> fin_relmem{};
inline std::atomic<uint64_t> fin_buf{};
inline std::atomic<uint64_t> fin_img{};
inline std::atomic<uint64_t> fin_present{};
inline std::atomic<uint64_t> fin_other{};
inline std::atomic<uint64_t> img_upload_bytes{};
// CPU refreshes of existing GPU content; initial loads and GPU buffer aliases
// are counted in img_upload_bytes, not as CPU RT reuploads.
inline std::atomic<uint64_t> rt_reuploads{};
inline std::atomic<uint64_t> t450_gpu_dirty_marks{};
inline std::atomic<uint64_t> stencil_refreshes{};
inline std::atomic<uint64_t> stencil_clear_fast{};
inline std::atomic<uint64_t> stencil_copy_fallback{};
inline void CountFinish() {
 std::atomic<uint64_t>* counts[]={&fin_other,&fin_eop,&fin_relmem,&fin_buf,&fin_img,&fin_present};
 counts[unsigned(finish_site)]->fetch_add(1,std::memory_order_relaxed);
}
class Snapshots {
 std::mutex mutex;
 LiftVcProfile total{};
 LiftVcPresentSnapshot publication{};
 LiftVcPresentationSnapshot presentation{sizeof(LiftVcPresentationSnapshot),1};
 LiftVcProfileError error{};
 LiftVcShutdownStatus shutdown{};
 LiftVcShutdownFatalSink fatal_sink=nullptr;void* fatal_context=nullptr;
public:
 void Add(const LiftVcProfile& f) {
  total.frames+=f.frames;total.F_ns+=f.F_ns;total.R_cp_ns+=f.R_cp_ns;
  total.S_scan_ns+=f.S_scan_ns;total.S_upload_ns+=f.S_upload_ns;
  total.W_drain_ns+=f.W_drain_ns;total.W_finish_ns+=f.W_finish_ns;
  total.api_fail+=f.api_fail;total.api_wait_ns+=f.api_wait_ns;
  total.bytes_hashed+=f.bytes_hashed;total.invalidations+=f.invalidations;total.gen_skips+=f.gen_skips;
  total.scan_unmapped+=f.scan_unmapped;total.never_gpu_modified+=f.never_gpu_modified;total.upload_unscanned+=f.upload_unscanned;
 }
 /* Caller serializes admission through terminal completion. Every accepted
  * attempt has a strictly increasing id in its generation. */
 bool CanPresent(uint64_t g,uint64_t id){std::lock_guard lock(mutex);
  return g && id && (g>presentation.generation || (g==presentation.generation && id>presentation.last_sequence));
 }
 bool PublishOutcome(const LiftVcProfile& f,uint64_t trace_generation,uint64_t trace_id,uint64_t trace_state,uint64_t g,uint64_t id,bool blank,bool success,uint64_t host_sequence){
  std::lock_guard lock(mutex);
  if(!g || !id || g<presentation.generation || (g==presentation.generation && id<=presentation.last_sequence))return false;
  if(g!=presentation.generation){presentation.generation=g;presentation.last_sequence=0;presentation.state=1;}
  if(presentation.state!=8)presentation.state=id!=presentation.last_sequence+1?8:success?1:2;
  PublishPresentLocked(f,trace_generation,trace_id,trace_state);
  presentation.last_sequence=id;presentation.host_sequence=host_sequence;
  if(success){++presentation.completed;if(blank)++presentation.blanks;else ++presentation.images;}
  else ++presentation.failed;
  const uint64_t cp_wall_total=cp_wall_ns.load(std::memory_order_relaxed);
  const uint64_t cp_wall_delta=cp_wall_total>=prev_cp_wall_ns?cp_wall_total-prev_cp_wall_ns:0;
  prev_cp_wall_ns=cp_wall_total;
  last_cp_elapsed_ns.store(cp_wall_delta,std::memory_order_relaxed);
  last_cp_elapsed_ts_ns.store(Now(),std::memory_order_release);
  const uint64_t g_ns_total=gpu_ns.load(std::memory_order_relaxed);
  const uint64_t g_sub_total=gpu_ts_submits.load(std::memory_order_relaxed);
  const uint64_t g_ns_delta=g_ns_total>=prev_gpu_ns?g_ns_total-prev_gpu_ns:0;
  const uint64_t g_sub_delta=g_sub_total>=prev_gpu_submits?g_sub_total-prev_gpu_submits:0;
  prev_gpu_ns=g_ns_total;
  prev_gpu_submits=g_sub_total;
  const T3985::CauseSnapshot causes_delta=T3985::Causes::Instance().TakeDelta(prev_causes);
  const uint64_t mono_ms=T3985::MonotonicMs();
  const uint64_t mono_s=mono_ms/1000ull;
  if(fps_frames>0 && mono_s!=fps_cur_s){
   const double ms_pub=static_cast<double>(fps_sum_ns)/(static_cast<double>(fps_frames)*1e6);
   const double max_ms=static_cast<double>(fps_max_ns)/1e6;
   T3985::SlowFrames::Instance().RecordFpsSecond(fps_cur_s,fps_frames,ms_pub,max_ms);
   fps_frames=0;fps_sum_ns=0;fps_max_ns=0;
  }
  if(fps_frames==0)fps_cur_s=mono_s;
  ++fps_frames;
  fps_sum_ns+=f.F_ns;
  if(f.F_ns>fps_max_ns)fps_max_ns=f.F_ns;
  T3985::SlowFrames::Instance().RecordPubTime(f.F_ns);
  if(f.F_ns>T3985::SlowFrames::kThresholdNs){
   T3985::SlowFrameSample sample{};
   sample.frame=total.frames;
   sample.t_ms=mono_ms;
   sample.total_ns=f.F_ns;
   sample.main_wall_ns=lift_overlay_guest_elapsed_ns?lift_overlay_guest_elapsed_ns(nullptr):0;
   if(t8_hud_measurements_snapshot){
    T8HudMeasurements hm{};
    if(t8_hud_measurements_snapshot(&hm)&&hm.size==sizeof(hm)&&hm.version==1&&(hm.valid&T8HudGuestCpu))
     sample.main_cpu_ns=hm.frames?hm.guest_cpu_ns/hm.frames:hm.guest_cpu_ns;
   }
   sample.cp_wall_ns=cp_wall_delta;
   sample.cp_cpu_ns=f.R_cp_ns;
   sample.scan_ns=f.S_scan_ns;
   sample.gpu_ns=g_ns_delta;
   sample.gpu_submits=g_sub_delta;
   sample.causes=causes_delta;
   T3985::SlowFrames::Instance().ReadLastPresent(sample.present_ns,sample.ticket_wait_ns);
   T3985::SlowFrames::Instance().Record(sample);
  }
  return true;
 }
 bool ReadPresentation(LiftVcPresentationSnapshot& out){std::lock_guard lock(mutex);out=presentation;out.profile=total;return out.generation!=0;}
 void Publish(const LiftVcProfile& f){std::lock_guard lock(mutex);Add(f);}
 void PublishPresent(const LiftVcProfile& f,uint64_t generation,uint64_t id,uint64_t state){
  std::lock_guard lock(mutex);PublishPresentLocked(f,generation,id,state);
 }
 void PublishPresentLocked(const LiftVcProfile& f,uint64_t generation,uint64_t id,uint64_t state){
  Add(f);
  if(state==1 && (((publication.generation!=generation || !publication.state) ? id!=1 : (publication.state!=1 || id!=publication.present_id+1)) || f.frames!=1))state=8;
  publication={total,generation,id,state};
 }
 bool ReadPresent(LiftVcPresentSnapshot& out){std::lock_guard lock(mutex);out=publication;return out.state==1;}
 bool Read(LiftVcProfile& out){std::lock_guard lock(mutex);out=total;return total.frames!=0;}
 void Error(const char* op,const char* msg){std::lock_guard lock(mutex);++error.count;
  std::snprintf(error.operation,sizeof(error.operation),"%s",op);
  std::snprintf(error.message,sizeof(error.message),"%s",msg);
 }
 bool ReadError(LiftVcProfileError& out){std::lock_guard lock(mutex);out=error;return error.count!=0;}
 void SetShutdown(const LiftVcShutdownStatus& s){std::lock_guard lock(mutex);shutdown=s;}
 bool ReadShutdown(LiftVcShutdownStatus& s){std::lock_guard lock(mutex);s=shutdown;return s.drain_attempted!=0;}
 void SetFatalSink(LiftVcShutdownFatalSink fn,void* ctx){std::lock_guard lock(mutex);fatal_sink=fn;fatal_context=ctx;}
 void PersistFatal(const LiftVcShutdownStatus& s){LiftVcShutdownFatalSink fn;void* ctx;
  {std::lock_guard lock(mutex);fn=fatal_sink;ctx=fatal_context;}if(fn)fn(&s,ctx);
 }
 void Reset(){std::lock_guard lock(mutex);total={};publication={};presentation={sizeof(LiftVcPresentationSnapshot),1};error={};shutdown={};prev_cp_wall_ns=cp_wall_ns.load(std::memory_order_relaxed);prev_gpu_ns=gpu_ns.load(std::memory_order_relaxed);prev_gpu_submits=gpu_ts_submits.load(std::memory_order_relaxed);prev_causes=T3985::Causes::Instance().Snapshot();fps_cur_s=0;fps_frames=0;fps_sum_ns=0;fps_max_ns=0;}
};
inline Snapshots snapshots;
struct Scope {std::atomic<uint64_t>& sum;uint64_t start=Now();~Scope(){sum.fetch_add(Now()-start,std::memory_order_relaxed);}};
struct CpScope {
 std::atomic<uint64_t>& sum; bool active; uint64_t start;
 explicit CpScope(std::atomic<uint64_t>& value):sum(value),active(
#ifdef __SWITCH__
  threadGetSelf() && threadGetSelf()->handle && threadGetSelf()->handle == lift_2c0_role_handle(LIFT_2C0_CP)
#else
  true
#endif
 ),start(active ? Now() : 0) {}
 ~CpScope(){if(active)sum.fetch_add(Now()-start,std::memory_order_relaxed);}
};
}
