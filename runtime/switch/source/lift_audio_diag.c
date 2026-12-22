/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "lift_audio_diag.h"
#include "lift_audio_core.h"
#include "lift_audio_cadence.h"
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <time.h>
static AudioDiagSnapshot stats;
static AudioDiagReader default_reader;
static uint64_t last_error_pair;
static unsigned slot(unsigned p) { return p<16?p:AUDIO_DIAG_OTHER; }
#define ADD(p,n) __atomic_add_fetch((p),(n),__ATOMIC_RELAXED)
#define LOAD(p) __atomic_load_n((p),__ATOMIC_RELAXED)
#define STORE(p,n) __atomic_store_n((p),(n),__ATOMIC_RELAXED)
void lift_audio_diag_add(unsigned p,enum AudioDiagCounter k,uint64_t n) { if((unsigned)k<AD_COUNT)ADD(&stats.port[slot(p)].count[k],n); }
void lift_audio_diag_open(unsigned p,unsigned fmt,unsigned freq,unsigned frames,int ready) {
 lift_audio_cadence_source_open(p);
 AudioDiagPort *v=&stats.port[slot(p)]; STORE(&v->format,fmt);STORE(&v->frequency,freq);STORE(&v->frames,frames);
 lift_audio_diag_add(p,AD_OPEN,1);if(ready==0)lift_audio_diag_add(p,AD_OPEN_FALLBACK,1);
}
void lift_audio_diag_backend(enum AudioDiagBackend k,uint64_t n) {if((unsigned)k<AB_COUNT)ADD(&stats.backend[k],n);}
void lift_audio_diag_state(int v) { STORE(&stats.state,(uint32_t)v); }
void lift_audio_diag_error(unsigned site,uint32_t rc) {if(rc){STORE(&last_error_pair,((uint64_t)site << 32) | rc);lift_audio_diag_backend(AB_ERRORS,1);}}
static const char *const names[AUDIO_DIAG_3D]={"sceAudio3dInitialize","sceAudio3dPortOpen","sceAudio3dPortAdvance","sceAudio3dBedWrite","sceAudio3dObjectReserve","sceAudio3dObjectSetAttributes","sceAudio3dObjectUnreserve","sceAudio3dPortPush","sceAudio3dPortGetQueueLevel","sceAudio3dPortClose","sceAudio3dTerminate","other"};
void lift_audio_diag_3d(const char *name) {unsigned i=0;while(i<AUDIO_DIAG_3D-1 && strcmp(name,names[i]))i++;ADD(&stats.audio3d[i],1);}
static const char *const import_names[] = { "",
#include "lift_audio_imports.inc"
};
#define IMPORT_COUNT (sizeof import_names / sizeof import_names[0])
static uint64_t import_hits[IMPORT_COUNT], import_result[IMPORT_COUNT];
_Static_assert(__atomic_always_lock_free(8, 0), "audio diagnostics require lock-free u64");
unsigned lift_audio_import_index(const char *name) {
 if (!name || (strncmp(name,"sceAjm",6) && strncmp(name,"sceNgs2",7) && strncmp(name,"sceAudio3d",10))) return 0;
 for (unsigned i=1;i<IMPORT_COUNT;i++) if (!strcmp(name,import_names[i])) return i;
 return 0;
}
void lift_audio_import_record(unsigned i,uint64_t result) {
 if (!i || i>=IMPORT_COUNT) return;
 STORE(&import_result[i],result);ADD(&import_hits[i],1);
}
static void emit_imports(uint64_t ms,uint64_t batch,AudioDiagSink sink,void *context) {
 /* One bounded line fits every known symbol even at UINT64_MAX counts/results. */
 char line[AUDIO_DIAG_LINE_BYTES];size_t used=0;uint64_t total=0,hits[IMPORT_COUNT],result[IMPORT_COUNT];unsigned symbols=0;
 for(unsigned i=1;i<IMPORT_COUNT;i++){hits[i]=LOAD(&import_hits[i]);result[i]=LOAD(&import_result[i]);total+=hits[i];symbols+=hits[i]!=0;}
 used=(size_t)snprintf(line,sizeof line,"LIFT_AUDIO_IMPORTS schema=1 batch=%"PRIu64" ms=%"PRIu64" total=%"PRIu64" symbols=%u",batch,ms,total,symbols);
 for(unsigned i=1;i<IMPORT_COUNT;i++)if(hits[i])used+=(size_t)snprintf(line+used,sizeof line-used," %s=%"PRIu64"/0x%016"PRIx64,import_names[i],hits[i],result[i]);
 sink(context,line);
}
/* Bounded in-memory history; producers never wait or perform I/O. Contention and
 * overwrite are visible to each periodic reader. The gate also protects volume
 * snapshots. No PCM path calls this recorder. */
