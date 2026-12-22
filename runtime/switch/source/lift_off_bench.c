/* SPDX-License-Identifier: MIT */
#include "lift_off_bench.h"
#include "lift_autobench.h"
#include "lift_capture_exit.h"
#include "lift_session.h"
#include "lift_capture_context.h"
#include <stdatomic.h>
#include <errno.h>
#include <stdio.h>
extern int lift_diag_enabled(void) __attribute__((weak));
extern int lift_telemetry_errno(void);
static LiftBench timer;
static FILE *receipt;
static atomic_uint active,done;
void lift_off_bench_mark(uint64_t now){
 if(!lift_capture_reserved_id()||atomic_load(&active)||lift_capture_exit_active())return;
 if(!lift_capture_exit_begin(9))return;
 if(!lift_capture_image_arm(lift_capture_reserved_id()))lift_capture_io_report("sequence_image_arm",EINVAL);
 LiftBenchPlan plan={.enabled=1};lift_bench_begin(&timer,&plan,now);
 timer.state=LIFT_BENCH_MEASURING;timer.marked=1;timer.mark_ms=now;
 char path[512];
 if(lift_session_path(path,sizeof path,"off-autobench.jsonl"))receipt=lift_capture_io_open(path,"w");
 else lift_capture_io_fail("off_path",errno);
 if(receipt)lift_capture_write_identity(receipt);
 if(receipt)fprintf(receipt,"{\"event\":\"MARK\",\"mark_ms\":%llu,\"duration_ms\":60000}\n",(unsigned long long)now);
 if(lift_telemetry_errno())lift_capture_io_report("off_prior_sampler_error",lift_telemetry_errno());
 if(!receipt)atomic_store(&done,1);
 atomic_store_explicit(&active,1,memory_order_release);lift_capture_sequence_start(now);
}
void lift_off_bench_finish(uint64_t now){
 if(!atomic_load_explicit(&active,memory_order_acquire)||atomic_exchange(&done,1))return;
 if(receipt){fprintf(receipt,"{\"event\":\"DONE\",\"elapsed_ms\":%llu,\"complete\":%s}\n",(unsigned long long)(now>=timer.mark_ms?now-timer.mark_ms:0),now>=timer.mark_ms&&now-timer.mark_ms>=60000?"true":"false");lift_capture_io_close(receipt);receipt=0;}
}
void lift_off_bench_poll(uint64_t now){
 if(!atomic_load_explicit(&active,memory_order_acquire))return;
 if(lift_capture_phase()==LIFT_CAPTURE_OFF&&lift_diag_enabled&&lift_diag_enabled()){
  lift_off_bench_finish(now);lift_capture_sequence_abort(now,"off_diagnostic_enabled");
 }
 lift_capture_sequence_poll(now);
}
int lift_off_bench_active(void){return atomic_load_explicit(&active,memory_order_acquire);}
unsigned lift_off_bench_revision(void){return lift_capture_phase_revision();}
void lift_off_bench_text(char*out,size_t cap,uint64_t now){
 if(!lift_off_bench_active()){if(cap)*out=0;return;}
 unsigned state=lift_capture_phase();
 if(state==LIFT_CAPTURE_OFF)snprintf(out,cap,"OFF: MIDIENDO %llu/60 s",(unsigned long long)(now>=timer.mark_ms?(now-timer.mark_ms)/1000:0));
 else snprintf(out,cap,"OFF->CP: %s%s",lift_capture_phase_reason(),lift_capture_exit_error()?" - ERROR":"");
}
