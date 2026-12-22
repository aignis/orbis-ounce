/* SPDX-License-Identifier: MIT */
#include "lift_trace_capture.h"
#if defined(__SWITCH__) && LIFT_RUNTIME_TRACE
#include <switch.h>
#include "lift_session.h"
static Thread consumer;
static unsigned quitting,started;
static void consume(void *unused){
 (void)unused;
 for(;;){
  lift_trace_capture_step(armTicksToNs(armGetSystemTick()));
  if(__atomic_load_n(&quitting,__ATOMIC_ACQUIRE))break;
  svcSleepThread(1000000);
 }
 /* Request Stop before waiting for final seal/drain; no game/render locks. */
 lift_trace_capture_request_stop();
 uint64_t deadline=armTicksToNs(armGetSystemTick())+2100000000ull;
 do {lift_trace_capture_step(armTicksToNs(armGetSystemTick()));svcSleepThread(1000000);}while(armTicksToNs(armGetSystemTick())<deadline);
}
void lift_trace_capture_init(void){
 lift_session_log_line("TRACE_ABI2 OFF default; explicit Advanced menu action starts one 60s capture");
 Result rc=threadCreate(&consumer,consume,0,0,128*1024,0x30,-2);
 if(R_SUCCEEDED(rc)){rc=threadStart(&consumer);if(R_FAILED(rc))threadClose(&consumer);}
 if(R_FAILED(rc)){(void)lift_session_failure("trace_abi2","consumer_start_failed",rc,0,-1,0);lift_trace_capture_worker_failed();}
 else __atomic_store_n(&started,1,__ATOMIC_RELEASE);
}
void lift_trace_capture_shutdown(void){if(__atomic_load_n(&started,__ATOMIC_ACQUIRE)){__atomic_store_n(&quitting,1,__ATOMIC_RELEASE);threadWaitForExit(&consumer);threadClose(&consumer);__atomic_store_n(&started,0,__ATOMIC_RELEASE);}}
#else
void lift_trace_capture_init(void){}
void lift_trace_capture_shutdown(void){}
#endif
