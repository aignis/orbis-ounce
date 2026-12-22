/* SPDX-License-Identifier: GPL-2.0-or-later
 * Included by lift_audio_diag.c to reuse its periodic reader, without changing
 * AudioDiagSnapshot ABI. Cumulative atomic fields are approximate across writers. */
#include "lift_audio_cadence.h"
#include "lift_audio_timing.h"
static uint64_t at_generation[4];
typedef struct { uint64_t calls,frames,accepted,last,gaps,gap_ns,gap_max_ns,call_ns,call_max_ns,full,mutex_busy,active,q_last,q_max,q_unknown,popped,played; } CadenceSource;
typedef struct { uint64_t calls,errors,frames,last,gaps,gap_ns,gap_max_ns,late,call_ns,call_max_ns,q_last; } CadenceOp;
typedef struct { uint64_t grain,depth,buffer_mode,opens,open_ns,handle_plus_one;CadenceOp op[3]; } Cadence3d;
static CadenceSource cadence_source[AUDIO_DIAG_PORTS];
static Cadence3d cadence_3d[4];
static struct { uint64_t releases,last,gaps,gap_ns,gap_max_ns,late,wait_max_ns,q_zero,q_low,q_ready,q_max,empty,empty_mid,empty_active,empty_age_max_ns,hold,hold_grains; } cadence_device;
static uint64_t cadence_last_accept;
void lift_audio_cadence_source_open(unsigned p) { STORE(&cadence_source[slot(p)].last,0); }
void lift_audio_cadence_3d_open(unsigned p,unsigned grain,unsigned depth,unsigned mode) {
 if(p>=4)return;
 ADD(&at_generation[p],1);
 Cadence3d *d=&cadence_3d[p];
 STORE(&d->grain,grain);STORE(&d->depth,depth);STORE(&d->buffer_mode,mode);
 STORE(&d->open_ns,lift_audio_cadence_ns());STORE(&d->handle_plus_one,0);ADD(&d->opens,1);
 for(unsigned k=0;k<3;k++)STORE(&d->op[k].last,0);
}
void lift_audio_cadence_3d_link(unsigned p,int handle) {
 if(p<4 && handle>=0)STORE(&cadence_3d[p].handle_plus_one,(uint64_t)(unsigned)handle+1);
}
static unsigned cadence_inflight[4][AUDIO_DIAG_PORTS]; /* audio worker only */
void lift_audio_cadence_pop(unsigned p,unsigned buffer) {
 if(p>=AUDIO_DIAG_PORTS || buffer>=4)return;
 ADD(&cadence_source[p].popped,LIFT_AUDIO_FRAMES);cadence_inflight[buffer][p]+=LIFT_AUDIO_FRAMES;
}
void lift_audio_cadence_played(unsigned buffer) {
 if(buffer>=4)return;
 for(unsigned p=0;p<AUDIO_DIAG_PORTS;p++) {
  ADD(&cadence_source[p].played,cadence_inflight[buffer][p]);cadence_inflight[buffer][p]=0;
 }
}
static void cadence_max(uint64_t *p,uint64_t n) {
 uint64_t old=LOAD(p);while(old<n && !__atomic_compare_exchange_n(p,&old,n,1,__ATOMIC_RELAXED,__ATOMIC_RELAXED)){}
}
uint64_t lift_audio_cadence_ns(void) {
 struct timespec ts={0};if(clock_gettime(CLOCK_MONOTONIC,&ts))return 0;
 return (uint64_t)ts.tv_sec*1000000000u+(uint64_t)ts.tv_nsec;
}
static void cadence_queue(CadenceSource *s,unsigned q) {
 /* Source-side write/read loads may straddle another producer and consumer.
  * Reject incoherent observations rather than reporting a wrapped occupancy. */
 if(q>LIFT_AUDIO_RING_SIZE){ADD(&s->q_unknown,1);return;}
 STORE(&s->q_last,q);cadence_max(&s->q_max,q);
}
static void cadence_gap(uint64_t *last,uint64_t *n,uint64_t *sum,uint64_t *max,uint64_t now) {
 uint64_t old=LOAD(last);
 while(now>old && !__atomic_compare_exchange_n(last,&old,now,1,__ATOMIC_RELAXED,__ATOMIC_RELAXED)){}
 if(old && now>old){uint64_t dt=now-old;ADD(n,1);ADD(sum,dt);cadence_max(max,dt);}
}
void lift_audio_cadence_begin(unsigned p,unsigned frames,uint64_t ns,unsigned q) {
 CadenceSource *s=&cadence_source[slot(p)];ADD(&s->active,1);ADD(&s->calls,1);ADD(&s->frames,frames);
 cadence_gap(&s->last,&s->gaps,&s->gap_ns,&s->gap_max_ns,ns);cadence_queue(s,q);
}
void lift_audio_cadence_end(unsigned p,unsigned frames,uint64_t begin,uint64_t end,unsigned q) {
 lift_audio_timing_native(slot(p),begin,end);
 CadenceSource *s=&cadence_source[slot(p)];ADD(&s->accepted,frames);
 if(end>=begin){ADD(&s->call_ns,end-begin);cadence_max(&s->call_max_ns,end-begin);}
 cadence_queue(s,q);if(frames)cadence_max(&cadence_last_accept,end);
 __atomic_sub_fetch(&s->active,1,__ATOMIC_RELAXED);
}
void lift_audio_cadence_retry(unsigned p,int full) {
 CadenceSource *s=&cadence_source[slot(p)];ADD(full?&s->full:&s->mutex_busy,1);
}
void lift_audio_cadence_release(uint64_t begin,uint64_t end,unsigned q) {
 uint64_t last=LOAD(&cadence_device.last);
 if(last && end>=last && end-last>42666666u)ADD(&cadence_device.late,1);
 cadence_gap(&cadence_device.last,&cadence_device.gaps,&cadence_device.gap_ns,&cadence_device.gap_max_ns,end);
 ADD(&cadence_device.releases,1);if(end>=begin)cadence_max(&cadence_device.wait_max_ns,end-begin);
 ADD(!q?&cadence_device.q_zero:q<4?&cadence_device.q_low:&cadence_device.q_ready,1);cadence_max(&cadence_device.q_max,q);
}
void lift_audio_cadence_empty(unsigned index,uint64_t ns) {
 lift_audio_timing_empty(index,ns);
 ADD(&cadence_device.empty,1);if(index)ADD(&cadence_device.empty_mid,1);
 unsigned active=0;for(unsigned p=0;p<AUDIO_DIAG_PORTS;p++)active|=LOAD(&cadence_source[p].active)!=0;
 if(active)ADD(&cadence_device.empty_active,1);
 uint64_t last=LOAD(&cadence_last_accept);if(last && ns>=last)cadence_max(&cadence_device.empty_age_max_ns,ns-last);
}
void lift_audio_cadence_hold(unsigned q) {if(q){ADD(&cadence_device.hold,1);ADD(&cadence_device.hold_grains,q);}}
void lift_audio_cadence_3d(unsigned p,unsigned op,unsigned grain,unsigned depth,unsigned before,unsigned after,unsigned frames,uint32_t result,uint64_t begin,uint64_t end) {
 if(p>=4 || op>=3)return;
 Cadence3d *d=&cadence_3d[p];CadenceOp *s=&d->op[op];
 STORE(&d->grain,grain);STORE(&d->depth,depth);ADD(&s->calls,1);if(result)ADD(&s->errors,1);
 uint64_t last=LOAD(&s->last);
 if(last && begin>=last && begin-last>(uint64_t)grain*1000000000u/48000)ADD(&s->late,1);
 cadence_gap(&s->last,&s->gaps,&s->gap_ns,&s->gap_max_ns,begin);
 if(end>=begin){ADD(&s->call_ns,end-begin);cadence_max(&s->call_max_ns,end-begin);}
 if(!result)ADD(&s->frames,op==LAC_BED?frames:op==LAC_ADVANCE?grain:before>after?(uint64_t)(before-after)*grain:0);
 STORE(&s->q_last,after);
}
static void emit_cadence(uint64_t ms,uint64_t batch,AudioDiagSink sink,void *ctx) {
 char line[1024];
 if(LOAD(&cadence_device.releases)) {
 #define C(n) LOAD(&cadence_device.n)
 snprintf(line,sizeof line,"LIFT_AUDIO_CLOCK schema=1 batch=%"PRIu64" ms=%"PRIu64" hz=48000 device_frames=1024 grain_frames=256 rebuffer_grains=4 releases=%"PRIu64" gaps=%"PRIu64" gap_ns=%"PRIu64" gap_max_ns=%"PRIu64" late_2period=%"PRIu64" wait_max_ns=%"PRIu64" q_zero=%"PRIu64" q_low=%"PRIu64" q_ready=%"PRIu64" q_max=%"PRIu64" empty=%"PRIu64" empty_mid=%"PRIu64" empty_active=%"PRIu64" empty_age_max_ns=%"PRIu64" hold=%"PRIu64" hold_grains=%"PRIu64,
 batch,ms,C(releases),C(gaps),C(gap_ns),C(gap_max_ns),C(late),C(wait_max_ns),C(q_zero),C(q_low),C(q_ready),C(q_max),C(empty),C(empty_mid),C(empty_active),C(empty_age_max_ns),C(hold),C(hold_grains));sink(ctx,line);
 #undef C
 }
 for(unsigned p=0;p<AUDIO_DIAG_PORTS;p++) {CadenceSource *s=&cadence_source[p];if(!LOAD(&s->calls))continue;
 #define C(n) LOAD(&s->n)
 snprintf(line,sizeof line,"LIFT_AUDIO_SOURCE schema=1 batch=%"PRIu64" ms=%"PRIu64" slot=%u calls=%"PRIu64" frames=%"PRIu64" accepted=%"PRIu64" active=%"PRIu64" gaps=%"PRIu64" gap_ns=%"PRIu64" gap_max_ns=%"PRIu64" call_ns=%"PRIu64" call_max_ns=%"PRIu64" full_retries=%"PRIu64" mutex_retries=%"PRIu64" q_last=%"PRIu64" q_max=%"PRIu64" q_unknown=%"PRIu64" popped_frames=%"PRIu64" played_frames=%"PRIu64,
 batch,ms,p,C(calls),C(frames),C(accepted),C(active),C(gaps),C(gap_ns),C(gap_max_ns),C(call_ns),C(call_max_ns),C(full),C(mutex_busy),C(q_last),C(q_max),C(q_unknown),C(popped),C(played));sink(ctx,line);
 #undef C
 }
 /* Latest effective open configuration, repeated to survive history overwrite.
  * opens identifies reuse; cumulative counters must be differenced per batch.
  * HLE handle low 16 bits is the AudioOut slot, never the Audio3d port id. */
 for(unsigned p=0;p<4;p++) {Cadence3d *d=&cadence_3d[p];if(!LOAD(&d->opens))continue;
 uint64_t h=LOAD(&d->handle_plus_one);
 snprintf(line,sizeof line,"LIFT_AUDIO_3D_OPEN schema=1 batch=%"PRIu64" ms=%"PRIu64" port=%u opens=%"PRIu64" open_ns=%"PRIu64" grain=%"PRIu64" depth=%"PRIu64" buffer_mode=%"PRIu64" audioout_handle=%"PRId64" slot=%d",
 batch,ms,p,LOAD(&d->opens),LOAD(&d->open_ns),LOAD(&d->grain),LOAD(&d->depth),LOAD(&d->buffer_mode),h?(int64_t)(h-1):-1,h?(int)((h-1)&0xffffu):-1);sink(ctx,line);
 }
 static const char *const ops[]={"bed","advance","push"};
 for(unsigned p=0;p<4;p++)for(unsigned op=0;op<3;op++) {Cadence3d *d=&cadence_3d[p];CadenceOp *s=&d->op[op];if(!LOAD(&s->calls))continue;
 #define C(n) LOAD(&s->n)
 snprintf(line,sizeof line,"LIFT_AUDIO_3D_CLOCK schema=1 batch=%"PRIu64" ms=%"PRIu64" port=%u op=%s grain=%"PRIu64" depth=%"PRIu64" calls=%"PRIu64" errors=%"PRIu64" frames=%"PRIu64" gaps=%"PRIu64" gap_ns=%"PRIu64" gap_max_ns=%"PRIu64" late_1period=%"PRIu64" call_ns=%"PRIu64" call_max_ns=%"PRIu64" mixed_q_last=%"PRIu64,
 batch,ms,p,ops[op],LOAD(&d->grain),LOAD(&d->depth),C(calls),C(errors),C(frames),C(gaps),C(gap_ns),C(gap_max_ns),C(late),C(call_ns),C(call_max_ns),C(q_last));sink(ctx,line);
 #undef C
 }
}
