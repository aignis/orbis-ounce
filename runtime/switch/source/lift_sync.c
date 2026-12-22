#include "partial-mode.h"
/* SPDX-License-Identifier: MIT */
#include "lift_sync.h"
#include <time.h>
uint64_t lift_wait_clock_ns(int realtime) {
 struct timespec t;if(clock_gettime(realtime?CLOCK_REALTIME:CLOCK_MONOTONIC,&t))abort();
 return (uint64_t)t.tv_sec*1000000000ull+t.tv_nsec;
}
#ifdef LIFT_SYNC_CHECKS
_Thread_local unsigned lift_sync_depth;
_Thread_local const LiftMutex *lift_sync_stack[16];
#endif

#ifdef LIFT_SYNC_CHECKS
#include <stdio.h>
#ifndef __SWITCH__
#include <unistd.h>
#include <sys/syscall.h>
#endif
uint64_t lift_service_tid(void){
 static _Thread_local uint64_t tid;
 if(!tid){
#ifdef __SWITCH__
  if(R_FAILED(svcGetThreadId(&tid,CUR_THREAD_HANDLE)))abort();
#else
  long id=syscall(SYS_gettid);if(id<=0)abort();tid=(uint64_t)id;
#endif
  if(!tid)abort();
 }return tid;
}
static void owner_fail(const char* name,uint64_t owner,uint64_t actual){
 fprintf(stderr,"LIFT_SERVICE_OWNER_CONFLICT service=%s owner=%llu actual=%llu\n",name?name:"unnamed",(unsigned long long)owner,(unsigned long long)actual);abort();
}
void lift_service_owner_enter(LiftServiceOwner* o,const char* name){
 uint64_t tid=lift_service_tid(),seen=atomic_load_explicit(&o->owner,memory_order_acquire);
 if(seen==tid){if(o->depth==UINT32_MAX)abort();++o->depth;return;}
 if(seen || !atomic_compare_exchange_strong_explicit(&o->owner,&seen,tid,memory_order_acquire,memory_order_relaxed))owner_fail(name,seen,tid);
 if(o->depth)abort();o->depth=1;
}
void lift_service_owner_leave(LiftServiceOwner* o,const char* name){
 uint64_t tid=lift_service_tid(),owner=atomic_load_explicit(&o->owner,memory_order_relaxed);
 if(owner!=tid || !o->depth)owner_fail(name,owner,tid);
 if(!--o->depth)atomic_store_explicit(&o->owner,0,memory_order_release);
}
unsigned lift_service_owner_pause(LiftServiceOwner* o){
 if(atomic_load_explicit(&o->owner,memory_order_relaxed)!=lift_service_tid() || !o->depth)abort();
 unsigned saved=o->depth;o->depth=1;return saved;
}
void lift_service_owner_restore(LiftServiceOwner* o,unsigned depth){
 if(!depth || o->depth!=1 || atomic_load_explicit(&o->owner,memory_order_relaxed)!=lift_service_tid())abort();o->depth=depth;
}
#endif

#ifdef LIFT_WG_ENABLED
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
/* Each native guest owner writes its own slot. All fields are atomic, with a
 * bounded seqlock read; a busy record is reported, never waited upon. */
