#include "t662_eos.h"
#include "t63_submit_gate.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "t8_diag_switches.h"
#include "t8_frame_profile.h"
#include "t487_gpu_passes.h"
extern "C" {
#include "lift_wait_profile.h"
}
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
extern "C" {
extern std::atomic<unsigned long long> t419_eop_finishes __attribute__((weak));
extern std::atomic<uint64_t> t450_gpu_dirty_marks __attribute__((weak));
uint64_t t33_cached_vma(void) __attribute__((weak));
const char* lift_session_build(void) __attribute__((weak));
void t8_diag_capture_pm4_one_frame(void) __attribute__((weak));
void t8_diag_reset(void) {
 static_assert(T537_BINK_FINISH_DEFAULT == 0, "Global submit wait must boot Off");
 T662::mode.store(T662::Immediate,std::memory_order_release);
 if(T8::Diag::Get(T8_DIAG_BINK_FINISH)!=T537_BINK_FINISH_DEFAULT)++T63::changes;
 for (auto& option:T8::Diag::options) option.store(0,std::memory_order_relaxed);
 T8::Diag::options[T8_DIAG_HASH].store(T8_HASH_TRACKED,std::memory_order_relaxed);
 T8::Diag::options[T8_DIAG_BINK_FINISH].store(T537_BINK_FINISH_DEFAULT);
 T8::Diag::options[T8_DIAG_PREALLOC64].store(T537_PREALLOC64_DEFAULT);
 ++T8::Diag::hash_revision;
 T8::Diag::frame.store(0);
}
int t8_diag_set(uint32_t option,uint32_t value) {
 constexpr uint32_t counts[]={2,5,2,3,2,2};
 if(option>=6 || value>=counts[option]) return -1;
 auto old=T8::Diag::options[option].exchange(value,std::memory_order_relaxed);
 if(option==T8_DIAG_BINK_FINISH && old!=value)++T63::changes;
 if(option==T8_DIAG_HASH && old!=value) T8::Diag::hash_revision.fetch_add(1,std::memory_order_release);
 return 0;
}
uint32_t t8_diag_get(uint32_t option) { return option<6?T8::Diag::Get(option):UINT32_MAX; }
T8DiagShaderOptions t8_diag_shader_options(void) { return {1,1,1}; }
int t8_diag_get_breakdown(T8DiagBreakdown* out) {
 if(!out) return -EINVAL;
 LiftVcProfile profile{}; T8::Profile::snapshots.Read(profile);
 double frames=std::max<uint64_t>(1,profile.frames), ns_to_ms=1.0/(frames*1e6);
 *out={};
 out->cp_ms=profile.R_cp_ns*ns_to_ms;
 out->gpu_ms=T8::Profile::gpu_ns.load(std::memory_order_relaxed)*ns_to_ms;
 out->drain_ms=profile.W_drain_ns*ns_to_ms;
 out->finish_ms=profile.W_finish_ns*ns_to_ms;
 out->scan_ms=profile.S_scan_ns*ns_to_ms;
 // Residual frame CPU time after measured renderer work; GPU is asynchronous.
 auto renderer=profile.R_cp_ns+profile.W_drain_ns+profile.W_finish_ns;
 out->game_ms=(profile.F_ns>renderer?profile.F_ns-renderer:0)*ns_to_ms;
 out->bytes_hashed_mb=double(profile.bytes_hashed)/(1024*1024);
 if(&t419_eop_finishes) out->eop_finishes=t419_eop_finishes.load(std::memory_order_relaxed);
 if(&t450_gpu_dirty_marks) out->gpu_dirty_marks=t450_gpu_dirty_marks.load(std::memory_order_relaxed);
 out->shaders_compiling=T8::Diag::compiling.load(std::memory_order_relaxed);
 if(t33_cached_vma) out->vma_mb=double(t33_cached_vma())/(1024*1024);
 out->submits=T8::Profile::submits.load(std::memory_order_relaxed);
 out->fin_eop=T8::Profile::fin_eop.load(std::memory_order_relaxed);
 out->fin_relmem=T8::Profile::fin_relmem.load(std::memory_order_relaxed);
 out->fin_buf=T8::Profile::fin_buf.load(std::memory_order_relaxed);
 out->fin_img=T8::Profile::fin_img.load(std::memory_order_relaxed);
 out->fin_present=T8::Profile::fin_present.load(std::memory_order_relaxed);
 out->fin_other=T8::Profile::fin_other.load(std::memory_order_relaxed);
 out->img_upload_bytes=T8::Profile::img_upload_bytes.load(std::memory_order_relaxed);
 out->rt_reuploads=T8::Profile::rt_reuploads.load(std::memory_order_relaxed);
 out->t450_gpu_dirty_marks=T8::Profile::t450_gpu_dirty_marks.load(std::memory_order_relaxed);
 out->stencil_refreshes=T8::Profile::stencil_refreshes.load(std::memory_order_relaxed);
 return 0;
}
// Monitor-only delta reader: never resets or changes SAMPLER/snapshot counters.
int t8_diag_monitor_breakdown(T8DiagBreakdown* out) {
 static LiftVcProfile previous{}; static uint64_t previous_gpu;
 LiftVcProfile current{}; T8::Profile::snapshots.Read(current);
 uint64_t gpu=T8::Profile::gpu_ns.load(std::memory_order_relaxed);
 t8_diag_get_breakdown(out);
 const bool valid=current.frames>=previous.frames && gpu>=previous_gpu;
 const double frames=valid?double(current.frames-previous.frames):0;
 const double scale=frames>0?1.0/(frames*1e6):0;
 out->cp_ms=valid?(current.R_cp_ns-previous.R_cp_ns)*scale:0;
 out->gpu_ms=valid?(gpu-previous_gpu)*scale:0;
 out->drain_ms=valid?(current.W_drain_ns-previous.W_drain_ns)*scale:0;
 out->finish_ms=valid?(current.W_finish_ns-previous.W_finish_ns)*scale:0;
 out->scan_ms=valid?(current.S_scan_ns-previous.S_scan_ns)*scale:0;
 const uint64_t total=valid?current.F_ns-previous.F_ns:0;
 const uint64_t renderer=valid?(current.R_cp_ns-previous.R_cp_ns)+(current.W_drain_ns-previous.W_drain_ns)+(current.W_finish_ns-previous.W_finish_ns):0;
 out->game_ms=(total>renderer?total-renderer:0)*scale;
 out->bytes_hashed_mb=valid?double(current.bytes_hashed-previous.bytes_hashed)/(1024*1024):0;
 previous=current; previous_gpu=gpu; return 0;
}
int t8_diag_dump_snapshot(void) {
 static std::atomic<uint64_t> seq{};
 T8DiagBreakdown b{}; t8_diag_get_breakdown(&b);
 LiftWaitSample wait{}; if(lift_wait_snapshot)lift_wait_snapshot(&wait);
 const char* build=lift_session_build?lift_session_build():nullptr;
 std::string id=build && *build?build:"host";
 for(auto& c:id) if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_')) c='_';
#ifdef __SWITCH__
 const std::string root="sdmc:/me1/runs/";
#else
#ifdef T8_DIAG_TEST_ROOT
 const std::string root=T8_DIAG_TEST_ROOT;
#else
 const std::string root="/me1/runs/";
#endif
#endif
 std::error_code ec; std::filesystem::create_directories(root+id,ec);
 if(ec) return -ec.value();
 int fd=-1;
 uint64_t snapshot_seq=0;
 for(unsigned tries=0;tries<1024;++tries) {
  snapshot_seq=++seq;
  auto path=root+id+"/snapshot-"+std::to_string(snapshot_seq)+".txt";
  fd=open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL,0644);
  if(fd>=0) break;
  if(errno!=EEXIST) return -errno;
 }
 if(fd<0) return -EEXIST;
 char text[1536];
 int n=snprintf(text,sizeof(text),"game_ms=%.6f cp_ms=%.6f gpu_ms=%.6f drain_ms=%.6f finish_ms=%.6f scan_ms=%.6f bytes_hashed_mb=%.6f gpu_wait_ms=%llu spin_wait_ms=%llu sleep_wait_ms=%llu game_cpu_ms=%llu cp_pm4_ns=%llu cp_t351_flush_ns=%llu cp_upload_ns=%llu cp_detile_ns=%llu cp_stencil_ns=%llu cp_submit_ns=%llu rt_reuploads=%llu eop_finishes=%llu gpu_dirty_marks=%llu shaders_compiling=%llu vma_mb=%.6f\neop=%u hash=%u compute=%u gc=%u mrt_remap=1 lds_barriers=1 shader_options_require_restart=1 pm4_available=%u\n",
 b.game_ms,b.cp_ms,b.gpu_ms,b.drain_ms,b.finish_ms,b.scan_ms,b.bytes_hashed_mb,
 (unsigned long long)wait.gpu_wait_ms,(unsigned long long)wait.spin_wait_ms,(unsigned long long)wait.sleep_wait_ms,(unsigned long long)wait.game_cpu_ms,
 (unsigned long long)T8::Profile::cp_pm4_ns.load(),(unsigned long long)T8::Profile::cp_t351_flush_ns.load(),
 (unsigned long long)T8::Profile::cp_upload_ns.load(),(unsigned long long)T8::Profile::cp_detile_ns.load(),
 (unsigned long long)T8::Profile::cp_stencil_ns.load(),(unsigned long long)T8::Profile::cp_submit_ns.load(),
 (unsigned long long)b.rt_reuploads,(unsigned long long)b.eop_finishes,(unsigned long long)b.gpu_dirty_marks,(unsigned long long)b.shaders_compiling,b.vma_mb,
 t8_diag_get(0),t8_diag_get(1),t8_diag_get(2),t8_diag_get(3),unsigned(t8_diag_capture_pm4_one_frame!=nullptr));
 int rc=0; size_t done=0;
 while(done<size_t(n)) { auto wrote=write(fd,text+done,n-done);if(wrote<0&&errno==EINTR)continue;if(wrote<=0){rc=-errno;break;}done+=wrote; }
 if(close(fd)<0 && !rc) rc=-errno;
 if(!rc && !T487::Request(root+id+"/gpu-passes-"+std::to_string(snapshot_seq)+".txt"))
  std::fprintf(stderr,"T487 GPU capture already pending\n");
 if(!rc && t8_diag_capture_pm4_one_frame) t8_diag_capture_pm4_one_frame();
 return rc;
}
}

