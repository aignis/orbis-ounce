/* SPDX-License-Identifier: MIT */
#ifndef HLE_SERVICE_LOCKS_H
#define HLE_SERVICE_LOCKS_H
/* Stable include anchor for generated platform copies built with -Iruntime/bare. */
#include "../switch/source/lift_sync.h"
void me1_yield(void);
typedef struct { LiftMutex *lock; } HleServiceActivation;
static inline int hle_service_wait(HleServiceActivation *a,LiftCond *c,uint64_t ns) {
 if(!a->lock)abort();
 return lift_cond_wait_ns(c,a->lock,ns);
}
static inline void hle_service_yield(HleServiceActivation *a) {
 unsigned depth=a->lock?lift_mutex_pause_depth(a->lock):0;
 if(a->lock) lift_mutex_unlock(a->lock);
 lift_sync_assert_unlocked();
 me1_yield();
 if(a->lock) {lift_mutex_lock(a->lock);lift_mutex_restore_depth(a->lock,depth);}
}
#endif