extern int me1_current_slot(void);
static LiftWgSnapshot wg[49];
static _Thread_local uint64_t wg_tid;
static uint64_t wg_start_ns,wg_last_flip,wg_flips,wg_submits,wg_started;
static uint64_t wg_tid_get(void){if(!wg_tid)wg_tid=(uint64_t)syscall(SYS_gettid);return wg_tid;}
static LiftWgSnapshot *wg_current(void){int s=me1_current_slot();return s>=-1 && s<48?&wg[s+1]:NULL;}
#define WG_LOAD(p,f) __atomic_load_n(&(p)->f,__ATOMIC_RELAXED)
#define WG_STORE(p,f,v) __atomic_store_n(&(p)->f,(uint64_t)(v),__ATOMIC_RELAXED)
static void wg_begin(LiftWgSnapshot *p){__atomic_add_fetch(&p->seq,1,__ATOMIC_ACQ_REL);}
static void wg_end(LiftWgSnapshot *p){__atomic_add_fetch(&p->seq,1,__ATOMIC_RELEASE);}
int lift_wg_read(int s,LiftWgSnapshot *o){
 if(s< -1 || s>=48)return 0;LiftWgSnapshot *p=&wg[s+1];
 for(int n=0;n<3;n++){
  uint64_t a=__atomic_load_n(&p->seq,__ATOMIC_ACQUIRE);if(a&1)continue;
  o->rbp=WG_LOAD(p,rbp);o->tid=WG_LOAD(p,tid);o->name=WG_LOAD(p,name);o->phase=WG_LOAD(p,phase);o->since=WG_LOAD(p,since);o->predicate=WG_LOAD(p,predicate);o->active=WG_LOAD(p,active);o->calls=WG_LOAD(p,calls);
  for(int i=0;i<8;i++)o->args[i]=__atomic_load_n(&p->args[i],__ATOMIC_RELAXED);
  if(a==__atomic_load_n(&p->seq,__ATOMIC_ACQUIRE)){o->seq=a;return 1;}
 }return 0;
}
void lift_wg_enter(const char *name,const uint64_t *a,uint64_t ret,LiftWgFrame *f){
 LiftWgSnapshot *p=wg_current();memset(f,0,sizeof *f);if(!p)return;
 f->rbp=WG_LOAD(p,rbp);f->name=WG_LOAD(p,name);f->phase=WG_LOAD(p,phase);f->since=WG_LOAD(p,since);f->predicate=WG_LOAD(p,predicate);f->active=WG_LOAD(p,active);
 for(int i=0;i<8;i++)f->args[i]=__atomic_load_n(&p->args[i],__ATOMIC_RELAXED);
 wg_begin(p);WG_STORE(p,rbp,a[6]);WG_STORE(p,tid,wg_tid_get());WG_STORE(p,name,(uintptr_t)name);WG_STORE(p,phase,1);WG_STORE(p,active,f->active+1);WG_STORE(p,since,lift_wait_clock_ns(0));WG_STORE(p,calls,WG_LOAD(p,calls)+1);WG_STORE(p,predicate,0);
 uint64_t v[8]={a[5],a[4],a[3],a[2],a[10],a[7],a[1],ret};
 for(int i=0;i<8;i++)__atomic_store_n(&p->args[i],v[i],__ATOMIC_RELAXED);wg_end(p);
}
void lift_wg_name(const char *n){LiftWgSnapshot *p=wg_current();if(p){wg_begin(p);WG_STORE(p,name,(uintptr_t)n);wg_end(p);}}
void lift_wg_leave(const LiftWgFrame *f){
 LiftWgSnapshot *p=wg_current();if(!p)return;wg_begin(p);
 WG_STORE(p,active,f->active);WG_STORE(p,phase,f->active?f->phase:0);
 if(f->active){WG_STORE(p,rbp,f->rbp);WG_STORE(p,name,f->name);WG_STORE(p,since,f->since);WG_STORE(p,predicate,f->predicate);for(int i=0;i<8;i++)__atomic_store_n(&p->args[i],f->args[i],__ATOMIC_RELAXED);}
 wg_end(p);
}
void lift_wg_wait(int waiting){LiftWgSnapshot *p=wg_current();if(!p)return;wg_begin(p);WG_STORE(p,tid,wg_tid_get());WG_STORE(p,phase,waiting?2:WG_LOAD(p,active)?1:0);WG_STORE(p,since,lift_wait_clock_ns(0));wg_end(p);}
void lift_wg_predicate(uint64_t v){LiftWgSnapshot *p=wg_current();if(!p)return;wg_begin(p);WG_STORE(p,predicate,v);wg_end(p);}
/* Owner metadata is observational: zero includes the tiny acquire/release
 * publication windows. A busy native lock never causes the dumper to wait. */
static struct { uint64_t address,tid; } wg_owners[256];
static unsigned wg_lock_slot(const void *m){
 uint64_t a=(uintptr_t)m;unsigned h=(unsigned)(a>>4)&255;
 for(unsigned i=0;i<256;i++){
  unsigned k=(h+i)&255;uint64_t key=__atomic_load_n(&wg_owners[k].address,__ATOMIC_RELAXED);
  if(key==a)return k;
  if(!key && __atomic_compare_exchange_n(&wg_owners[k].address,&key,a,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED))return k;
 }return 256;
}
void lift_wg_lock(const void *m,int held){unsigned k=wg_lock_slot(m);if(k<256)__atomic_store_n(&wg_owners[k].tid,held?wg_tid_get():0,__ATOMIC_RELAXED);}
uint64_t lift_wg_owner(const void *m){unsigned k=wg_lock_slot(m);return k<256?__atomic_load_n(&wg_owners[k].tid,__ATOMIC_RELAXED):0;}
void lift_wg_flip(uint64_t f,int index,int complete){
 uint64_t now=lift_wait_clock_ns(0);if(complete){__atomic_store_n(&wg_flips,f,__ATOMIC_RELAXED);__atomic_store_n(&wg_last_flip,now,__ATOMIC_RELEASE);}else __atomic_store_n(&wg_submits,f,__ATOMIC_RELAXED);
 dprintf(STDOUT_FILENO,"WG_FLIP phase=%s mono_ns=%llu elapsed_s=%.6f flip=%llu index=%d slot=%d\n",complete?"complete":"submit",(unsigned long long)now,(double)(now-wg_start_ns)/1e9,(unsigned long long)f,index,me1_current_slot());
}
void me1_wg_dump_threads(void) __attribute__((weak));
void me1_wg_dump_hle(void) __attribute__((weak));
/* Limits are configurable; defaults keep budget 210 s and stall 30 s. Out-of-range or
 * malformed values abort instead of silently falling back to a default. */
