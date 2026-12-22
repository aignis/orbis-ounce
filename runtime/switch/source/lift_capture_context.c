/* SPDX-License-Identifier: MIT */
#include "lift_capture_context.h"
#include "lift_scene_result.h"
extern int lift_scene_result(unsigned,LiftSceneResult*) __attribute__((weak));
#include "lift_capture_exit.h"
#include "lift_session.h"
#include "lift_off_bench.h"
#include <stdatomic.h>
#include <string.h>
#include <errno.h>
extern uint64_t r0seg_generation_value(void);
extern void lift_r0v3_request_capture(void);
extern int lift_scene_observe(unsigned,uint64_t,uint64_t,uint64_t,uint64_t);
static atomic_flag scene_gate=ATOMIC_FLAG_INIT;
static atomic_uint reserved,ready;static uint64_t mark_id,mark_ns,capture_id,generation;
int lift_capture_mark_prepare(unsigned mark,uint64_t ns){
 if(!mark||!ns)return 0;unsigned zero=0;if(!atomic_compare_exchange_strong(&reserved,&zero,1))return 0;
 mark_id=mark;mark_ns=capture_id=ns;generation=r0seg_generation_value()+1;
 if(!generation){atomic_store(&reserved,0);return 0;}return 1;
}
void lift_capture_mark_commit(void){
 if(!atomic_load(&reserved)||atomic_load(&ready))return;
 /* Synchronous bounded observation MUST finish before the request can admit B. */
 if(atomic_flag_test_and_set_explicit(&scene_gate,memory_order_acquire)){lift_capture_io_report("scene_context_busy",EBUSY);return;}
 if(atomic_load(&ready)){atomic_flag_clear_explicit(&scene_gate,memory_order_release);return;}
 int written=lift_scene_observe(2,mark_id,mark_ns,capture_id,generation);
 LiftSceneResult observation={0};int have=lift_scene_result&&lift_scene_result(2,&observation);
 atomic_store_explicit(&ready,1,memory_order_release);
 atomic_flag_clear_explicit(&scene_gate,memory_order_release);lift_off_bench_mark(mark_ns/1000000ull);
 char line[768];snprintf(line,sizeof line,"CAPTURE_SCENE mark=%llu capture=%llu generation=%llu receipt_written=%d result_available=%d observation.valid=%d reads=%u bytes=%u budget_exhausted=%d reason=%s receipt_reason=%s scene_ready=null scene_ready_reason=no_accredited_scene_readiness_signal acquisition_complete=%d physical_context_complete=0",(unsigned long long)mark_id,(unsigned long long)capture_id,(unsigned long long)generation,written,have,observation.observation_valid,observation.reads,observation.bytes,observation.budget_exhausted,have?observation.reason:"result_unavailable",have?observation.receipt_reason:"result_unavailable",written&&have&&observation.identity_valid&&observation.receipt_written);
 lift_session_log_line(line);
 if(!written||!have||!observation.receipt_written||!observation.identity_valid)lift_capture_io_report(!have?"scene_result_unavailable":!observation.identity_valid?"scene_identity_invalid":"scene_receipt_failed",!have?ENODATA:!observation.identity_valid?EINVAL:EIO);
}
void lift_capture_observe_phase(unsigned phase,uint64_t ns){
 if(phase>=2||atomic_load(&reserved))return;
 if(atomic_flag_test_and_set_explicit(&scene_gate,memory_order_acquire))return;
 if(!atomic_load(&reserved))(void)lift_scene_observe(phase,0,ns,0,0);
 atomic_flag_clear_explicit(&scene_gate,memory_order_release);
}
uint64_t lift_capture_marker_tramo(void){return atomic_load_explicit(&ready,memory_order_acquire)?mark_id:0;}
uint64_t lift_capture_reserved_id(void){return atomic_load_explicit(&ready,memory_order_acquire)?capture_id:0;}
uint64_t lift_capture_reserved_generation(void){return atomic_load_explicit(&ready,memory_order_acquire)?generation:0;}
int lift_capture_mark_ready(void){return atomic_load_explicit(&ready,memory_order_acquire)!=0 && lift_capture_phase()==LIFT_CAPTURE_JOINT;}
static int token(const char* p){return p&&strlen(p)==32&&strspn(p,"0123456789abcdef")==32;}
int lift_capture_write_identity(FILE* f){
 const char* build=lift_session_build();const char* run=lift_session_run();
 if(!f||!atomic_load_explicit(&ready,memory_order_acquire)||!token(build)||!token(run)){lift_capture_io_report("capture_identity",EINVAL);return 0;}
 return fprintf(f,"{\"kind\":\"identity\",\"schema\":1,\"build\":\"%s\",\"run\":\"%s\",\"marker\":{\"tramo\":%llu,\"timestamp_ns\":%llu},\"capture\":%llu,\"generation\":%llu}\n",build,run,(unsigned long long)mark_id,(unsigned long long)mark_ns,(unsigned long long)capture_id,(unsigned long long)generation)>0;
}

