/* Included once by lift_async_present.c; no hot-path allocation or file I/O.
 * Each reserved slot has one writer, one release publication, no reuse.
 * Dump reads only acquire-published slots; concurrent/unclosed work invalidates
 * completeness in the offline reader. Never changes guest ownership or locks. */
#include "lift_overlap.h"
#if LIFT_DIAG_OVERLAP
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifndef LIFT_OVERLAP_CAPACITY
#define LIFT_OVERLAP_CAPACITY 65536u
#endif
typedef struct { uint64_t ns,tid,id,value; unsigned kind,ready; } OverlapRow;
_Static_assert(sizeof(OverlapRow)==40,"overlap memory budget");
static OverlapRow overlap_rows[LIFT_OVERLAP_CAPACITY];
static unsigned overlap_on,overlap_used,overlap_marked,overlap_writers;
static uint64_t overlap_ids,overlap_mark_ns;
static _Thread_local uint64_t overlap_context,overlap_tid;
static _Thread_local int overlap_pending;
static uint64_t overlap_now(void){
#ifdef __SWITCH__
 return armTicksToNs(armGetSystemTick());
#else
 struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
#endif
}
uint64_t lift_overlap_id(void){return overlap_context;}
void lift_overlap_bind(uint64_t id){overlap_context=id;overlap_pending=0;}
void lift_overlap_mark(void){
 if(__atomic_exchange_n(&overlap_marked,1,__ATOMIC_ACQ_REL))return;
 overlap_mark_ns=overlap_now();
 __atomic_store_n(&overlap_on,1,__ATOMIC_RELEASE);
 fprintf(stderr,"T3694 OVERLAP ON capacity=%u clock=host_monotonic_ns\n",LIFT_OVERLAP_CAPACITY);
}
void lift_overlap_event(unsigned kind,uint64_t value){
 if(!__atomic_load_n(&overlap_on,__ATOMIC_ACQUIRE)||!overlap_context)return;
 __atomic_fetch_add(&overlap_writers,1,__ATOMIC_SEQ_CST);
 if(!__atomic_load_n(&overlap_on,__ATOMIC_SEQ_CST)){__atomic_fetch_sub(&overlap_writers,1,__ATOMIC_SEQ_CST);return;}
 const uint64_t ns=overlap_now();
 if(!overlap_tid){
#ifdef __SWITCH__
  uint64_t tid=0;Result rc=svcGetThreadId(&tid,CUR_THREAD_HANDLE);
  overlap_tid=R_SUCCEEDED(rc)?tid:UINT64_MAX;
#else
  overlap_tid=(uint64_t)(uintptr_t)pthread_self();
#endif
 }
 unsigned n=__atomic_fetch_add(&overlap_used,1,__ATOMIC_RELAXED);
 if(n>=LIFT_OVERLAP_CAPACITY){__atomic_fetch_sub(&overlap_writers,1,__ATOMIC_SEQ_CST);return;}
 OverlapRow *v=&overlap_rows[n];v->ns=ns;v->tid=overlap_tid;v->id=overlap_context;v->kind=kind;v->value=value;
 __atomic_store_n(&v->ready,1,__ATOMIC_RELEASE);
 __atomic_fetch_sub(&overlap_writers,1,__ATOMIC_SEQ_CST);
}
void lift_overlap_dependency(unsigned kind){
 if(overlap_pending){lift_overlap_event(OV_FIRST_DEP,kind);overlap_pending=0;}
 lift_overlap_event(kind,0);
}
void lift_overlap_label_dependency(uint64_t address){
 if(overlap_pending){lift_overlap_event(OV_FIRST_DEP,OV_LABEL_DEP);lift_overlap_event(OV_LABEL_DEP,address);overlap_pending=0;}
}
void lift_overlap_admit(unsigned op){
 /* A subsequent admission itself ends the preceding independent interval. */
 if(overlap_pending)lift_overlap_event(OV_FIRST_DEP,OV_GATE_BEGIN);
 if(!__atomic_load_n(&overlap_on,__ATOMIC_ACQUIRE)){overlap_context=0;overlap_pending=0;return;}
 overlap_context=__atomic_add_fetch(&overlap_ids,1,__ATOMIC_RELAXED);overlap_pending=0;
 lift_overlap_event(OV_ADMIT,op);
}
void lift_overlap_return(uint64_t rc){lift_overlap_event(OV_RETURN,rc);overlap_pending=overlap_context?1:0;}
int lift_overlap_dump(FILE *f){
 __atomic_exchange_n(&overlap_on,0,__ATOMIC_SEQ_CST);
 const unsigned writers=__atomic_load_n(&overlap_writers,__ATOMIC_SEQ_CST);
 unsigned reserved=__atomic_load_n(&overlap_used,__ATOMIC_ACQUIRE),published=0;
 int error=0;
 for(unsigned i=0;i<reserved && i<LIFT_OVERLAP_CAPACITY;i++){
  OverlapRow *v=&overlap_rows[i];if(!__atomic_load_n(&v->ready,__ATOMIC_ACQUIRE))continue;++published;
  error|=fprintf(f,"{\"overlap\":1,\"seq\":%u,\"ns\":%llu,\"tid\":%llu,\"id\":%llu,\"kind\":%u,\"value\":%llu}\n",i,(unsigned long long)v->ns,(unsigned long long)v->tid,(unsigned long long)v->id,v->kind,(unsigned long long)v->value)<0;
 }
 error|=fprintf(f,"{\"overlap_closed\":1,\"marked\":%u,\"reserved\":%u,\"published\":%u,\"capacity\":%u,\"writers_at_close\":%u,\"mark_ns\":%llu,\"close_ns\":%llu,\"clock\":\"host_monotonic_ns\"}\n",overlap_marked,reserved,published,LIFT_OVERLAP_CAPACITY,writers,(unsigned long long)overlap_mark_ns,(unsigned long long)overlap_now())<0;
 fprintf(stderr,"T3694 OVERLAP CLOSED reserved=%u published=%u io_error=%d\n",reserved,published,error);
 return error || writers || reserved!=published || reserved>LIFT_OVERLAP_CAPACITY;
 /* The existing T3059 owner checks stream errors and closes through capture IO. */
}
#endif
