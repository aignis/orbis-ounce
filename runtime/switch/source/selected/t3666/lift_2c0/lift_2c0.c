/* SPDX-License-Identifier: MIT */
#include "lift_2c0.h"
#include "lift_affinity_policy.h"
#include <stdlib.h>
#include <string.h>
#if defined(__SWITCH__) || defined(LIFT_2C0_TEST)
#include <switch.h>
static Mutex records_mutex;
#define LOCK() mutexLock(&records_mutex)
#define UNLOCK() mutexUnlock(&records_mutex)
#else
#include <pthread.h>
static pthread_mutex_t records_mutex=PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&records_mutex)
#define UNLOCK() pthread_mutex_unlock(&records_mutex)
#endif
/* T61 changes service placement only. Guest owner policy/corpus stay ad4b4a71.
 * The ordinal is among effective process rights, never a physical core count.
 * This option is for blocked preparation; enabling it does not authorize native graphics. */
#ifdef LIFT_T61_SERVICE_CORE_ORDINAL
#if LIFT_T61_SERVICE_CORE_ORDINAL < 1 || LIFT_T61_SERVICE_CORE_ORDINAL > 63
#error "T61 service ordinal must leave the first permitted core for guest"
#endif
static uint64_t t61_service_mask(uint64_t permitted) {
 for(unsigned i=0;i<LIFT_T61_SERVICE_CORE_ORDINAL && permitted;i++) permitted&=permitted-1;
 return permitted & (0-permitted);
}
#endif
static Lift2c0Snapshot records;
static uint32_t role_handles[LIFT_2C0_ROLES];
uint32_t lift_2c0_role_handle(Lift2c0Role role){return (unsigned)role<LIFT_2C0_ROLES?__atomic_load_n(&role_handles[role],__ATOMIC_ACQUIRE):0u;}
void lift_2c0_forget_handle(uint32_t h){for(unsigned r=1;r<LIFT_2C0_ROLES;r++){uint32_t expected=h;__atomic_compare_exchange_n(&role_handles[r],&expected,0,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);}}
static Lift2c0FatalSink fatal_sink;
static void *fatal_context;
void lift_2c0_set_fatal_sink(Lift2c0FatalSink sink,void *context){LOCK();fatal_sink=sink;fatal_context=context;UNLOCK();}
void lift_2c0_snapshot(Lift2c0Snapshot *out){if(!out)return;LOCK();*out=records;UNLOCK();}
/* Fixed-cores 6-core scheduling pattern inspired by cpypwn/bloodborne-ounce
 * (bb_switch_sched.c, GPL-2.0-or-later). */
