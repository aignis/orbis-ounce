/* SPDX-License-Identifier: MIT */
#ifndef LIFT_RUNTIME_TRACE_H
#define LIFT_RUNTIME_TRACE_H
#include <stdint.h>
#ifndef LIFT_RUNTIME_TRACE
#define LIFT_RUNTIME_TRACE 0
#endif
#if LIFT_RUNTIME_TRACE != 0 && LIFT_RUNTIME_TRACE != 1
#error LIFT_RUNTIME_TRACE must be 0 or 1
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint64_t serial,ns,tid,kind,id,generation,object,value; } LiftRtEvent;
enum { LIFT_RT_WAIT_BEGIN=128,LIFT_RT_WAIT_END,LIFT_RT_TIMEOUT,LIFT_RT_SIGNAL,
 LIFT_RT_PREDICATE,LIFT_RT_PARENT,LIFT_RT_SLOT,LIFT_RT_ENTRY,LIFT_RT_NATIVE,
 LIFT_RT_CPU,LIFT_RT_CPU_RESULT,LIFT_RT_GNM,LIFT_RT_SLOT_STATE,LIFT_RT_RETIRE,LIFT_RT_UNTRACKED_NATIVE,LIFT_RT_NATIVE_RETIRED,LIFT_RT_CLOSE_RESULT,LIFT_RT_CPU_FINAL,LIFT_RT_NATIVE_ENTRY,LIFT_RT_CPU_FREQUENCY };
#if LIFT_RUNTIME_TRACE
uint64_t lift_rt_object_id(void);
int lift_rt_active(void);
uint64_t lift_rt_native_created(uint64_t handle,uint64_t tid,uint64_t entry);
/* Paired lifetime lease: before_close -> real close -> after_close, same thread. */
void lift_rt_native_before_close(uint64_t handle);
void lift_rt_native_after_close(uint64_t handle,int result);
void lift_rt_native_register(uint64_t role);
void lift_rt_native_snapshot(void);
void lift_threads_trace_snapshot(void);
void lift_threads_trace_snapshot_final(void);
void lift_rt_emit(uint64_t kind,uint64_t id,uint64_t generation,uint64_t object,uint64_t value);
uint64_t lift_rt_wait_begin(const void *object,uint64_t generation,uint64_t timeout);
void lift_rt_wait_end(uint64_t id,const void *object,uint64_t generation,int result);
#else
static inline int lift_rt_active(void){return 0;}
static inline void lift_rt_native_register(uint64_t r){(void)r;}
static inline void lift_rt_native_snapshot(void){}
static inline void lift_threads_trace_snapshot(void){}
static inline void lift_rt_emit(uint64_t k,uint64_t i,uint64_t g,uint64_t o,uint64_t v){(void)k;(void)i;(void)g;(void)o;(void)v;}
static inline uint64_t lift_rt_wait_begin(const void *o,uint64_t g,uint64_t t){(void)o;(void)g;(void)t;return 0;}
static inline void lift_rt_wait_end(uint64_t i,const void *o,uint64_t g,int r){(void)i;(void)o;(void)g;(void)r;}
#endif
#if LIFT_RUNTIME_TRACE
#define LIFT_RT_FIELDS uint64_t trace_generation;
#define LIFT_RT_GEN(p) ((p)->trace_generation)
#else
#define LIFT_RT_FIELDS
#define LIFT_RT_GEN(p) UINT64_C(0)
#endif
#ifdef __cplusplus
}
#endif
#endif