static unsigned wg_limit(const char *name,unsigned def,unsigned lo,unsigned hi){
 const char *e=getenv(name);if(!e||!*e)return def;char *end=NULL;unsigned long n=strtoul(e,&end,10);
 if(*end||n<lo||n>hi){dprintf(2,"WG_LIMIT_INVALID %s=%s range=%u..%u\n",name,e,lo,hi);abort();}
 return (unsigned)n;
}
static unsigned wg_budget(void){return wg_limit("ME1_WAIT_GRAPH_SECONDS",210,1,1200);}
static unsigned wg_stall(void){return wg_limit("ME1_WAIT_GRAPH_STALL_SECONDS",30,1,1200);}
static void *wg_monitor(void *unused){
 (void)unused;uint64_t last_report=0;unsigned seconds=wg_budget();uint64_t stall_ns=(uint64_t)wg_stall()*1000000000ull;
 for(;;){
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
  if(lift_partial_stopped())lift_partial_park();
#endif
  struct timespec nap={0,100000000};nanosleep(&nap,NULL);uint64_t now=lift_wait_clock_ns(0),last=__atomic_load_n(&wg_last_flip,__ATOMIC_ACQUIRE),flips=__atomic_load_n(&wg_flips,__ATOMIC_RELAXED);
  if(now-last_report>=1000000000ull){uint64_t calls=0;for(int s=-1;s<48;s++){LiftWgSnapshot x;if(lift_wg_read(s,&x))calls+=x.calls;}dprintf(STDOUT_FILENO,"WG_PROGRESS elapsed_s=%.3f flips=%llu hle_calls=%llu\n",(double)(now-wg_start_ns)/1e9,(unsigned long long)flips,(unsigned long long)calls);last_report=now;}
  if((last && now-last>=stall_ns) || now-wg_start_ns>=(uint64_t)seconds*1000000000ull){
   dprintf(STDOUT_FILENO,"WG_BEGIN reason=%s elapsed_s=%.6f flips=%llu submits=%llu since_flip_s=%.6f snapshot=per-domain-not-global\n",last && now-last>=stall_ns?(stall_ns==30000000000ull?"FLIP_STALL_30S":"FLIP_STALL"):"BUDGET",(double)(now-wg_start_ns)/1e9,(unsigned long long)flips,(unsigned long long)__atomic_load_n(&wg_submits,__ATOMIC_RELAXED),last?(double)(now-last)/1e9:-1.0);
   for(int s=-1;s<48;s++){LiftWgSnapshot x;if(!lift_wg_read(s,&x)){dprintf(1,"WG_THREAD slot=%d snapshot=busy\n",s);continue;}if(!x.tid)continue;dprintf(1,"WG_THREAD slot=%d tid=%llu phase=%s active=%llu hle=%s calls=%llu since_s=%.6f rdi=0x%llx rsi=0x%llx rdx=0x%llx rcx=0x%llx r8=0x%llx rsp=0x%llx rbx=0x%llx ret=0x%llx predicate=%llu\n",s,(unsigned long long)x.tid,x.phase==2?"COND_WAIT_CALL":x.phase==1?"HLE":"GUEST_OR_BETWEEN_HLE",(unsigned long long)x.active,x.name?(const char*)(uintptr_t)x.name:"none",(unsigned long long)x.calls,(now>=x.since?(double)(now-x.since)/1e9:0.0),(unsigned long long)x.args[0],(unsigned long long)x.args[1],(unsigned long long)x.args[2],(unsigned long long)x.args[3],(unsigned long long)x.args[4],(unsigned long long)x.args[5],(unsigned long long)x.args[6],(unsigned long long)x.args[7],(unsigned long long)x.predicate);}
   if(me1_wg_dump_threads)me1_wg_dump_threads();if(me1_wg_dump_hle)me1_wg_dump_hle();dprintf(1,"WG_END\n");
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
   lift_partial_park();
#endif
   _exit(124);
  }
 }
}
void lift_wg_start(void){
 if(__atomic_exchange_n(&wg_started,1,__ATOMIC_RELAXED))return;
 wg_start_ns=lift_wait_clock_ns(0);dprintf(1,"WG_START mono_ns=%llu budget_s=%u stall_s=%u\n",(unsigned long long)wg_start_ns,wg_budget(),wg_stall());pthread_t t;if(pthread_create(&t,NULL,wg_monitor,NULL))abort();pthread_detach(t);
}
#endif
