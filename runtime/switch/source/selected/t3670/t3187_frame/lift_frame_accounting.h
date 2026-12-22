/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
enum {LF_REST,LF_TICKET,LF_GPU,LF_LOCK,LF_CONDITION,LF_SEMAPHORE,LF_TIMER,LF_SPIN,LF_EVENT,LF_FLIP,LF_JOIN,LF_IO,LF_KINDS};
typedef struct {uint64_t handle,tid,generation,ticks,frequency,wall_begin,wall_end;int32_t slot,role,rc,diagnostic,binding_role;} LiftFrameThread;
int lift_threads_frame_one(uint32_t,int32_t,int32_t,uint64_t,LiftFrameThread*);
int lift_threads_frame_all(LiftFrameThread*,size_t);
int lift_threads_frame_main(LiftFrameThread*,int require_self);
void lift_frame_begin(uint64_t);
void lift_frame_cut(uint64_t,uint64_t);
void lift_frame_end(void);
const char* lift_frame_status_text(void);
void lift_frame_lifetime(int,int,uint64_t,uint32_t);
void lift_frame_lifetime_role(int,int,int,uint64_t,uint32_t);
void lift_frame_lifetime_result(int,int,int,uint64_t,uint32_t,int);
/* Auxiliary endpoints: exit=1 is last self read; exit=2 requires successful OS join.
 * role=-10 auxiliary; diagnostic metadata separates probes; slot=-3; generation never reused. */
void lift_frame_aux_start(int diagnostic);
void lift_frame_aux_end(void);
void lift_frame_aux_join(uint32_t,int);
void lift_frame_aux_diagnostic(void);
int lift_frame_aux_snapshot(LiftFrameThread*,size_t);
uint64_t lift_frame_wait_begin(unsigned) __attribute__((weak));
uint64_t lift_frame_wait_begin_detail(unsigned,uint64_t) __attribute__((weak));
void lift_frame_wait_end(uint64_t) __attribute__((weak));
static inline uint64_t lf_enter(unsigned kind){return lift_frame_wait_begin?lift_frame_wait_begin(kind):0;}
static inline uint64_t lf_enter_detail(unsigned k,uint64_t detail){return lift_frame_wait_begin_detail?lift_frame_wait_begin_detail(k,detail):lf_enter(k);}
static inline void lf_leave(uint64_t token){if(lift_frame_wait_end)lift_frame_wait_end(token);}
#ifdef __cplusplus
}
#include <mutex>
struct LiftFrameWaitScope {uint64_t token;explicit LiftFrameWaitScope(unsigned k,uint64_t detail=0):token(lf_enter_detail(k,detail)){}~LiftFrameWaitScope(){lf_leave(token);}};
struct LiftFrameLock {std::unique_lock<std::mutex> lock;explicit LiftFrameLock(std::mutex& m):lock(m,std::defer_lock){if(lock.try_lock())return;LiftFrameWaitScope s(LF_LOCK,(uintptr_t)&m);lock.lock();}};
#endif