#define EVENT_CAP 32u
typedef struct { uint64_t seq,us,site,arg0,arg1,arg2,result; unsigned kind,port; int32_t volume[8]; } AudioEvent;
static AudioEvent events[EVENT_CAP], previous[4][AUDIO_DIAG_PORTS];
static unsigned event_busy;
static uint64_t event_seq,event_contention;
static int32_t effective_volume[AUDIO_DIAG_PORTS][8];
static const char *const event_names[]={"sceAudio3dInitialize","sceAudioOutInit","sceAudioOutClose","sceAudioOutSetVolume"};
static int event_enter(void) {
 unsigned expected=0;
 return __atomic_compare_exchange_n(&event_busy,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);
}
static void event_leave(void) { __atomic_store_n(&event_busy,0,__ATOMIC_RELEASE); }
void lift_audio_diag_volume(unsigned p,const int32_t volume[8]) {
 if(!event_enter()){ADD(&event_contention,1);return;}
 memcpy(effective_volume[slot(p)],volume,sizeof effective_volume[0]);event_leave();
}
void lift_audio_diag_lifecycle(const char *name,uint64_t site,const uint64_t *a,uint64_t result) {
 unsigned kind=0;while(kind<4 && strcmp(name,event_names[kind]))kind++;
 if(kind==4)return;
 if(!event_enter()){ADD(&event_contention,1);return;}
 unsigned p=kind<2?AUDIO_DIAG_OTHER:(unsigned)(a[5]&0xffffu);
 p=slot(p);
 AudioEvent e={.site=site,.arg0=a[5],.arg1=kind==3?a[4]:0,.arg2=kind==3?a[3]:0,.result=result,.kind=kind,.port=p};
 memcpy(e.volume,effective_volume[p],sizeof e.volume);
 AudioEvent *old=&previous[kind][p];
 /* Identical calls still increment existing counters; history only records changes. */
 if(old->seq && old->site==e.site && old->arg0==e.arg0 && old->arg1==e.arg1 && old->arg2==e.arg2 && old->result==e.result && !memcmp(old->volume,e.volume,sizeof e.volume)){event_leave();return;}
 struct timespec ts;clock_gettime(CLOCK_MONOTONIC,&ts);
 e.us=(uint64_t)ts.tv_sec*1000000u+(uint64_t)ts.tv_nsec/1000u;
 e.seq=++event_seq;events[(e.seq-1)%EVENT_CAP]=e;*old=e;event_leave();
}
static void emit_events(AudioDiagReader *reader,uint64_t ms,uint64_t batch,AudioDiagSink sink,void *context) {
 AudioEvent copy[EVENT_CAP];uint64_t end,begin,lost;
 if(!event_enter())return;
 end=event_seq;begin=reader->event_seq+1;
 lost=end>=begin && end-begin>=EVENT_CAP?end-begin+1-EVENT_CAP:0;
 if(lost)begin+=lost;
 for(uint64_t n=begin;n<=end;n++)copy[(n-begin)%EVENT_CAP]=events[(n-1)%EVENT_CAP];
 event_leave();
 if(!end && !LOAD(&event_contention))return;
 char line[1024];
 snprintf(line,sizeof line,"LIFT_AUDIO_EVENTS schema=1 batch=%"PRIu64" ms=%"PRIu64" changes=%"PRIu64" overwritten=%"PRIu64" contention=%"PRIu64,batch,ms,end,lost,LOAD(&event_contention));sink(context,line);
 for(uint64_t n=begin;n<=end;n++) {
  AudioEvent *e=&copy[(n-begin)%EVENT_CAP];
  snprintf(line,sizeof line,"LIFT_AUDIO_EVENT schema=1 batch=%"PRIu64" ms=%"PRIu64" seq=%"PRIu64" event_us=%"PRIu64" import=%s site=0x%"PRIx64" reserved_or_handle=0x%"PRIx64" mask=0x%"PRIx64" volume_ptr=0x%"PRIx64" result=0x%016"PRIx64" slot=%u effective=%d,%d,%d,%d,%d,%d,%d,%d",batch,ms,e->seq,e->us,event_names[e->kind],e->site,e->arg0,e->arg1,e->arg2,e->result,e->port,e->volume[0],e->volume[1],e->volume[2],e->volume[3],e->volume[4],e->volume[5],e->volume[6],e->volume[7]);sink(context,line);
 }
 reader->event_seq=end;
}
void lift_audio_diag_block(unsigned p,const void *input,unsigned frames,unsigned fmt,const int16_t *converted) {
 unsigned channels=lift_audio_channels(fmt),bytes=lift_audio_sample_bytes(fmt);const unsigned char *in=input;
 int nz=0,out_nz=0;
 for(unsigned i=0;i<frames*channels;i++,in+=bytes) { if(bytes==2){int16_t v;memcpy(&v,in,2);nz|=v!=0;}else{float f;memcpy(&f,in,4);nz|=f!=0;} }
 for(unsigned i=0;i<frames*2;i++)out_nz|=converted[i]!=0;
 lift_audio_diag_add(p,AD_BLOCKS,1);lift_audio_diag_add(p,AD_INPUT_NONZERO,nz);lift_audio_diag_add(p,AD_CONVERTED_NONZERO,out_nz);
}
void lift_audio_diag_snapshot(AudioDiagSnapshot *out) {
 for(unsigned p=0;p<AUDIO_DIAG_PORTS;p++){for(unsigned k=0;k<AD_COUNT;k++)out->port[p].count[k]=LOAD(&stats.port[p].count[k]);out->port[p].format=LOAD(&stats.port[p].format);out->port[p].frequency=LOAD(&stats.port[p].frequency);out->port[p].frames=LOAD(&stats.port[p].frames);}
 for(unsigned k=0;k<AB_COUNT;k++)out->backend[k]=LOAD(&stats.backend[k]);
 for(unsigned k=0;k<AUDIO_DIAG_3D;k++)out->audio3d[k]=LOAD(&stats.audio3d[k]);
 out->state=LOAD(&stats.state);uint64_t pair=LOAD(&last_error_pair);out->last_error=(uint32_t)pair;out->last_error_site=(uint32_t)(pair>>32);
}
#include "lift_audio_cadence.inc"
#include "lift_audio_timing.inc"
static void emit_snapshot(uint64_t now_ms,uint64_t batch,AudioDiagSink sink,void *context) {
 AudioDiagSnapshot v;lift_audio_diag_snapshot(&v);char line[1024];
 unsigned records = 2;
 for (unsigned p = 0; p < AUDIO_DIAG_PORTS; ++p) {
     int used = 0;
     for (unsigned k = 0; k < AD_COUNT; ++k) used |= v.port[p].count[k] != 0;
     records += used != 0;
 }
 for (unsigned k = 0; k < AUDIO_DIAG_3D; ++k) records += v.audio3d[k] != 0;
 snprintf(line,sizeof line,"LIFT_AUDIO_STATS schema=1 batch=%"PRIu64" ms=%"PRIu64" records=%u state=%d err=0x%x site=%u underrun=%"PRIu64" rebuffer=%"PRIu64" resume=%"PRIu64" pop_frames=%"PRIu64" zero_frames=%"PRIu64" initial_zero=%"PRIu64" append=%"PRIu64" append_nz=%"PRIu64" release=%"PRIu64" errors=%"PRIu64" device_samples=%"PRIu64" device_pcm_samples=%"PRIu64,batch,now_ms,records,(int32_t)v.state,v.last_error,v.last_error_site,v.backend[AB_UNDERRUN],v.backend[AB_REBUFFER],v.backend[AB_RESUME],v.backend[AB_POP_FRAMES],v.backend[AB_ZERO_FRAMES],v.backend[AB_INITIAL_ZERO_FRAMES],v.backend[AB_APPEND],v.backend[AB_APPEND_NONZERO],v.backend[AB_RELEASE],v.backend[AB_ERRORS],v.backend[AB_DEVICE_SAMPLES],v.backend[AB_DEVICE_PCM_SAMPLES]);sink(context,line);
 emit_imports(now_ms,batch,sink,context);
 for(unsigned p=0;p<AUDIO_DIAG_PORTS;p++) {AudioDiagPort *a=&v.port[p];uint64_t *c=a->count;int used=0;for(unsigned k=0;k<AD_COUNT;k++)used|=c[k]!=0;if(!used)continue;
 snprintf(line,sizeof line,"LIFT_AUDIO_PORT schema=1 batch=%"PRIu64" ms=%"PRIu64" slot=%u fmt=%u hz=%u len=%u open=%"PRIu64" fallback=%"PRIu64" out=%"PRIu64" outs=%"PRIu64" drain=%"PRIu64" offered=%"PRIu64" accepted=%"PRIu64" drop_fmt=%"PRIu64" drop_hz=%"PRIu64" drop_len=%"PRIu64" drop_ptr=%"PRIu64" drop_backend=%"PRIu64" errors=%"PRIu64" blocks=%"PRIu64" input_nz=%"PRIu64" pcm_nz=%"PRIu64" init=%"PRIu64" close=%"PRIu64" setvolume=%"PRIu64,batch,now_ms,p,a->format,a->frequency,a->frames,c[AD_OPEN],c[AD_OPEN_FALLBACK],c[AD_OUTPUT],c[AD_OUTPUTS],c[AD_DRAIN],c[AD_OFFERED],c[AD_ACCEPTED],c[AD_DROP_FORMAT],c[AD_DROP_FREQ],c[AD_DROP_LEN],c[AD_DROP_PTR],c[AD_DROP_BACKEND],c[AD_ERRORS],c[AD_BLOCKS],c[AD_INPUT_NONZERO],c[AD_CONVERTED_NONZERO],c[AD_INIT],c[AD_CLOSE],c[AD_SETVOLUME]);sink(context,line);
 }
 for(unsigned k=0;k<AUDIO_DIAG_3D;k++)if(v.audio3d[k]){snprintf(line,sizeof line,"LIFT_AUDIO3D schema=1 batch=%"PRIu64" ms=%"PRIu64" import=%s hits=%"PRIu64" routed=1",batch,now_ms,names[k],v.audio3d[k]);sink(context,line);}
}

