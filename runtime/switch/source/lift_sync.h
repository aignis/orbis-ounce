/* SPDX-License-Identifier: MIT
 * Lock order: IO -> bridge/render -> gnm -> pm4 -> equeue -> videoout -> services
 * -> thread -> heap -> logging. Nonrecursive. Never yield/call guest with locks.
 * Conditions must be initialized before publication, destroyed after all waiters.
 */
#ifndef LIFT_SYNC_H
#define LIFT_SYNC_H
#include <stdint.h>
#include "lift_service_owner.h"
#include "lift_wait_graph.h"
#include <errno.h>
#include <stdlib.h>
#ifdef LIFT_SYNC_CHECKS
#define LIFT_OWNER_FIELDS LiftServiceOwner service_owner; const char *service_name;
#define LIFT_OWNER_INIT , {0,0}, "mutex"
#define LIFT_NAMED_MUTEX_INITIALIZER(r,n) {LIFT_NATIVE_MUTEX_INIT,(r),{0,0},(n)}
#else
#define LIFT_OWNER_FIELDS
#define LIFT_OWNER_INIT
#define LIFT_NAMED_MUTEX_INITIALIZER(r,n) LIFT_MUTEX_INITIALIZER(r)
#endif
#if defined(LIFT_SYNC_KERNEL_STUB)
/* Test-only branch: host unit tests link a faithful model of the Horizon lock
 * (owner tag word, E401 on a closed KThread handle) instead of libnx. */
#include "lift_sync_kernel_stub.h"
typedef struct { Mutex native; unsigned rank; LIFT_OWNER_FIELDS } LiftMutex;
typedef struct { CondVar native; } LiftCond;
#define LIFT_NATIVE_MUTEX_INIT {0}
#define LIFT_MUTEX_INITIALIZER(r) {{0}, (r) LIFT_OWNER_INIT}
#elif defined(__SWITCH__)
#include <switch.h> /* libnx also supplies extern C linkage for C++ callers. */
typedef struct { Mutex native; unsigned rank; LIFT_OWNER_FIELDS } LiftMutex;
typedef struct { CondVar native; } LiftCond;
#define LIFT_NATIVE_MUTEX_INIT 0
#define LIFT_MUTEX_INITIALIZER(r) {0, (r) LIFT_OWNER_INIT}
#else
#include <pthread.h>
#include <time.h>
typedef struct { pthread_mutex_t native; unsigned rank; LIFT_OWNER_FIELDS } LiftMutex;
typedef struct { pthread_cond_t native; } LiftCond;
#define LIFT_NATIVE_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
#define LIFT_MUTEX_INITIALIZER(r) {PTHREAD_MUTEX_INITIALIZER, (r) LIFT_OWNER_INIT}
#endif
/* T4065: the real owner of a LiftMutex, as the kernel sees it. A condvar wait
 * re-acquires the native mutex before returning; when that re-lock met a stale
 * owner tag (closed KThread handle -> svcArbitrateLock E401) this thread does
 * not hold the lock even though the wait path used to record it as acquired.
 * Callers must not unlock a lock that the kernel does not attribute to them.
 * Host production builds use pthread, whose ownership query is not portable
 * here; the cooperative path always holds the lock it releases. */
static inline int lift_mutex_owned_by_current(const LiftMutex *m) {
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    return mutexIsLockedByCurrentThread(&m->native);
#else
    (void)m; return 1;
#endif
}
enum { LIFT_LOCK_IO=4, LIFT_LOCK_BRIDGE=5, LIFT_LOCK_RENDER=10, LIFT_LOCK_GNM=18, LIFT_LOCK_PM4=20, LIFT_LOCK_EQ=30,
       LIFT_LOCK_VO=40, LIFT_LOCK_SERVICE=50, LIFT_LOCK_FD=51, LIFT_LOCK_THREAD=60,
       LIFT_LOCK_HEAP=70, LIFT_LOCK_LOG=80 };
