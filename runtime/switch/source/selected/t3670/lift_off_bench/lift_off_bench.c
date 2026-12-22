/* SPDX-License-Identifier: MIT */
#include "lift_off_bench.h"
#include "lift_autobench.h"
#include "lift_capture_exit.h"
#include "lift_session.h"
#include <stdatomic.h>
#include <errno.h>
#include <stdio.h>
extern int lift_diag_enabled(void) __attribute__((weak));
extern int lift_telemetry_errno(void);
static LiftBench timer;
static FILE *receipt;
static atomic_uint active,done;
void lift_off_bench_mark(uint64_t now){
 if(atomic_load(&active)||lift_capture_exit_active()||(lift_diag_enabled&&lift_diag_enabled()))return;
 if(!lift_capture_exit_begin(1))return;
 LiftBenchPlan plan={.enabled=1};lift_bench_begin(&timer,&plan,now);
 timer.state=LIFT_BENCH_MEASURING;timer.marked=1;timer.mark_ms=now;
 char path[512];
 if(lift_session_path(path,sizeof path,"off-autobench.jsonl"))receipt=lift_capture_io_open(path,"w");
 else lift_capture_io_fail("off_path",errno);
 if(receipt)fprintf(receipt,"{\"event\":\"MARK\",\"mark_ms\":%llu,\"duration_ms\":60000}\n",(unsigned long long)now);
 if(lift_telemetry_errno())lift_capture_io_report("off_prior_sampler_error",lift_telemetry_errno());
 if(!receipt)atomic_store(&done,1);
 atomic_store_explicit(&active,1,memory_order_release);
}
void lift_off_bench_poll(uint64_t now){
 if(!atomic_load_explicit(&active,memory_order_acquire)||atomic_load(&done))return;
 uint64_t buttons=0;lift_bench_step(&timer,now,0,0,&buttons);
 if(lift_diag_enabled&&lift_diag_enabled()){timer.state=LIFT_BENCH_ABORT;lift_capture_io_report("off_diagnostic_enabled",EINVAL);}
 if(timer.state<LIFT_BENCH_DONE)return;
 if(timer.state!=LIFT_BENCH_DONE)lift_capture_io_report("off_timer_aborted",EINVAL);
 if(receipt){fprintf(receipt,"{\"event\":\"DONE\",\"elapsed_ms\":%llu}\n",(unsigned long long)(now>=timer.mark_ms?now-timer.mark_ms:0));lift_capture_io_close(receipt);receipt=0;}
 atomic_store(&done,1);
}
int lift_off_bench_active(void){return atomic_load_explicit(&active,memory_order_acquire);}
unsigned lift_off_bench_revision(void){return atomic_load(&done);}
void lift_off_bench_text(char*out,size_t cap,uint64_t now){
 if(!lift_off_bench_active()){if(cap)*out=0;return;}
 if(atomic_load(&done))snprintf(out,cap,"OFF: %s - salida automatica",lift_capture_exit_error()?"ERROR E/S": "CERRADO");
 else if(lift_capture_exit_error())snprintf(out,cap,"OFF: ERROR E/S - medicion invalida");
 else snprintf(out,cap,"OFF: MIDIENDO %llu/60 s",(unsigned long long)(now>=timer.mark_ms?(now-timer.mark_ms)/1000:0));
}