#if defined(LIFT_T61_SERVICE_CORE_ORDINAL) || defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
int lift_2c0_profile_available(void) {
 int ready=1;
 LOCK();
 for(unsigned i=
#if defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
 LIFT_2C0_GUEST
#else
 LIFT_2C0_CP
#endif
 ;i<LIFT_2C0_ROLES;i++) {
  const Lift2c0Record *r=&records.roles[i];
  if(r->valid && r->set_rc==LIFT_2C0_PROFILE_UNAVAILABLE) {ready=0;break;}
  if(!r->valid || r->info_rc || r->before_rc || r->priority_rc || r->set_rc ||
     r->after_rc || !lift_affinity_binding_valid(r->process,r->chosen,r->after,r->ideal,r->core_now))ready=-1;
 }
 UNLOCK();return ready;
}
#endif
void lift_2c0_bind_role(Lift2c0Role role){
 if((unsigned)role>=LIFT_2C0_ROLES)return;
#ifdef __SWITCH__
 { Thread *self=threadGetSelf(); if(self && self->handle) __atomic_store_n(&role_handles[role],(uint32_t)self->handle,__ATOMIC_RELEASE); }
#endif
#if defined(__SWITCH__) || defined(LIFT_2C0_TEST)
 Lift2c0Record r={0};r.ideal=-1;r.priority=-1;
 r.info_rc=svcGetInfo(&r.process,InfoType_CoreMask,CUR_PROCESS_HANDLE,0);
 r.before_rc=svcGetThreadCoreMask(&r.ideal,&r.before,CUR_THREAD_HANDLE);
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 int target_prio=-1;
 switch(role){
  case LIFT_2C0_GUEST:
  case LIFT_2C0_CP:
  case LIFT_2C0_DRAW_REC: target_prio=0x2b; break;
  case LIFT_2C0_PENDING_OPS: target_prio=0x2d; break;
  case LIFT_2C0_AUDIO:
  case LIFT_2C0_INPUT: target_prio=0x2e; break;
  case LIFT_2C0_AUX: target_prio=0x2f; break;
  default: break;
 }
 if(target_prio>=0) r.priority_rc=svcSetThreadPriority(CUR_THREAD_HANDLE,target_prio);
#else
 if(role==LIFT_2C0_CP) r.priority_rc=svcSetThreadPriority(CUR_THREAD_HANDLE,0x2b);
#endif
 if(!r.priority_rc) r.priority_rc=svcGetThreadPriority(&r.priority,CUR_THREAD_HANDLE);
 uint64_t g=r.process & (0-r.process),rest=r.process & ~g;
 uint64_t requested_mask=0;
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 (void)g;(void)rest;
 if(lift_affinity_six_available(r.process)){
  uint64_t c0=lift_affinity_nth(r.process,0);
  uint64_t c2=lift_affinity_nth(r.process,2);
  uint64_t c3=lift_affinity_nth(r.process,3);
  uint64_t c4=lift_affinity_nth(r.process,4);
  uint64_t c5=lift_affinity_nth(r.process,5);
  uint64_t aux_mask=c4|c5;
  switch(role){
   case LIFT_2C0_GUEST: r.chosen=c0; requested_mask=c0; break;
   case LIFT_2C0_CP: r.chosen=c2; requested_mask=c2; break;
   case LIFT_2C0_DRAW_REC: r.chosen=c3; requested_mask=c3; break;
   case LIFT_2C0_PENDING_OPS: r.chosen=c4; requested_mask=aux_mask; break;
   case LIFT_2C0_AUDIO:
   case LIFT_2C0_INPUT:
   case LIFT_2C0_AUX: r.chosen=c5; requested_mask=aux_mask; break;
   default: break;
  }
 }
#elif defined(LIFT_T73_SIX_CORE)
 (void)rest;
 unsigned ordinal=role==LIFT_2C0_GUEST?0:(role==LIFT_2C0_CP || role==LIFT_2C0_PENDING_OPS?4:5);
 r.chosen=lift_affinity_six_available(r.process)?lift_affinity_nth(r.process,ordinal):0;
 requested_mask=lift_affinity_requested(r.process,r.chosen);
#elif defined(LIFT_T61_SERVICE_CORE_ORDINAL)
 (void)rest;
 r.chosen=role==LIFT_2C0_GUEST?g:t61_service_mask(r.process);
 requested_mask=lift_affinity_requested(r.process,r.chosen);
#else
 r.chosen=role==LIFT_2C0_GUEST?g:(rest?(rest & (0-rest)):g);
 requested_mask=lift_affinity_requested(r.process,r.chosen);
#endif
 r.set_rc=(R_SUCCEEDED(r.info_rc)&&r.chosen)
  ?svcSetThreadCoreMask(CUR_THREAD_HANDLE,__builtin_ctzll(r.chosen),requested_mask)
  :(r.info_rc?r.info_rc:1);
#if defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
 if(R_SUCCEEDED(r.info_rc) && !r.chosen)r.set_rc=LIFT_2C0_PROFILE_UNAVAILABLE;
#elif defined(LIFT_T61_SERVICE_CORE_ORDINAL)
 if(role!=LIFT_2C0_GUEST && R_SUCCEEDED(r.info_rc) && !r.chosen)
  r.set_rc=LIFT_2C0_PROFILE_UNAVAILABLE;
#endif
 r.after_rc=svcGetThreadCoreMask(&r.ideal,&r.after,CUR_THREAD_HANDLE);
 r.core_now=svcGetCurrentProcessorNumber();r.valid=1;
#if defined(LIFT_T61_SERVICE_CORE_ORDINAL) || defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
 /* A failed or downgraded service binding invalidates a comparison, too. */
 int fatal=R_FAILED(r.info_rc)||R_FAILED(r.before_rc)||R_FAILED(r.priority_rc)||
           R_FAILED(r.set_rc)||R_FAILED(r.after_rc)||
           !lift_affinity_binding_valid(r.process,r.chosen,r.after,r.ideal,r.core_now);
#else
 int fatal=role==LIFT_2C0_GUEST&&(R_FAILED(r.set_rc)||R_FAILED(r.after_rc)||r.after!=r.chosen);
#endif
 Lift2c0FatalSink sink=NULL;void *ctx=NULL;Lift2c0Snapshot final;
 LOCK();r.updates=records.roles[role].updates+1;records.roles[role]=r;++records.generation;
 if(fatal){final=records;sink=fatal_sink;ctx=fatal_context;}
 UNLOCK();
 if(fatal){if(sink)sink(&final,ctx);abort();}
#else
 (void)role; /* host bench has no Horizon SVCs; getters remain available */
#endif
}
void lift_2c0_bind(const char *name,int guest){
 if(guest){lift_2c0_bind_role(LIFT_2C0_GUEST);return;}
 if(!name)return;
 if(!strcmp(name,"shadPS4:GpuCommandProcessor"))lift_2c0_bind_role(LIFT_2C0_CP);
 else if(!strcmp(name,"shadPS4:GpuSchedPriorityPendingOpsRunner"))lift_2c0_bind_role(LIFT_2C0_PENDING_OPS);
 else if(!strcmp(name,"audio"))lift_2c0_bind_role(LIFT_2C0_AUDIO);
#if defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
 else if(!strcmp(name,"input"))lift_2c0_bind_role(LIFT_2C0_INPUT);
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 else if(!strcmp(name,"me1:DrawRec"))lift_2c0_bind_role(LIFT_2C0_DRAW_REC);
#endif
 else lift_2c0_bind_role(LIFT_2C0_AUX);
#endif
}