#ifdef __cplusplus
extern "C" {
#endif
#ifdef LIFT_SYNC_CHECKS
#ifdef __cplusplus
extern thread_local unsigned lift_sync_depth;
extern thread_local const LiftMutex *lift_sync_stack[16];
#else
extern _Thread_local unsigned lift_sync_depth;
extern _Thread_local const LiftMutex *lift_sync_stack[16];
#endif
static inline void lift_sync_before_lock(const LiftMutex *m) {
    if (lift_sync_depth==16 || (lift_sync_depth && m->rank<=lift_sync_stack[lift_sync_depth-1]->rank)) abort();
}
static inline void lift_sync_acquired(const LiftMutex *m) { lift_sync_stack[lift_sync_depth++]=m; }
static inline void lift_sync_released(const LiftMutex *m) {
    if (!lift_sync_depth || lift_sync_stack[lift_sync_depth-1]!=m) abort();
    lift_sync_depth--;
}
static inline void lift_sync_assert_unlocked(void) { if (lift_sync_depth) abort(); }
#else
#define lift_sync_before_lock(m) ((void)0)
#define lift_sync_acquired(m) ((void)0)
#define lift_sync_released(m) ((void)0)
#define lift_sync_assert_unlocked() ((void)0)
#endif
static inline unsigned lift_mutex_pause_depth(LiftMutex *m) {
#ifdef LIFT_SYNC_CHECKS
 return lift_service_owner_pause(&m->service_owner);
#else
 (void)m;return 0;
#endif
}
static inline void lift_mutex_restore_depth(LiftMutex *m,unsigned depth) {
#ifdef LIFT_SYNC_CHECKS
 lift_service_owner_restore(&m->service_owner,depth);
#else
 (void)m;(void)depth;
#endif
}
static inline void lift_mutex_service_enter(LiftMutex *m) {
#ifdef LIFT_SYNC_CHECKS
 lift_service_owner_enter(&m->service_owner,m->service_name);
#else
 (void)m;
#endif
}
static inline void lift_mutex_service_leave(LiftMutex *m) {
#ifdef LIFT_SYNC_CHECKS
 lift_service_owner_leave(&m->service_owner,m->service_name);
#else
 (void)m;
#endif
}
/* Optional native-wait capability; bare/cooperative-only consumers need no provider. */
int me1_wait_concurrent(void) __attribute__((weak));
uint64_t lift_wait_clock_ns(int realtime) __attribute__((weak));
static inline int lift_wait_concurrent(void) { return me1_wait_concurrent && me1_wait_concurrent(); }
/* Initialize stable condition storage once while its domain lock is held. */
static inline int lift_mutex_init(LiftMutex *m,unsigned rank) {
    m->rank=rank;
#ifdef LIFT_SYNC_CHECKS
    m->service_owner.owner=0;m->service_owner.depth=0;m->service_name="dynamic";
#endif
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    mutexInit(&m->native); return 0;
#else
    return pthread_mutex_init(&m->native,NULL);
#endif
}
static inline void lift_mutex_lock(LiftMutex *m) {
    lift_sync_before_lock(m);
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    mutexLock(&m->native);
#else
    if (pthread_mutex_lock(&m->native)) abort();
#endif
    lift_sync_acquired(m);
    lift_mutex_service_enter(m);
    LIFT_WG_LOCK(m,1);
}
static inline int lift_mutex_try_lock(LiftMutex *m) {
    lift_sync_before_lock(m);
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    int ok=mutexTryLock(&m->native);
#else
    int rc=pthread_mutex_trylock(&m->native);
    if (rc && rc!=EBUSY) abort();
    int ok=rc==0;
#endif
    if(ok) { lift_sync_acquired(m); lift_mutex_service_enter(m); LIFT_WG_LOCK(m,1); }
    return ok;
}
static inline void lift_mutex_unlock(LiftMutex *m) {
    lift_mutex_service_leave(m);
    lift_sync_released(m);
    LIFT_WG_LOCK(m,0);
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    mutexUnlock(&m->native);
#else
    if (pthread_mutex_unlock(&m->native)) abort();
#endif
}
static inline int lift_mutex_destroy(LiftMutex *m) {
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    (void)m; return 0;
#else
    return pthread_mutex_destroy(&m->native);
#endif
}
static inline int lift_cond_init(LiftCond *c) {
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    condvarInit(&c->native); return 0;
#else
    pthread_condattr_t attr;
    int rc=pthread_condattr_init(&attr); if(rc) return rc;
    rc=pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
    if(!rc) rc=pthread_cond_init(&c->native,&attr);
    pthread_condattr_destroy(&attr); return rc;
#endif
}
static inline LiftCond *lift_cond_ensure(LiftCond *c,int *ready) {
    if (!*ready) { if (lift_cond_init(c)) abort(); *ready=1; }
    return c;
}
/* Relative monotonic timeout; UINT64_MAX = infinite. Returns ETIMEDOUT or 0. */
static inline int lift_cond_wait_ns(LiftCond *c,LiftMutex *m,uint64_t ns) {
    unsigned saved_depth=lift_mutex_pause_depth(m);
    lift_mutex_service_leave(m);
    lift_sync_released(m);
    lift_sync_assert_unlocked();
    LIFT_WG_WAIT(1); LIFT_WG_LOCK(m,0);
    int rc;
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    Result res=condvarWaitTimeout(&c->native,&m->native,ns);
    rc=res==0xEA01 ? ETIMEDOUT : (int)res;
    /* T4065: the wait must return holding m. If its internal re-lock stopped on
     * a stale owner tag (E401 from a closed KThread handle) the word still names
     * the dead thread; finish the re-lock through the normal path so the
     * svcArbitrateLock wrapper recovers it. The depth/WG bookkeeping below then
     * describes a lock this thread really owns. */
    if(!lift_mutex_owned_by_current(m)) mutexLock(&m->native);
#else
    if(ns==UINT64_MAX) rc=pthread_cond_wait(&c->native,&m->native);
    else {
        struct timespec until; clock_gettime(CLOCK_MONOTONIC,&until);
        until.tv_sec+=(time_t)(ns/1000000000ull);
        uint64_t n=(uint64_t)until.tv_nsec+ns%1000000000ull;
        until.tv_sec+=(time_t)(n/1000000000ull); until.tv_nsec=(long)(n%1000000000ull);
        rc=pthread_cond_timedwait(&c->native,&m->native,&until);
    }
#endif
    lift_sync_acquired(m);
    lift_mutex_service_enter(m);lift_mutex_restore_depth(m,saved_depth);
    LIFT_WG_LOCK(m,1); LIFT_WG_WAIT(0);
    return rc;
}
static inline void lift_cond_signal(LiftCond *c) {
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    condvarWakeOne(&c->native);
#else
    if(pthread_cond_signal(&c->native)) abort();
#endif
}
static inline void lift_cond_broadcast(LiftCond *c) {
#if defined(__SWITCH__) || defined(LIFT_SYNC_KERNEL_STUB)
    condvarWakeAll(&c->native);
#else
    if(pthread_cond_broadcast(&c->native)) abort();
#endif
}
static inline int lift_cond_destroy(LiftCond *c) {
#ifdef __SWITCH__
    (void)c; return 0;
#else
    return pthread_cond_destroy(&c->native);
#endif
}
#ifdef __cplusplus
}
#endif
#endif
