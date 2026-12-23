/* Separate OS tasks: no filesystem calls in guest hooks or the 100 Hz sampler. */
#include "capture.h"
#include "guest_context.h"
#include <switch.h>
#include <stdatomic.h>
extern _Thread_local LiftGuestContext *lift_host_active_context_v2;
#ifndef PF_BUILD_ENABLE
#define PF_BUILD_ENABLE 0
#endif
#ifndef PF_DELAY_SECONDS
#define PF_DELAY_SECONDS 30
#endif
#ifndef PF_DURATION_SECONDS
#define PF_DURATION_SECONDS 30
#endif
extern int lift_pf_open(void);
extern int lift_pf_write(const void*,size_t,void*);
extern void lift_pf_close(int);
static PfCapture capture;
static PcMeta initial;
static Thread sample_thread,write_thread;
static atomic_uint ready,reason,sample_done;
static int sample_created,write_created;
static uint64_t now(void){return armTicksToNs(armGetSystemTick());}
static void sample(void*unused){
 (void)unused;
 while(!atomic_load_explicit(&ready,memory_order_acquire) && !atomic_load(&reason))svcSleepThread(PF_NS);
 while(!atomic_load(&reason)&&!capture.finished){pc_tick(&capture,now());svcSleepThread(PF_NS);}
 if(!capture.finished)pc_finish(&capture,now(),atomic_load(&reason));
 atomic_store_explicit(&sample_done,1,memory_order_release);
}
static void writer(void*unused){
 (void)unused;
 while(!atomic_load_explicit(&ready,memory_order_acquire)&&!atomic_load(&sample_done))svcSleepThread(PF_NS);
 /* Configuration and owner have been published by the principal. */
 if(!lift_pf_write(&initial,sizeof initial,0)){atomic_store(&reason,PC_IO);}
 while(!atomic_load_explicit(&sample_done,memory_order_acquire)){
  if(atomic_load(&reason)!=PC_IO&&!pc_drain(&capture,lift_pf_write,0))atomic_store(&reason,PC_IO);
  svcSleepThread(100000000ll);
 }
 int ok=0;
 if(atomic_load(&reason)!=PC_IO)ok=pc_seal(&capture,lift_pf_write,0);
 lift_pf_close(ok&&capture.meta.state==PC_COMPLETE);
}
void pf_switch_init(void){
 if(pc_configure(&capture,PF_BUILD_ENABLE,(uint64_t)PF_DELAY_SECONDS*PF_SECOND,(uint64_t)PF_DURATION_SECONDS*PF_SECOND))__builtin_trap();
 initial=capture.meta;
 if(!PF_BUILD_ENABLE)return;
 if(!lift_pf_open()){capture.meta.state=PC_FAILED;return;}
 Result rc=threadCreate(&sample_thread,sample,0,0,0x10000,0x2c,-2);
 if(R_FAILED(rc))goto fail;
 sample_created=1;
 if(R_FAILED(threadStart(&sample_thread))){threadClose(&sample_thread);sample_created=0;goto fail;}
 rc=threadCreate(&write_thread,writer,0,0,0x10000,0x2c,-2);
 if(R_FAILED(rc))goto fail;
 write_created=1;
 if(R_FAILED(threadStart(&write_thread))){threadClose(&write_thread);write_created=0;goto fail;}
 return;
fail:
 atomic_store(&reason,PC_START);
 if(sample_created){threadWaitForExit(&sample_thread);threadClose(&sample_thread);sample_created=0;}
 lift_pf_close(0);
}
void pf_switch_principal(void){
 if(!PF_BUILD_ENABLE || capture.meta.state==PC_FAILED)return;
 /* This TLS address is the same opaque native-owner token as activation.
  * No Linux TID, /proc, CPU clock or benchmark-only callback is imported. */
 if(pc_bind(&capture,(uintptr_t)&lift_host_active_context_v2,now()))__builtin_trap();
 initial=capture.meta;
 pf_activate(lift_guest_context_current(),(uintptr_t)&lift_host_active_context_v2);
 atomic_store_explicit(&ready,1,memory_order_release);
}
void pf_switch_failure(void){unsigned zero=0;if(PF_BUILD_ENABLE)atomic_compare_exchange_strong(&reason,&zero,PC_FATAL);}
void pf_switch_stop(void){
 if(!PF_BUILD_ENABLE)return;
 unsigned zero=0;atomic_compare_exchange_strong(&reason,&zero,PC_STOP);
 if(sample_created){threadWaitForExit(&sample_thread);threadClose(&sample_thread);sample_created=0;}
 if(write_created){threadWaitForExit(&write_thread);threadClose(&write_thread);write_created=0;}
}
