/* SPDX-License-Identifier: MIT */
#include "lift_session.h"
#include "lift_wait_profile.h"
#include "lift_2c0.h"
#include "lift_vc_profile.h"
#include "lift_main_waits.h"
#ifdef LIFT_PROFILE_ME2
#include "t8_diag_switches.h"
#else
#include "../../../renderer/switch_videocore/include/t8_diag_switches.h"
#endif
extern int lift_videoout_buf_count(void) __attribute__((weak));
extern int t8_diag_get_breakdown(T8DiagBreakdown*) __attribute__((weak));
extern void t8_phase0_counters(uint64_t*, size_t) __attribute__((weak));
extern void t497_cp_counters(uint64_t*, size_t) __attribute__((weak));
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
static uint64_t tick_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000u; }
#else
#include <time.h>
static uint64_t tick_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000u+t.tv_nsec/1000000u; }
#endif
static int append(char *out,size_t cap,size_t *used,const char *fmt,...) {
    va_list ap; va_start(ap,fmt); int n=vsnprintf(out+*used,cap-*used,fmt,ap); va_end(ap);
    if(n<0 || (size_t)n>=cap-*used) return 0;
    *used+=(size_t)n;
    return 1;
}
static int roles(char *out,size_t cap,size_t *used,const Lift2c0Snapshot *a) {
    static const char *names[]={"guest","cp","pending_ops","audio"
#if defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
    ,"input","aux","draw_rec"
#endif
    };
    if(!append(out,cap,used," affinity_generation=%llu",(unsigned long long)a->generation))return 0;
    for(unsigned i=0;i<LIFT_2C0_ROLES;i++) {
        const Lift2c0Record *r=&a->roles[i];
        if(!append(out,cap,used," %s_valid=%u %s_updates=%llu %s_process=%llx %s_chosen=%llx %s_before=%llx %s_after=%llx %s_core=%d %s_ideal=%d %s_priority=%d %s_rc=%x,%x,%x,%x,%x",names[i],r->valid,names[i],(unsigned long long)r->updates,names[i],(unsigned long long)r->process,names[i],(unsigned long long)r->chosen,names[i],(unsigned long long)r->before,names[i],(unsigned long long)r->after,names[i],r->core_now,names[i],r->ideal,names[i],r->priority,names[i],r->info_rc,r->before_rc,r->priority_rc,r->set_rc,r->after_rc))return 0;
    }
    return 1;
}
/* Serialized by lift_session sample_lock, including final samples. */
extern int lift_vc_presentation_snapshot(LiftVcPresentationSnapshot*) __attribute__((weak));
extern void lift_vk_descriptor_cache_snapshot(uint64_t*,uint64_t*) __attribute__((weak));
extern void lift_vk_api_lock_top(char*,size_t) __attribute__((weak));
static LiftVcPresentationSnapshot sample_present;
static int sample_present_valid, sample_scope;
void lift_profile_presentation_begin(void) {
    memset(&sample_present,0,sizeof sample_present);
    sample_present.size=sizeof sample_present; sample_present.version=1;
    sample_present_valid=lift_vc_presentation_snapshot ? lift_vc_presentation_snapshot(&sample_present) : 0;
    sample_scope=1;
}
void lift_profile_presentation_end(char *out,size_t cap,int cpu_valid) {
    LiftVcPresentationSnapshot after={0}; after.size=sizeof after;after.version=1;
    int valid=lift_vc_presentation_snapshot ? lift_vc_presentation_snapshot(&after) : 0;
    int same=cpu_valid && sample_present_valid>0 && valid>0 && !memcmp(&after,&sample_present,sizeof after);
    snprintf(out,cap," cpu_snapshot_coherent=%d cpu_snapshot_generation=%llu cpu_snapshot_sequence=%llu cpu_snapshot_after_generation=%llu cpu_snapshot_after_sequence=%llu",same,(unsigned long long)sample_present.generation,(unsigned long long)sample_present.last_sequence,(unsigned long long)after.generation,(unsigned long long)after.last_sequence);
    sample_scope=0;
}
extern void lift_vc_gpu_hash_metrics(uint64_t *values);
static int snapshot(char *out,size_t cap,void *unused) {
    (void)unused; LiftVcProfile p={0}; LiftVcProfileError e={0}; LiftVcBridgeProfile b={0}; LiftVcShutdownStatus s={0}; Lift2c0Snapshot a={0};
    if(!sample_scope) lift_profile_presentation_begin();
    int pv;
    if(lift_vc_presentation_snapshot) { p=sample_present.profile; pv=sample_present_valid; }
    else pv=lift_vc_profile_snapshot(&p);
    int ev=lift_vc_profile_error_snapshot(&e),sv=lift_vc_shutdown_snapshot(&s);
    lift_vc_bridge_profile_snapshot(&b); lift_2c0_snapshot(&a);
    if(lift_wait_finish_sample) lift_wait_finish_sample(p.W_finish_ns);
    size_t n=0;
    if(!append(out,cap,&n,"PROFILE valid=%d frames=%llu F_ns=%llu R_ns=%llu scan_ns=%llu upload_ns=%llu drain_ns=%llu finish_ns=%llu api_fail=%llu api_wait_ns=%llu bytes_hashed=%llu invalidations=%llu gen_skips=%llu scan_unmapped=%llu never_gpu_modified=%llu upload_unscanned=%llu error_valid=%d error_count=%llu operation=%.48s message=%.192s bridge_try_fail=%llu bridge_wait_ns=%llu bridge_errors=%llu shutdown_valid=%d apply_attempted=%u apply_failed=%u drain_attempted=%u drain_completed=%u drain_failed=%u abandoned=%u apply_error=%.192s drain_error=%.192s",pv,(unsigned long long)p.frames,(unsigned long long)p.F_ns,(unsigned long long)p.R_cp_ns,(unsigned long long)p.S_scan_ns,(unsigned long long)p.S_upload_ns,(unsigned long long)p.W_drain_ns,(unsigned long long)p.W_finish_ns,(unsigned long long)p.api_fail,(unsigned long long)p.api_wait_ns,(unsigned long long)p.bytes_hashed,(unsigned long long)p.invalidations,(unsigned long long)p.gen_skips,(unsigned long long)p.scan_unmapped,(unsigned long long)p.never_gpu_modified,(unsigned long long)p.upload_unscanned,ev,(unsigned long long)e.count,e.operation,e.message,(unsigned long long)b.try_fail,(unsigned long long)b.wait_ns,(unsigned long long)b.errors,sv,s.apply_attempted,s.apply_failed,s.drain_attempted,s.drain_completed,s.drain_failed,s.resources_abandoned,s.apply_error,s.drain_error) || !roles(out,cap,&n,&a)) return (int)cap;
    uint64_t cache_hits=0,cache_misses=0;
    if(lift_vk_descriptor_cache_snapshot)lift_vk_descriptor_cache_snapshot(&cache_hits,&cache_misses);
    if(!append(out,cap,&n," desc_cache_hits=%llu desc_cache_misses=%llu",(unsigned long long)cache_hits,(unsigned long long)cache_misses))return (int)cap;
    if(lift_vk_api_lock_top){char api_top[128]={0};lift_vk_api_lock_top(api_top,sizeof api_top);if(!append(out,cap,&n," %s",api_top))return (int)cap;}
    if(!append(out,cap,&n," presentation_available=%d presentation_valid=%d presentation_generation=%llu presentation_sequence=%llu presentation_completed=%llu presentation_images=%llu presentation_blanks=%llu presentation_failed=%llu presentation_host_sequence=%llu presentation_state=%llu",lift_vc_presentation_snapshot!=0,sample_present_valid,(unsigned long long)sample_present.generation,(unsigned long long)sample_present.last_sequence,(unsigned long long)sample_present.completed,(unsigned long long)sample_present.images,(unsigned long long)sample_present.blanks,(unsigned long long)sample_present.failed,(unsigned long long)sample_present.host_sequence,(unsigned long long)sample_present.state))return (int)cap;
    uint64_t metrics[5]={0}; lift_vc_gpu_hash_metrics(metrics);
    if(!append(out,cap,&n," gpu_ns=%llu gpu_ts_submits=%llu unmap_bumps=%llu pages_never=%llu pages_known_rehash=%llu",(unsigned long long)metrics[0],(unsigned long long)metrics[1],(unsigned long long)metrics[2],(unsigned long long)metrics[3],(unsigned long long)metrics[4])) return (int)cap;
    if(t8_phase0_counters) {
      uint64_t counts[13]={0};t8_phase0_counters(counts,13);
      const char* names[]={"submits","fin_eop","fin_relmem","fin_buf","fin_img","fin_present","fin_other","img_upload_bytes","rt_reuploads","t450_gpu_dirty_marks","stencil_refreshes","stencil_clear_fast","stencil_copy_fallback"};
      for(unsigned i=0;i<13;++i) if(!append(out,cap,&n," %s=%llu",names[i],(unsigned long long)counts[i])) return (int)cap;
    }
    if(t497_cp_counters) {
      uint64_t counts[6]={0}; t497_cp_counters(counts,6);
      const char* names[]={"cp_pm4_ns","cp_t351_flush_ns","cp_upload_ns","cp_detile_ns","cp_stencil_ns","cp_submit_ns"};
      for(unsigned i=0;i<6;++i) if(!append(out,cap,&n," %s=%llu",names[i],(unsigned long long)counts[i])) return (int)cap;
    }
    if(t8_diag_get_breakdown) {
      T8DiagBreakdown d={0};
      if(!t8_diag_get_breakdown(&d) && !append(out,cap,&n," cp_ms=%.6f game_ms=%.6f gpu_ms=%.6f vma_mb=%.6f",d.cp_ms,d.game_ms,d.gpu_ms,d.vma_mb)) return (int)cap;
    }
#if defined(LIFT_DIAG_OVERLAP) && LIFT_DIAG_OVERLAP
    if(lift_videoout_buf_count && !append(out,cap,&n," vo_buf_count=%d",lift_videoout_buf_count())) return (int)cap;
    {
      LiftMainWaitsSample mw={0};
      int mw_ok=lift_main_waits_sample(&mw);
      if(!append(out,cap,&n," mw_valid=%d mw_wall_ns=%llu mw_cpu_ns=%llu mw_wait_ns=%llu mw_desched_ns=%llu mw_skew_ns=%llu mw_mutex_ns=%llu mw_cond_ns=%llu mw_sema_ns=%llu mw_evf_ns=%llu mw_hle_ns=%llu mw_join_ns=%llu mw_eq_ns=%llu mw_vo_ns=%llu mw_slp_ns=%llu mw_yld_ns=%llu mw_cnt_mutex=%llu mw_cnt_cond=%llu mw_cnt_sema=%llu mw_cnt_evf=%llu mw_cnt_hle=%llu mw_cnt_join=%llu mw_cnt_eq=%llu mw_cnt_vo=%llu mw_cnt_slp=%llu mw_cnt_yld=%llu",
        mw_ok?mw.valid:0,(unsigned long long)mw.wall_ns,(unsigned long long)mw.cpu_ns,(unsigned long long)mw.total_wait_ns,(unsigned long long)mw.desched_ns,(unsigned long long)mw.skew_ns,
        (unsigned long long)mw.kind_ns[LIFT_MW_MUTEX],(unsigned long long)mw.kind_ns[LIFT_MW_COND],(unsigned long long)mw.kind_ns[LIFT_MW_SEMA],(unsigned long long)mw.kind_ns[LIFT_MW_EVF],(unsigned long long)mw.kind_ns[LIFT_MW_HLE_LOCK],
        (unsigned long long)mw.kind_ns[LIFT_MW_JOIN],(unsigned long long)mw.kind_ns[LIFT_MW_EQUEUE],(unsigned long long)mw.kind_ns[LIFT_MW_VO],(unsigned long long)mw.kind_ns[LIFT_MW_SLEEP],(unsigned long long)mw.kind_ns[LIFT_MW_YIELD],
        (unsigned long long)mw.kind_count[LIFT_MW_MUTEX],(unsigned long long)mw.kind_count[LIFT_MW_COND],(unsigned long long)mw.kind_count[LIFT_MW_SEMA],(unsigned long long)mw.kind_count[LIFT_MW_EVF],(unsigned long long)mw.kind_count[LIFT_MW_HLE_LOCK],
        (unsigned long long)mw.kind_count[LIFT_MW_JOIN],(unsigned long long)mw.kind_count[LIFT_MW_EQUEUE],(unsigned long long)mw.kind_count[LIFT_MW_VO],(unsigned long long)mw.kind_count[LIFT_MW_SLEEP],(unsigned long long)mw.kind_count[LIFT_MW_YIELD])) return (int)cap;
    }
#endif
    return (int)n;
}
static void fatal_write(char *payload) {
    char line[2304]; const char *build=lift_session_build(),*run=lift_session_run(); if(!build||!run)return;
    for(char *p=payload;*p;p++)if(*p=='\r'||*p=='\n')*p=' ';
    int n=snprintf(line,sizeof line,"build=%s run=%s tick=%llu %s\n",build,run,(unsigned long long)tick_ms(),payload);
    if(n>0&&(size_t)n<sizeof line)(void)lift_session_append_profile(line,(unsigned long)n,1);
}
static void affinity_fatal(const Lift2c0Snapshot *a,void *unused) {
    (void)unused; char data[2048]; size_t n=0;
    if(append(data,sizeof data,&n,"FATAL_AFFINITY")&&roles(data,sizeof data,&n,a))fatal_write(data);
}
static void shutdown_fatal(const LiftVcShutdownStatus *s,void *unused) {
    (void)unused; char data[600]; size_t n=0;
    if(append(data,sizeof data,&n,"FATAL_SHUTDOWN apply_attempted=%u apply_failed=%u drain_attempted=%u drain_completed=%u drain_failed=%u abandoned=%u apply_error=%.192s drain_error=%.192s",s->apply_attempted,s->apply_failed,s->drain_attempted,s->drain_completed,s->drain_failed,s->resources_abandoned,s->apply_error,s->drain_error))fatal_write(data);
}
void lift_profile_integration_register(void) {
    lift_main_waits_init_baseline();
    lift_profile_register(snapshot,NULL);
    lift_2c0_set_fatal_sink(affinity_fatal,NULL);
    lift_vc_shutdown_set_fatal_sink(shutdown_fatal,NULL);
}
