/* SPDX-License-Identifier: MIT */
#include "lift_async_present.h"
#include <pthread.h>
#include <stdlib.h>
#include <errno.h>
#include <stdio.h>
#ifndef LIFT_EXPERIMENT_ASYNC_PRESENT
#define LIFT_EXPERIMENT_ASYNC_PRESENT 1
#endif
#ifndef LIFT_PRESENT_TRACE
#define LIFT_PRESENT_TRACE 0
#endif
#if LIFT_PRESENT_TRACE
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#endif
extern void lift_render_flip_at(int32_t,int64_t,uint64_t);
/* T4098: generation-aware flip entry; weak so older host stubs keep linking. */
extern void lift_render_flip_at_gen(int32_t,int64_t,uint64_t,uint64_t) __attribute__((weak));
#include "lift_overlap.inc"
#include "lift_main_waits.h"
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
#include "lift_videocore_invalidate.h"
#endif
#if defined(LIFT_DIAG_OVERLAP) && LIFT_DIAG_OVERLAP
#include "lift_main_waits.inc"
#endif
#if LIFT_DIAG_MEMCPY_HIST && defined(__SWITCH__)
#include <switch.h>

static uint32_t memcpy_present_handle;
uint32_t lift_memcpy_present_handle(void) {
 return __atomic_load_n(&memcpy_present_handle, __ATOMIC_ACQUIRE);
}
#endif
#define LIFT_ASYNC_QUEUE_CAP 16u
typedef struct {
 LiftAsyncPresent value;
 LiftAsyncComplete cp_done;
 LiftAsyncComplete finish;
 uint64_t overlap;
 uint64_t wait_generation;   /* T4098: publication watermark fixed at admission */
} LiftAsyncSlot;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv=PTHREAD_COND_INITIALIZER;
static pthread_t worker;
static int created,active,stopping,failed,joining,joined;
static uint64_t present_admitted;
uint64_t lift_async_present_admitted(void){return __atomic_load_n(&present_admitted,__ATOMIC_RELAXED);}
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
static uint64_t g_c2_active_wait_gen = UINT64_MAX;
uint64_t lift_c2_active_wait_generation(void){return __atomic_load_n(&g_c2_active_wait_gen,__ATOMIC_ACQUIRE);}
static pthread_t c2_diag_wd;
static int c2_diag_wd_created, c2_diag_wd_stop;
extern uint64_t lift_render_flips(void) __attribute__((weak));
extern void lift_session_log_line(const char *line) __attribute__((weak));
extern uint32_t lift_c2_get_t21_wait(void) __attribute__((weak));
extern void lift_c2_vo_diag_snapshot(int32_t *inflight, uint32_t *mask, int32_t *buf_count, uint64_t *labels_out, int max_labels) __attribute__((weak));
extern void lift_c2_backend_diag_snapshot(uint32_t *w_phase, uint64_t *w_tseq, uint32_t *in_task, uint32_t *task_phase) __attribute__((weak));
extern void lift_c2_cp_diag_snapshot(uint64_t *req, uint64_t *comp, uint32_t *nsub, uint32_t *ncmd, uint32_t *last_op, uint64_t *wrm_addr, uint32_t *wrm_cur, uint32_t *wrm_ref) __attribute__((weak));
static uint64_t c2_diag_now_ns(void) {
 struct timespec ts;
 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static void *c2_diag_wd_run(void *unused) {
 (void)unused;
 uint64_t last_flips = lift_render_flips ? lift_render_flips() : 0;
 uint64_t last_progress_ns = c2_diag_now_ns();
 uint64_t next_diag_ns = 0;
 int diag_count = 0;
 while (!__atomic_load_n(&c2_diag_wd_stop, __ATOMIC_ACQUIRE) && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) {
#ifdef __SWITCH__
  svcSleepThread(500000000ll);
#else
  struct timespec ts = {0, 500000000};
  nanosleep(&ts, NULL);
#endif
  if (__atomic_load_n(&c2_diag_wd_stop, __ATOMIC_ACQUIRE) || __atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) break;
  const uint64_t flips = lift_render_flips ? lift_render_flips() : 0;
  const uint64_t now_ns = c2_diag_now_ns();
  if (flips != last_flips) {
   last_flips = flips;
   last_progress_ns = now_ns;
   diag_count = 0;
   next_diag_ns = 0;
   continue;
  }
  const uint64_t wgen = __atomic_load_n(&g_c2_active_wait_gen, __ATOMIC_ACQUIRE);
  if (wgen != UINT64_MAX && diag_count < 4 && now_ns >= last_progress_ns) {
   const uint64_t stall_ns = now_ns - last_progress_ns;
   if ((diag_count == 0 && stall_ns >= 5000000000ull) || (diag_count > 0 && now_ns >= next_diag_ns)) {
    const uint32_t t21_w = lift_c2_get_t21_wait ? lift_c2_get_t21_wait() : 99u;
    const char *t21_s = (t21_w == 0u) ? "none" :
                        (t21_w == 1u) ? "vo_flip_inflight" :
                        (t21_w == 2u) ? "vo_flip_tick" :
                        (t21_w == 3u) ? "equeue" :
                        (t21_w == 4u) ? "slice" :
                        (t21_w == 5u) ? "submit" : "other";
    uint32_t w_phase = 0, in_task = 0, task_phase = 0;
    uint64_t w_tseq = 0;
    if (lift_c2_backend_diag_snapshot) lift_c2_backend_diag_snapshot(&w_phase, &w_tseq, &in_task, &task_phase);
    uint64_t cp_req = 0, cp_comp = 0, wrm_addr = 0;
    uint32_t nsub = 0, ncmd = 0, last_op = 0, wrm_cur = 0, wrm_ref = 0;
    if (lift_c2_cp_diag_snapshot) lift_c2_cp_diag_snapshot(&cp_req, &cp_comp, &nsub, &ncmd, &last_op, &wrm_addr, &wrm_cur, &wrm_ref);
    int32_t vo_inf = 0, vo_bc = 0;
    uint32_t vo_mask = 0;
    uint64_t labels[16] = {0};
    if (lift_c2_vo_diag_snapshot) lift_c2_vo_diag_snapshot(&vo_inf, &vo_mask, &vo_bc, labels, 16);
    char lbl_str[128];
    int lp = 0;
    int show_bc = vo_bc > 0 ? (vo_bc < 16 ? vo_bc : 16) : 3;
    for (int li = 0; li < show_bc && lp < (int)sizeof(lbl_str) - 16; li++) {
     lp += snprintf(lbl_str + lp, sizeof(lbl_str) - (size_t)lp, "%s%llu", li ? ":" : "", (unsigned long long)labels[li]);
    }
    if (lp == 0) snprintf(lbl_str, sizeof(lbl_str), "none");
    char wrm_str[96];
    if (last_op == 0x3Cu) {
     snprintf(wrm_str, sizeof(wrm_str), " wrm_addr=0x%llx wrm_cur=0x%x wrm_ref=0x%x",
              (unsigned long long)wrm_addr, wrm_cur, wrm_ref);
    } else {
     wrm_str[0] = '\0';
    }
    char diag_line[512];
    snprintf(diag_line, sizeof(diag_line),
             "[C2_HANG_DIAG] n=%d stall_ms=%llu wait_gen=%llu t21=%s worker_phase=%u worker_tseq=%llu cp_req=%llu cp_comp=%llu num_submits=%u num_commands=%u in_c2_task=%u c2_task_phase=%u last_pkt=0x%x%s labels=%s async_inflight=%d async_mask=0x%x",
             diag_count + 1,
             (unsigned long long)(stall_ns / 1000000ull),
             (unsigned long long)wgen,
             t21_s, w_phase, (unsigned long long)w_tseq,
             (unsigned long long)cp_req, (unsigned long long)cp_comp,
             nsub, ncmd, in_task, task_phase, last_op, wrm_str,
             lbl_str, vo_inf, vo_mask);
    if (lift_session_log_line) lift_session_log_line(diag_line);
    diag_count++;
    next_diag_ns = now_ns + 5000000000ull;
   }
  }
 }
 return NULL;
}
#endif
static LiftAsyncSlot queue[LIFT_ASYNC_QUEUE_CAP];
static unsigned q_head,q_tail,q_count;
static _Thread_local int servicing,servicing_cp_done,result;
static _Thread_local LiftAsyncPresent active_value;
static _Thread_local LiftAsyncComplete active_cp_done;
int lift_async_present_enabled(void){return LIFT_EXPERIMENT_ASYNC_PRESENT;}
#if LIFT_PRESENT_TRACE
static int32_t request_slot;
/* Submitter slot of the request being served, readable from the coordinator thread. */
int lift_async_present_slot(void){return __atomic_load_n(&request_slot,__ATOMIC_RELAXED);}
/* T4097: liveness watchdog. Writes the async-present state every ~500 ms from a
 * thread of its own so a run whose CP or driver stopped still proves whether the
 * process is alive. It only reads atomics and never takes the queue/VO locks or
 * calls into the GPU, so a hard block elsewhere cannot silence it. */
static uint64_t trace_completed,trace_wait_gen=UINT64_MAX;
static unsigned trace_queued,trace_active;
static pthread_t watchdog;
static int watchdog_created,watchdog_stop;
extern void lift_terminal_values(const char*,uint64_t,uint64_t,uint64_t,uint64_t) __attribute__((weak));
extern void lift_videoout_present_trace(uint64_t*,uint64_t*,uint64_t*,uint64_t*) __attribute__((weak));
extern uint64_t lift_vc_presentation_generation(void) __attribute__((weak));
extern void lift_vc_present_trace_state(uint32_t*,uint64_t*,uint64_t*) __attribute__((weak));
extern int lift_session_path(char*,size_t,const char*) __attribute__((weak));
uint64_t lift_async_present_wait_generation(void){return __atomic_load_n(&trace_wait_gen,__ATOMIC_RELAXED);}
static void watchdog_sleep(void){
#ifdef __SWITCH__
 svcSleepThread(500000000ll);
#else
 struct timespec ts={0,500000000};nanosleep(&ts,NULL);
#endif
}
static int watchdog_open_raw(void){
 char path[512];
 if(lift_session_path && lift_session_path(path,sizeof path,"present-watchdog.log")){
  int fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0644);
  if(fd>=0)return fd;
 }
 return open("/me1/present-watchdog.log",O_WRONLY|O_CREAT|O_APPEND,0644);
}
static void watchdog_write_raw(int *fd_p,uint64_t admitted,uint64_t completed,unsigned queued,unsigned active_now,uint64_t flips,uint64_t pending,uint64_t inflight,uint64_t mask,uint64_t wait_gen,uint64_t vc_gen,uint32_t vc_phase,uint64_t vc_ticket,uint64_t vc_cp_gen){
 if(*fd_p<0)*fd_p=watchdog_open_raw();
 if(*fd_p<0)return;
 char line[320];
 int n=snprintf(line,sizeof line,"present_watchdog admitted=%llu completed=%llu queued=%u active=%u flips=%llu pending=%llu inflight=%llu mask=0x%llx wait_gen=%llu vc_gen=%llu vc_phase=%u vc_ticket=%llu vc_cp_gen=%llu\n",(unsigned long long)admitted,(unsigned long long)completed,queued,active_now,(unsigned long long)flips,(unsigned long long)pending,(unsigned long long)inflight,(unsigned long long)mask,(unsigned long long)wait_gen,(unsigned long long)vc_gen,vc_phase,(unsigned long long)vc_ticket,(unsigned long long)vc_cp_gen);
 if(n<=0)return;
 size_t len=(size_t)n;
 if(len>=sizeof line)len=sizeof line-1u;
 size_t off=0;
 while(off<len){
  ssize_t w=write(*fd_p,line+off,len-off);
  if(w<0){if(errno==EINTR)continue;break;}
  if(w==0)break;
  off+=(size_t)w;
 }
}
static void *watchdog_run(void *unused){
 (void)unused;
 int raw_fd=-1;
 while(!__atomic_load_n(&watchdog_stop,__ATOMIC_ACQUIRE)){
  uint64_t flips=0,pending=0,inflight=0,mask=0;
  if(lift_videoout_present_trace)lift_videoout_present_trace(&flips,&pending,&inflight,&mask);
  const uint64_t admitted=__atomic_load_n(&present_admitted,__ATOMIC_RELAXED);
  const uint64_t completed=__atomic_load_n(&trace_completed,__ATOMIC_RELAXED);
  const unsigned queued=__atomic_load_n(&trace_queued,__ATOMIC_RELAXED);
  const unsigned active_now=__atomic_load_n(&trace_active,__ATOMIC_RELAXED);
  const uint64_t wait_gen=__atomic_load_n(&trace_wait_gen,__ATOMIC_RELAXED);
  const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
  uint32_t vc_phase=0;uint64_t vc_ticket=0,vc_cp_gen=vc_gen;
  if(lift_vc_present_trace_state)lift_vc_present_trace_state(&vc_phase,&vc_ticket,&vc_cp_gen);
  watchdog_write_raw(&raw_fd,admitted,completed,queued,active_now,flips,pending,inflight,mask,wait_gen,vc_gen,vc_phase,vc_ticket,vc_cp_gen);
  if(lift_terminal_values){
   lift_terminal_values("present_watchdog",admitted,completed,queued,active_now);
   lift_terminal_values("present_watchdog_vo",flips,pending,inflight,mask);
  }
  watchdog_sleep();
 }
 return NULL;
}
static void watchdog_start(void){
 if(watchdog_created)return;
 if(pthread_create(&watchdog,NULL,watchdog_run,NULL)==0)watchdog_created=1;
}
static void watchdog_finish(void){
 if(!watchdog_created || __atomic_exchange_n(&watchdog_stop,1,__ATOMIC_ACQ_REL))return;
 pthread_join(watchdog,NULL);
}
#endif
void lift_async_present_handoff(void){
 if(!LIFT_EXPERIMENT_ASYNC_PRESENT || !servicing)return;
 lift_overlap_event(OV_HANDOFF,0);
}
void lift_async_present_complete_flip(void){
 if(!LIFT_EXPERIMENT_ASYNC_PRESENT || !servicing || servicing_cp_done)return;
 servicing_cp_done=1;
 if(active_cp_done)active_cp_done(&active_value,0);
 lift_overlap_event(OV_COMPLETE,0);
}
void lift_async_present_result(int rc){if(servicing && rc)result=rc;}
static void *run(void *unused){
 (void)unused;
#if LIFT_DIAG_MEMCPY_HIST && defined(__SWITCH__)
 __atomic_store_n(&memcpy_present_handle, threadGetSelf()->handle, __ATOMIC_RELEASE);
#endif
 pthread_mutex_lock(&mutex);
 for(;;){
  while(q_count==0 && !stopping)pthread_cond_wait(&cv,&mutex);
  if(q_count==0 && stopping)break;
  const LiftAsyncSlot slot=queue[q_head];
  q_head=(q_head+1u)%LIFT_ASYNC_QUEUE_CAP;
  q_count--;
  active=1;
#if LIFT_PRESENT_TRACE
  __atomic_store_n(&trace_queued,q_count,__ATOMIC_RELAXED);
  __atomic_store_n(&trace_active,1u,__ATOMIC_RELAXED);
#endif
  pthread_mutex_unlock(&mutex);
  lift_overlap_bind(slot.overlap);
  servicing=1;servicing_cp_done=0;result=0;
  active_value=slot.value;active_cp_done=slot.cp_done;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
  __atomic_store_n(&g_c2_active_wait_gen,slot.wait_generation,__ATOMIC_RELEASE);
#endif
#if LIFT_PRESENT_TRACE
 __atomic_store_n(&request_slot,slot.value.slot,__ATOMIC_RELAXED);
 __atomic_store_n(&trace_wait_gen,slot.wait_generation,__ATOMIC_RELEASE);
 if(lift_terminal_values){
  const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
  lift_terminal_values("present_vc_at_enter",(uint64_t)slot.value.slot,(uint64_t)(int64_t)slot.value.index,slot.wait_generation,vc_gen);
 }
#endif
  if(lift_render_flip_at_gen)
   lift_render_flip_at_gen(slot.value.index,slot.value.arg,slot.value.address,slot.wait_generation);
  else
   lift_render_flip_at(slot.value.index,slot.value.arg,slot.value.address);
#if LIFT_PRESENT_TRACE
  if(lift_terminal_values){
   const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
   lift_terminal_values("present_vc_at_leave",(uint64_t)slot.value.slot,(uint64_t)(int64_t)slot.value.index,slot.wait_generation,vc_gen);
  }
#endif
  const int rc=result;
  /* Failure/blank paths can finish without entering the backend present hook. */
  lift_async_present_handoff();
  if(!servicing_cp_done){
   servicing_cp_done=1;
   if(slot.cp_done)slot.cp_done(&slot.value,rc);
   lift_overlap_event(OV_COMPLETE,(uint64_t)(int64_t)rc);
  }
  if(slot.finish)slot.finish(&slot.value,rc);
  servicing=0;active_cp_done=NULL;
  pthread_mutex_lock(&mutex);if(rc){failed=rc;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
  {
   extern void lift_session_log_line(const char *line) __attribute__((weak));
   char line[160];
   snprintf(line, sizeof(line), "C2_PRESENT_FAIL where=async_worker index=%d rc=%d", (int)slot.value.index, rc);
   fprintf(stderr, "%s\n", line);
   if (lift_session_log_line) lift_session_log_line(line);
  }
#endif
  }active=0;
#if LIFT_PRESENT_TRACE
  __atomic_add_fetch(&trace_completed,1,__ATOMIC_RELAXED);
  __atomic_store_n(&trace_active,0u,__ATOMIC_RELAXED);
#endif
  pthread_cond_broadcast(&cv);
 }
#if LIFT_DIAG_MEMCPY_HIST && defined(__SWITCH__)
 __atomic_store_n(&memcpy_present_handle, 0, __ATOMIC_RELEASE);
#endif
 pthread_mutex_unlock(&mutex);return NULL;
}
static int submit_ex_impl(const LiftAsyncPresent *value,uint64_t wait_generation,LiftAsyncComplete cp_done,LiftAsyncComplete finish){
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 extern void lift_session_log_line(const char *line) __attribute__((weak));
#define C2_ASYNC_LOG_FAIL(where, err) do { char _l[160]; snprintf(_l, sizeof(_l), "C2_PRESENT_FAIL where=%s err=%d", (where), (int)(err)); fprintf(stderr, "%s\n", _l); if (lift_session_log_line) lift_session_log_line(_l); } while (0)
#else
#define C2_ASYNC_LOG_FAIL(where, err) ((void)0)
#endif
 if(!LIFT_EXPERIMENT_ASYNC_PRESENT){C2_ASYNC_LOG_FAIL("submit_not_enabled",-ENOTSUP);return -ENOTSUP;}
 if(!value || !cp_done){C2_ASYNC_LOG_FAIL("submit_einval",-EINVAL);return -EINVAL;}
 /* CP must never wait for a coordinator that waits for CP. No sync retry after publish. */
 if(servicing || lift_vc_is_cp_thread()){C2_ASYNC_LOG_FAIL("submit_edeadlk",-EDEADLK);return -EDEADLK;}
 pthread_mutex_lock(&mutex);
 if(q_count==LIFT_ASYNC_QUEUE_CAP && !stopping && !failed){
  LiftMainWaitsScope mw={0};lift_main_waits_enter(&mw,LIFT_MW_VO);
  while(q_count==LIFT_ASYNC_QUEUE_CAP && !stopping && !failed)pthread_cond_wait(&cv,&mutex);
  lift_main_waits_leave(&mw);
 }
 if(stopping || failed){int rc=failed?failed:-ECANCELED;pthread_mutex_unlock(&mutex);C2_ASYNC_LOG_FAIL("submit_stopping_or_failed",rc);return rc;}
 if(!created){int rc=pthread_create(&worker,NULL,run,NULL);if(rc){pthread_mutex_unlock(&mutex);C2_ASYNC_LOG_FAIL("submit_pthread_create",-rc);return -rc;}created=1;}
 queue[q_tail].value=*value;
 queue[q_tail].cp_done=cp_done;
 queue[q_tail].finish=finish;
 queue[q_tail].overlap=lift_overlap_id();
 queue[q_tail].wait_generation=wait_generation;
 q_tail=(q_tail+1u)%LIFT_ASYNC_QUEUE_CAP;
 q_count++;
#if OVERLAP_TRACE
 extern void lift_overlap_trace_admit(void);
 lift_overlap_trace_admit();
#endif
 __atomic_add_fetch(&present_admitted,1,__ATOMIC_RELAXED);
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 __atomic_store_n(&g_c2_active_wait_gen,wait_generation,__ATOMIC_RELEASE);
 if(wait_generation!=UINT64_MAX && !c2_diag_wd_created){
  if(pthread_create(&c2_diag_wd,NULL,c2_diag_wd_run,NULL)==0)c2_diag_wd_created=1;
 }
#endif
#if LIFT_PRESENT_TRACE
 __atomic_store_n(&trace_queued,q_count,__ATOMIC_RELAXED);
 watchdog_start();
#endif
 pthread_cond_broadcast(&cv);
 pthread_mutex_unlock(&mutex);
#if LIFT_PRESENT_TRACE
 if(lift_terminal_values){
  const uint64_t vc_gen=lift_vc_presentation_generation?lift_vc_presentation_generation():UINT64_MAX;
  lift_terminal_values("present_async_admit",(uint64_t)value->slot,(uint64_t)(int64_t)value->index,wait_generation,vc_gen);
 }
#endif
 return 0;
}
int lift_async_present_submit_ex(const LiftAsyncPresent *value,LiftAsyncComplete cp_done,LiftAsyncComplete finish){
 return submit_ex_impl(value,UINT64_MAX,cp_done,finish);
}
int lift_async_present_submit_ex_gen(const LiftAsyncPresent *value,uint64_t wait_generation,LiftAsyncComplete cp_done,LiftAsyncComplete finish){
 return submit_ex_impl(value,wait_generation,cp_done,finish);
}
int lift_async_present_submit(const LiftAsyncPresent *value,LiftAsyncComplete done){
 return submit_ex_impl(value,UINT64_MAX,done,NULL);
}
void lift_async_present_drain(void){
 if(!LIFT_EXPERIMENT_ASYNC_PRESENT)return;
 if(servicing || lift_vc_is_cp_thread()){fprintf(stderr,"T3609 invalid coordinator drain from CP/service\n");abort();}
 int waited=0;LiftMainWaitsScope mw={0};
 if(pthread_mutex_trylock(&mutex)!=0){waited=1;lift_overlap_dependency(OV_DRAIN_BEGIN);lift_main_waits_enter(&mw,LIFT_MW_VO);pthread_mutex_lock(&mutex);}
 if(q_count>0 || active){if(!waited){waited=1;lift_overlap_dependency(OV_DRAIN_BEGIN);lift_main_waits_enter(&mw,LIFT_MW_VO);}while(q_count>0 || active)pthread_cond_wait(&cv,&mutex);}
 pthread_mutex_unlock(&mutex);
 if(waited){lift_main_waits_leave(&mw);lift_overlap_event(OV_DRAIN_END,0);}
}
extern int lift_vc_drain_cp(void) __attribute__((weak));
void lift_async_present_drain_all(void){
 /* Drain async present worker first, then wait on any queued CP submits/idle. */
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
 lift_vc_invalidate_tls_flush_safe();
#endif
 if(LIFT_EXPERIMENT_ASYNC_PRESENT)lift_async_present_drain();
 if(lift_vc_drain_cp)lift_vc_drain_cp();
}
void lift_async_present_request_stop(void){__atomic_store_n(&stopping,1,__ATOMIC_RELEASE);}
int lift_async_present_can_close(void){return !(servicing || (LIFT_EXPERIMENT_ASYNC_PRESENT && lift_vc_is_cp_thread()));}
void lift_async_present_close(void){
 if(servicing || (LIFT_EXPERIMENT_ASYNC_PRESENT && lift_vc_is_cp_thread())){fprintf(stderr,"T3609 invalid coordinator close from CP/service\n");abort();}
 pthread_mutex_lock(&mutex);
 if(joining){while(!joined)pthread_cond_wait(&cv,&mutex);pthread_mutex_unlock(&mutex);return;}
 joining=1;stopping=1;pthread_cond_broadcast(&cv);int join=created;pthread_mutex_unlock(&mutex);
 if(join)pthread_join(worker,NULL);
#if LIFT_PRESENT_TRACE
 watchdog_finish();
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
 if(c2_diag_wd_created && !__atomic_exchange_n(&c2_diag_wd_stop,1,__ATOMIC_ACQ_REL)){
  pthread_join(c2_diag_wd,NULL);
 }
#endif
 pthread_mutex_lock(&mutex);joined=1;pthread_cond_broadcast(&cv);pthread_mutex_unlock(&mutex);
}