extern "C" int t537_bink_active();
extern "C" void t63_gate_format(char* dst,size_t size) {
 const auto row=T63::Latest();
 const unsigned requested=T8::Diag::Get(T8_DIAG_BINK_FINISH), active=t537_bink_active();
#define C(x) (unsigned long long)T63::x.load(std::memory_order_relaxed)
 snprintf(dst,size,"T63 scope=global req=%u bink_active=%u effective=%u default=%u transitions=%llu open=%llu close=%llu submit=%llu eligible=%llu wait=%llu returned=%llu attempts=%llu ok=%llu timeout=%llu error=%llu result=%d tick=%llu wait_tick=%llu duplicate=%llu dcb_begin=%llu dcb_end=%llu dcb_live=%llu dcb_submit=%llu dcb_wait=%llu row_tick=%llu row_dcb=%llu row_live=%llu row_wait=%llu row_attempts=%llu row_result=%d",
 requested,active,requested,T537_BINK_FINISH_DEFAULT,C(changes),C(opens),C(closes),C(submits),C(eligible),C(waits),C(returned),C(attempts),C(success),C(timeout),C(errors),T63::last_result.load(),C(last_tick),C(wait_tick),C(duplicates),C(dcb_begin),C(dcb_end),C(dcb_live),C(dcb_submits),C(dcb_waits),(unsigned long long)row.tick,(unsigned long long)row.dcb,(unsigned long long)row.live,(unsigned long long)row.waits,(unsigned long long)row.attempts,row.result);
#undef C
}

extern "C" uint64_t t8_profile_now_ns(void) {
 return T8::Profile::Now();
}

extern "C" int t8_cp_elapsed_snapshot(uint64_t* ns_out, uint64_t* ts_ns_out) {
 const uint64_t ts = T8::Profile::last_cp_elapsed_ts_ns.load(std::memory_order_acquire);
 const uint64_t ns = T8::Profile::last_cp_elapsed_ns.load(std::memory_order_relaxed);
 if (ts_ns_out) *ts_ns_out = ts;
 if (ns_out) *ns_out = ns;
 return ts != 0 ? 1 : 0;
}