static int poll_impl(AudioDiagReader *reader,uint64_t now_ms,
                         AudioDiagSink sink,void *context, int force) {
    if (!reader || !sink) return -1;
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&reader->busy, &expected, 1, 0,
                                      __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 0;
    int emit = force || !reader->started ||
               (now_ms >= reader->last_ms &&
                now_ms - reader->last_ms >= AUDIO_DIAG_PERIOD_MS);
    if (emit) {
        reader->started = 1;
        reader->last_ms = now_ms;
        ++reader->batch;
        emit_snapshot(now_ms, reader->batch, sink, context);
        emit_events(reader,now_ms,reader->batch,sink,context);
        emit_cadence(now_ms,reader->batch,sink,context);
        emit_audio_timing(reader,now_ms,reader->batch,sink,context);
    }
    __atomic_store_n(&reader->busy, 0, __ATOMIC_RELEASE);
    return emit;
}

int lift_audio_diag_poll(AudioDiagReader *r,uint64_t ms,AudioDiagSink s,void *c) { return poll_impl(r,ms,s,c,0); }
int lift_audio_diag_final(AudioDiagReader *r,uint64_t ms,AudioDiagSink s,void *c) { return poll_impl(r,ms,s,c,1); }

void lift_audio_diag_emit(uint64_t now_ms,AudioDiagSink sink,void *context) {
    (void)lift_audio_diag_poll(&default_reader,now_ms,sink,context);
}
