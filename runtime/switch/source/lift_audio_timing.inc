/* SPDX-License-Identifier: GPL-2.0-or-later
 * Producers use fixed TLS, atomics and one try-gate: no I/O/formatting/allocation.
 * Reader emits at most once/5s. History retains 4 empty events, 2 Push body
 * maxima and 2 other maxima per class bucket. Repeated seq IDs are deduplicated. */
#include "lift_audio_timing.h"
#define AT_EVENT_CAP 8u
#define AT_PERIOD_NS 5000000000ull
#define AT_EXCEPTION_NS 21333333ull
#define AT_OUTSIDE_NS 40000000ull
typedef struct {
 uint64_t calls,origin0,outside,dispatch,lock,body,native,full,mutex;
 uint64_t io_ns,io_calls,io_max,outside_cpu,body_cpu,outside_wait,body_wait,outside_valid,body_valid,thread_generation,generation_changes;
 uint64_t outside_max,dispatch_max,lock_max,body_max,native_max,full_max,mutex_max;
 uint64_t tag,guest,seq;
} AudioTimingTotals;
static AudioTimingTotals at_totals[4][3];
static struct { uint64_t full,mutex,full_ns,mutex_ns,native_ns,native_calls; } at_native[AUDIO_DIAG_PORTS];
static uint64_t at_tags,at_sequence,at_events_total,at_dropped,at_contention;
static _Thread_local uint64_t at_tag;
static _Thread_local struct { uint64_t end,generation,thread_generation,cpu,wait; int rc; } at_last[49][4];
static _Thread_local LiftAudioTiming *at_current[49];
static LiftAudioTiming at_events[AT_EVENT_CAP];
static unsigned at_busy;
static uint64_t at_class_bucket[3],at_class_count[3];
static uint64_t at_scores[AT_EVENT_CAP];
extern int lift_audio_thread_sample(uint64_t *,uint64_t *,uint64_t *) __attribute__((weak));
static int at_sample(uint64_t *cpu,uint64_t *generation,uint64_t *wait) {
 *cpu=*generation=*wait=0;
 return lift_audio_thread_sample?lift_audio_thread_sample(cpu,generation,wait):-1;
}
extern int me1_current_slot(void) __attribute__((weak));
static unsigned at_key(void) {int g=me1_current_slot?me1_current_slot():-1;return g>=-1 && g<48?(unsigned)(g+1):0;}
static int at_enter(void) {unsigned e=0;return __atomic_compare_exchange_n(&at_busy,&e,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);}
static void at_leave(void) {__atomic_store_n(&at_busy,0,__ATOMIC_RELEASE);}
unsigned lift_audio_timing_op(const char *n) {
 if(!n)return 0;
 return !strcmp(n,"sceAudio3dBedWrite")?1:!strcmp(n,"sceAudio3dPortAdvance")?2:!strcmp(n,"sceAudio3dPortPush")?3:0;
}
static void at_begin(LiftAudioTiming *t,unsigned p,unsigned op,uint64_t site,unsigned bridged) {
 memset(t,0,sizeof *t);t->port=p;t->op=op;t->site=site;t->bridged=bridged;t->native_slot=-1;
 if(p>=4 || !op || op>3)return;
 t->cpu_start_rc=t->cpu_locked_rc=t->cpu_end_rc=-1;
 t->start=lift_audio_cadence_ns();
 t->cpu_start_rc=at_sample(&t->cpu_start,&t->thread_generation,&t->wait_start);if(!at_tag)at_tag=ADD(&at_tags,1);t->tag=at_tag;
 unsigned k=at_key();t->guest_slot=(int)k-1;t->generation=LOAD(&at_generation[p]);
 if(at_last[k][p].generation==t->generation && at_last[k][p].end && t->start>=at_last[k][p].end)
  {t->outside=t->start-at_last[k][p].end;
   if(!t->cpu_start_rc && !at_last[k][p].rc && t->thread_generation==at_last[k][p].thread_generation &&
      t->cpu_start>=at_last[k][p].cpu && t->wait_start>=at_last[k][p].wait){
    t->outside_cpu_valid=1;t->cpu_outside=t->cpu_start-at_last[k][p].cpu;t->wait_outside=t->wait_start-at_last[k][p].wait;
   }
  }
 t->seq=ADD(&at_sequence,1);t->previous=at_current[k];at_current[k]=t;
}
void lift_audio_timing_dispatch_begin(LiftAudioTiming *t,unsigned p,unsigned op,uint64_t site) {at_begin(t,p,op,site,1);}
LiftAudioTiming *lift_audio_timing_hle_begin(LiftAudioTiming *f,unsigned p,unsigned op) {
 LiftAudioTiming *t=at_current[at_key()];
 if(!t || !t->bridged || t->port!=p || t->op!=op || t->entry){at_begin(f,p,op,0,0);t=f;}
 if(p<4 && op && op<=3){t->entry=lift_audio_cadence_ns();t->phase=1;}
 return t;
}
void lift_audio_timing_locked(LiftAudioTiming *t) {if(t->port<4 && t->op && t->op<=3){t->locked=lift_audio_cadence_ns();
 uint64_t generation;t->cpu_locked_rc=at_sample(&t->cpu_locked,&generation,&t->wait_locked);
 if(generation!=t->thread_generation)t->cpu_locked_rc=-3;
 t->phase=2;}}
