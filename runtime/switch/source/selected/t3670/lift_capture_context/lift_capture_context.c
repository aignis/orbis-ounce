/* SPDX-License-Identifier: MIT */
#include "lift_capture_context.h"
#include "lift_capture_exit.h"
#include "lift_session.h"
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
 return generation!=0;
}
void lift_capture_mark_commit(void){
 if(!atomic_load(&reserved)||atomic_load(&ready))return;
 /* Synchronous bounded observation MUST finish before the request can admit B. */
 while(atomic_flag_test_and_set_explicit(&scene_gate,memory_order_acquire)){}
 if(atomic_load(&ready)){atomic_flag_clear_explicit(&scene_gate,memory_order_release);return;}
 (void)lift_scene_observe(2,mark_id,mark_ns,capture_id,generation);
 atomic_store_explicit(&ready,1,memory_order_release);
 atomic_flag_clear_explicit(&scene_gate,memory_order_release);lift_r0v3_request_capture();
}
void lift_capture_observe_phase(unsigned phase,uint64_t ns){
 if(phase>=2||atomic_load(&reserved))return;
 while(atomic_flag_test_and_set_explicit(&scene_gate,memory_order_acquire)){}
 if(!atomic_load(&reserved))(void)lift_scene_observe(phase,0,ns,0,0);
 atomic_flag_clear_explicit(&scene_gate,memory_order_release);
}
uint64_t lift_capture_reserved_id(void){return atomic_load_explicit(&ready,memory_order_acquire)?capture_id:0;}
uint64_t lift_capture_reserved_generation(void){return atomic_load_explicit(&ready,memory_order_acquire)?generation:0;}
int lift_capture_mark_ready(void){return atomic_load_explicit(&ready,memory_order_acquire)!=0;}
static int token(const char* p){return p&&strlen(p)==32&&strspn(p,"0123456789abcdef")==32;}
int lift_capture_write_identity(FILE* f){
 const char* build=lift_session_build();const char* run=lift_session_run();
 if(!f||!lift_capture_mark_ready()||!token(build)||!token(run)){lift_capture_io_report("capture_identity",EINVAL);return 0;}
 return fprintf(f,"{\"kind\":\"identity\",\"schema\":1,\"build\":\"%s\",\"run\":\"%s\",\"marker\":{\"tramo\":%llu,\"timestamp_ns\":%llu},\"capture\":%llu,\"generation\":%llu}\n",build,run,(unsigned long long)mark_id,(unsigned long long)mark_ns,(unsigned long long)capture_id,(unsigned long long)generation)>0;
}
