#pragma once
#include <stdint.h>
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
#include "lift_safe_dispatch.h"
typedef int (*LiftPartialSink)(void *,const LiftSafeFrame *);
int lift_partial_init(LiftSafeState *,const LiftSafeRow *,size_t,LiftPartialSink,void *);
int lift_partial_start_linked(void);
int lift_partial_enter(void);
void lift_partial_leave(void);
int lift_partial_stopped(void);
void lift_partial_capture(const LiftSafeFrame *);
int lift_partial_snapshot(LiftSafeFrame *);
int lift_partial_service(void); /* 0 pending/no fault; 1 persisted; -1 failed, sticky */
int lift_partial_terminal_sink(void *,const LiftSafeFrame *);
_Noreturn void lift_partial_park(void);
#else
static inline _Noreturn void lift_partial_park(void){for(;;){}}
static inline int lift_partial_enter(void){return 1;}
static inline void lift_partial_leave(void){}
static inline int lift_partial_stopped(void){return 0;}
static inline int lift_partial_service(void){return 0;}
#endif