static void at_event(const LiftAudioTiming *t,uint64_t now) {
 if(!at_enter()){ADD(&at_contention,1);return;}
 unsigned cls=!t->op?0:t->op==3?1:2;
 unsigned base=cls==0?0:cls==1?4:6,cap=cls==0?4:2;
 uint64_t bucket=now/AT_PERIOD_NS;
 if(at_class_bucket[cls]!=bucket){at_class_bucket[cls]=bucket;at_class_count[cls]=0;
  for(unsigned i=base;i<base+cap;i++){at_events[i].seq=0;at_scores[i]=0;}}
 uint64_t score=t->end>=t->locked?t->end-t->locked:0;
 if(cls==2){if(t->outside>score)score=t->outside;
  if(t->entry>=t->start && t->entry-t->start>score)score=t->entry-t->start;
  if(t->locked>=t->entry && t->locked-t->entry>score)score=t->locked-t->entry;}
 unsigned index=base;
 if(cls==0)index+=at_class_count[cls]%cap;
 else {
  for(unsigned i=base;i<base+cap;i++)if(!at_events[i].seq){index=i;break;}
  if(at_events[index].seq){
   for(unsigned i=base+1;i<base+cap;i++)if(at_scores[i]<at_scores[index])index=i;
   if(score<=at_scores[index]){ADD(&at_dropped,1);at_leave();return;}
  }
 }
 if(at_events[index].seq)ADD(&at_dropped,1);
 at_scores[index]=score;at_events[index]=*t;at_events[index].previous=0;
 ++at_class_count[cls];ADD(&at_events_total,1);at_leave();
}
static void at_record(LiftAudioTiming *t) {
 if(t->port>=4 || !t->op || t->op>3)return;
 uint64_t now=lift_audio_cadence_ns();unsigned k=(unsigned)(t->guest_slot+1);
 uint64_t cpu,thread_generation,wait;int rc=at_sample(&cpu,&thread_generation,&wait);
 at_last[k][t->port].cpu=cpu;at_last[k][t->port].thread_generation=thread_generation;
 at_last[k][t->port].wait=wait;at_last[k][t->port].rc=rc;
 at_last[k][t->port].end=now;at_last[k][t->port].generation=t->generation;at_current[k]=t->previous;
 if(t->phase!=3 || t->entry<t->start || t->locked<t->entry || t->end<t->locked)return;
 uint64_t dispatch=t->entry-t->start,lock=t->locked-t->entry,body=t->end-t->locked;
 AudioTimingTotals *a=&at_totals[t->port][t->op-1];ADD(&a->calls,1);if(!t->bridged)ADD(&a->origin0,1);
 #define AT_ADD(n,v) do {ADD(&a->n,(v));cadence_max(&a->n##_max,(v));} while(0)
 AT_ADD(outside,t->outside);AT_ADD(dispatch,dispatch);AT_ADD(lock,lock);AT_ADD(body,body);
 AT_ADD(native,t->native_ns);AT_ADD(full,t->full_ns);AT_ADD(mutex,t->mutex_ns);
 #undef AT_ADD
 ADD(&a->io_ns,t->io_lock_ns);ADD(&a->io_calls,t->io_lock_calls);cadence_max(&a->io_max,t->io_lock_ns);
 if(t->outside_cpu_valid){ADD(&a->outside_valid,1);ADD(&a->outside_cpu,t->cpu_outside);ADD(&a->outside_wait,t->wait_outside);}
 if(!t->cpu_locked_rc && !t->cpu_end_rc && t->cpu_end>=t->cpu_locked && t->wait_end>=t->wait_locked){
  ADD(&a->body_valid,1);ADD(&a->body_cpu,t->cpu_end-t->cpu_locked);ADD(&a->body_wait,t->wait_end-t->wait_locked);
 }
 if(t->thread_generation){uint64_t prior=__atomic_exchange_n(&a->thread_generation,t->thread_generation,__ATOMIC_RELAXED);
  if(prior && prior!=t->thread_generation)ADD(&a->generation_changes,1);}
 STORE(&a->tag,t->tag);STORE(&a->guest,(uint64_t)(int64_t)t->guest_slot);STORE(&a->seq,t->seq);
 if(t->outside<=AT_OUTSIDE_NS && dispatch<=AT_EXCEPTION_NS && lock<=AT_EXCEPTION_NS && body<=AT_EXCEPTION_NS)return;
 at_event(t,now);
}
void lift_audio_timing_dispatch_end(LiftAudioTiming *t) {at_record(t);}
void lift_audio_timing_hle_end(LiftAudioTiming *t) {
 if(t->port>=4 || !t->op || t->op>3)return;
 t->end=lift_audio_cadence_ns();uint64_t generation;
 t->cpu_end_rc=at_sample(&t->cpu_end,&generation,&t->wait_end);
 if(generation!=t->thread_generation)t->cpu_end_rc=-3;
 t->phase=3;if(!t->bridged)at_record(t);
}
void lift_audio_timing_io_lock(uint64_t begin,uint64_t end) {
 LiftAudioTiming *t=at_current[at_key()];
 if(t && end>=begin){t->io_lock_ns+=end-begin;++t->io_lock_calls;}
}
void lift_audio_timing_native(unsigned p,uint64_t begin,uint64_t end) {
 if(p>=AUDIO_DIAG_PORTS || end<begin)return;
 ADD(&at_native[p].native_calls,1);ADD(&at_native[p].native_ns,end-begin);
 LiftAudioTiming *t=at_current[at_key()];if(t){t->native_ns+=end-begin;t->native_slot=(int)p;}
}
void lift_audio_timing_wait(unsigned p,int full,uint64_t begin,uint64_t end) {
 if(p>=AUDIO_DIAG_PORTS || end<begin)return;
 ADD(full?&at_native[p].full:&at_native[p].mutex,1);
 ADD(full?&at_native[p].full_ns:&at_native[p].mutex_ns,end-begin);
 LiftAudioTiming *t=at_current[at_key()];
 if(t){if(full)t->full_ns+=end-begin;else t->mutex_ns+=end-begin;t->native_slot=(int)p;}
}
void lift_audio_timing_empty(unsigned index,uint64_t ns) {
 LiftAudioTiming t={0};t.cpu_start_rc=t.cpu_locked_rc=t.cpu_end_rc=-1;t.start=t.entry=t.locked=t.end=ns;t.native_slot=-1;t.guest_slot=-1;
 if(!at_tag)at_tag=ADD(&at_tags,1);
 t.tag=at_tag;t.seq=ADD(&at_sequence,1);t.empty_index=index;at_event(&t,ns);
}
static void emit_audio_timing(AudioDiagReader *reader,uint64_t ms,uint64_t batch,AudioDiagSink sink,void *ctx) {
 if(reader->timing_started && (ms<reader->timing_ms || ms-reader->timing_ms<5000))return;
 reader->timing_started=1;reader->timing_ms=ms;
 char line[2560];
 for(unsigned p=0;p<4;p++)for(unsigned op=0;op<3;op++){
  AudioTimingTotals *a=&at_totals[p][op];if(!LOAD(&a->calls))continue;
  #define T(n) LOAD(&a->n)
  snprintf(line,sizeof line,"LIFT_AUDIO_TIMING schema=1 batch=%"PRIu64" ms=%"PRIu64" port=%u op=%u calls=%"PRIu64" origin0=%"PRIu64" outside_ns=%"PRIu64" dispatch_ns=%"PRIu64" lock_ns=%"PRIu64" body_ns=%"PRIu64" native_ns=%"PRIu64" full_ns=%"PRIu64" mutex_ns=%"PRIu64" outside_max_ns=%"PRIu64" dispatch_max_ns=%"PRIu64" lock_max_ns=%"PRIu64" body_max_ns=%"PRIu64" native_max_ns=%"PRIu64" full_max_ns=%"PRIu64" mutex_max_ns=%"PRIu64" tag=%"PRIu64" guest=%"PRId64" seq=%"PRIu64,
   batch,ms,p,op+1,T(calls),T(origin0),T(outside),T(dispatch),T(lock),T(body),T(native),T(full),T(mutex),T(outside_max),T(dispatch_max),T(lock_max),T(body_max),T(native_max),T(full_max),T(mutex_max),T(tag),(int64_t)T(guest),T(seq));sink(ctx,line);
  snprintf(line,sizeof line,"LIFT_AUDIO_TIMING_DETAIL schema=2 batch=%"PRIu64" ms=%"PRIu64" port=%u op=%u io_lock_ns=%"PRIu64" io_lock_calls=%"PRIu64" io_lock_max_ns=%"PRIu64" outside_cpu_ns=%"PRIu64" outside_wait_ns=%"PRIu64" outside_valid=%"PRIu64" body_cpu_ns=%"PRIu64" body_wait_ns=%"PRIu64" body_valid=%"PRIu64" thread_generation=%"PRIu64" generation_changes=%"PRIu64" nesting=body_contains_io_then_native wait_coverage=native_pause_sema cpu_scope=slot18",
   batch,ms,p,op+1,T(io_ns),T(io_calls),T(io_max),T(outside_cpu),T(outside_wait),T(outside_valid),T(body_cpu),T(body_wait),T(body_valid),T(thread_generation),T(generation_changes));sink(ctx,line);
  #undef T
 }
 for(unsigned p=0;p<AUDIO_DIAG_PORTS;p++)if(LOAD(&at_native[p].native_calls)){
  snprintf(line,sizeof line,"LIFT_AUDIO_NATIVE_WAIT schema=1 batch=%"PRIu64" ms=%"PRIu64" slot=%u full=%"PRIu64" mutex=%"PRIu64" full_ns=%"PRIu64" mutex_ns=%"PRIu64" native_calls=%"PRIu64" native_ns=%"PRIu64,
   batch,ms,p,LOAD(&at_native[p].full),LOAD(&at_native[p].mutex),LOAD(&at_native[p].full_ns),LOAD(&at_native[p].mutex_ns),LOAD(&at_native[p].native_calls),LOAD(&at_native[p].native_ns));sink(ctx,line);
 }
 LiftAudioTiming copy[AT_EVENT_CAP];uint64_t n=0;
 if(at_enter()){
  for(unsigned i=0;i<AT_EVENT_CAP;i++)if(at_events[i].seq)copy[n++]=at_events[i];
  at_leave();
 }
 snprintf(line,sizeof line,"LIFT_AUDIO_TIMING_EVENTS schema=1 batch=%"PRIu64" ms=%"PRIu64" retained=%"PRIu64" total=%"PRIu64" dropped=%"PRIu64" contention=%"PRIu64" cap=8 window_ms=5000 repeated=1 empty_cap=4 push_max_cap=2 other_max_cap=2 outside_threshold_ns=40000000 selection=class_max_body",
  batch,ms,n,LOAD(&at_events_total),LOAD(&at_dropped),LOAD(&at_contention));sink(ctx,line);
 for(uint64_t i=0;i<n;i++){LiftAudioTiming *t=&copy[i];
  snprintf(line,sizeof line,"LIFT_AUDIO_TIMING_EVENT schema=1 batch=%"PRIu64" ms=%"PRIu64" seq=%"PRIu64" kind=%s tag=%"PRIu64" guest=%d port=%d op=%u slot=%d generation=%"PRIu64" site=0x%"PRIx64" origin=%u start_ns=%"PRIu64" entry_ns=%"PRIu64" locked_ns=%"PRIu64" end_ns=%"PRIu64" outside_ns=%"PRIu64" native_ns=%"PRIu64" full_ns=%"PRIu64" mutex_ns=%"PRIu64" empty_index=%u io_lock_ns=%"PRIu64" io_lock_calls=%u thread_generation=%"PRIu64" cpu_start_ns=%"PRIu64" cpu_locked_ns=%"PRIu64" cpu_end_ns=%"PRIu64" outside_cpu_ns=%"PRIu64" outside_cpu_valid=%d wait_start_ns=%"PRIu64" wait_locked_ns=%"PRIu64" wait_end_ns=%"PRIu64" outside_wait_ns=%"PRIu64" cpu_start_rc=%d cpu_locked_rc=%d cpu_end_rc=%d",
   batch,ms,t->seq,t->op?"call":"empty",t->tag,t->guest_slot,t->op?(int)t->port:-1,t->op,t->native_slot,t->generation,t->site,t->bridged,t->start,t->entry,t->locked,t->end,t->outside,t->native_ns,t->full_ns,t->mutex_ns,t->empty_index,t->io_lock_ns,t->io_lock_calls,t->thread_generation,t->cpu_start,t->cpu_locked,t->cpu_end,t->cpu_outside,t->outside_cpu_valid,t->wait_start,t->wait_locked,t->wait_end,t->wait_outside,t->cpu_start_rc,t->cpu_locked_rc,t->cpu_end_rc);sink(ctx,line);
 }
}