/* Coordinator hooks are mandatory for a composed candidate. Missing hooks fail
 * visibly, never admit CP in OFF and never claim drained writers. */
extern int lift_capture_cp_transition(uint64_t) __attribute__((weak));
extern int lift_capture_cp_status(void) __attribute__((weak));
extern void lift_capture_cp_cancel(const char*) __attribute__((weak));
extern int lift_capture_cp_drained(void) __attribute__((weak));
extern int lift_capture_cp_arm_snapshot(LiftCaptureArm*) __attribute__((weak));
static LiftCaptureArm last_arm;
static const char *close_reason="none";
static int transition_result=-2;
static atomic_uint phase,revision,cancelled;
static uint64_t phase_ms,last_ms;
static _Atomic(const char*) phase_reason="idle";
unsigned lift_capture_phase(void){return atomic_load_explicit(&phase,memory_order_acquire);}
const char *lift_capture_phase_reason(void){(void)lift_capture_phase();return phase_reason;}
unsigned lift_capture_phase_revision(void){return atomic_load(&revision);}
static void control_log(const char *event,uint64_t now,const char *reason){
 char line[768];snprintf(line,sizeof line,"CAPTURE_CONTROL event=%s ms=%llu capture=%llu generation=%llu phase=%u transition_result=%d arm_generation=%llu arm=%u admitted=%u config=%d mode=%d arm_error=%d error=%d reason=%s close_reason=%s acquisition_success=%d",
 event,(unsigned long long)now,(unsigned long long)capture_id,(unsigned long long)generation,lift_capture_phase(),transition_result,(unsigned long long)last_arm.generation,last_arm.state,last_arm.admitted,last_arm.config,last_arm.mode,last_arm.error,lift_capture_exit_error(),reason,close_reason,
 lift_capture_phase()==LIFT_CAPTURE_CLOSED&&!atomic_load(&cancelled)&&!lift_capture_exit_error());
 lift_session_log_line(line);
}
static void set_phase(unsigned value,uint64_t now,const char *reason){phase_ms=now;phase_reason=reason;atomic_fetch_add(&revision,1);atomic_store_explicit(&phase,value,memory_order_release);control_log("phase",now,reason);}
void lift_capture_sequence_start(uint64_t now){
 if(lift_capture_phase()!=LIFT_CAPTURE_IDLE)return;
 last_ms=now;set_phase(LIFT_CAPTURE_OFF,now,"OFF_60s");
}
static void abort_capture_error(uint64_t now,const char *reason,int cause){
 if(atomic_exchange(&cancelled,1))return;
 close_reason=reason;lift_capture_io_report(reason,cause);control_log("abort",now,reason);
 if(lift_capture_cp_cancel)lift_capture_cp_cancel(reason);
 set_phase(LIFT_CAPTURE_DRAIN,now,reason);
}
static void abort_capture(uint64_t now,const char *reason){abort_capture_error(now,reason,ETIMEDOUT);}
void lift_capture_sequence_abort(uint64_t now,const char *reason){
 if(lift_capture_phase()==LIFT_CAPTURE_IDLE||lift_capture_phase()==LIFT_CAPTURE_CLOSED)return;
 abort_capture_error(now,reason,ECANCELED);
}
int lift_capture_joint_streams_begin(void){return lift_capture_mark_ready()&&lift_capture_exit_active();}
void lift_capture_sequence_poll(uint64_t now){
 unsigned state=lift_capture_phase();if(state==LIFT_CAPTURE_IDLE||state==LIFT_CAPTURE_CLOSED)return;
 if(now<last_ms){abort_capture_error(last_ms,"sequence_clock_reversed",EDOM);return;}last_ms=now;
 if(state==LIFT_CAPTURE_OFF){
  if(now-phase_ms<60000)return;
  lift_off_bench_finish(now);
  set_phase(LIFT_CAPTURE_TRANSITION,now,"discard_cross_phase_intervals");return;
 }
 if(state==LIFT_CAPTURE_TRANSITION){
  if(now-phase_ms>=10000){abort_capture(now,"transition_timeout");return;}
  if(!lift_capture_cp_transition){abort_capture_error(now,"transition_hook_missing",ENOSYS);return;}
  int result=lift_capture_cp_transition(generation);
  if(result!=transition_result){transition_result=result;control_log("transition_result",now,result<0?"failed":result?"ready":"pending");}
  if(result<0){abort_capture_error(now,"transition_failed",EPROTO);return;}
  if(result){set_phase(LIFT_CAPTURE_JOINT,now,"joint_three_tickets_C0_C3");
   last_arm=(LiftCaptureArm){.generation=generation,.state=LIFT_ARM_REQUESTED};
   control_log("arm_request",now,"requested");lift_r0v3_request_capture();}return;
 }
 if(state==LIFT_CAPTURE_JOINT){
  LiftCaptureArm arm={0};
  if(!lift_capture_cp_arm_snapshot||!lift_capture_cp_arm_snapshot(&arm)){
   lift_capture_io_report("arm_snapshot_missing",ENOSYS);abort_capture(now,"arm_snapshot_missing");return;
  }
  if(arm.generation!=generation||arm.state<LIFT_ARM_REQUESTED||arm.state>LIFT_ARM_REJECTED||arm.admitted>3||arm.admitted<last_arm.admitted||arm.state<last_arm.state||(arm.admitted&&arm.state!=LIFT_ARM_ACCEPTED)){
   last_arm=arm;control_log("arm_invalid",now,"incoherent_snapshot");lift_capture_io_report("arm_snapshot_invalid",EPROTO);abort_capture(now,"arm_snapshot_invalid");return;
  }
  if(arm.state!=last_arm.state||arm.admitted!=last_arm.admitted||arm.config!=last_arm.config||arm.mode!=last_arm.mode||arm.error!=last_arm.error){last_arm=arm;control_log("arm_result",now,"snapshot");}
  if(arm.state==LIFT_ARM_REJECTED||arm.error||(arm.state==LIFT_ARM_ACCEPTED&&(arm.config!='3'||arm.mode!=6))){
   lift_capture_io_report("arm_rejected",arm.error?arm.error:EPROTO);abort_capture(now,"arm_rejected");return;
  }
  if(now-phase_ms>=30000){
   abort_capture(now,arm.state==LIFT_ARM_REQUESTED?"arm_request_not_consumed_timeout":arm.state==LIFT_ARM_CONSUMED?"arm_result_timeout":!arm.admitted?"joint_no_admission_timeout":"joint_timeout_missing_tickets_or_C3");return;
  }
  int result=lift_capture_cp_status?lift_capture_cp_status():-1;
  if(result<0){abort_capture_error(now,"joint_failed_or_status_missing",lift_capture_cp_status?EIO:ENOSYS);return;}
  if(result){
   if(arm.state!=LIFT_ARM_ACCEPTED||arm.admitted!=3){abort_capture_error(now,"joint_complete_without_admission",EPROTO);return;}
   close_reason="complete";set_phase(LIFT_CAPTURE_DRAIN,now,"writers_draining");return;}
  return;
 }
 if(state==LIFT_CAPTURE_DRAIN){
  if(lift_capture_cp_drained&&lift_capture_cp_drained()&&lift_capture_exit_closed()){set_phase(LIFT_CAPTURE_CLOSED,now,atomic_load(&cancelled)?close_reason:"complete");return;}
  if(now-phase_ms>=10000){close_reason="drain_timeout_writers_pending";lift_capture_io_report("drain_timeout",ETIMEDOUT);set_phase(LIFT_CAPTURE_FAILED,now,"drain_timeout_writers_pending");}return;
 }
 /* After a timeout retain error but permit an eventual safe writer closure. */
 if(state==LIFT_CAPTURE_FAILED&&lift_capture_cp_drained&&lift_capture_cp_drained()&&lift_capture_exit_closed())set_phase(LIFT_CAPTURE_CLOSED,now,"closed_after_drain_timeout");
}
