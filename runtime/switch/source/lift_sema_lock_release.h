/* SPDX-License-Identifier: MIT
 * T4065/T4067: release of the semaphore-domain lock.
 *
 * The native condvar wait re-acquires sema_lock before returning. If that
 * re-lock met a dead owner tag (closed KThread handle -> svcArbitrateLock
 * E401) the kernel does not attribute the lock to this thread, and an
 * unconditional mutexUnlock here would release a lock owned by the dead
 * thread. The release therefore asks the kernel first and refuses (with a
 * terminal-sink event, not just a counter) when the lock is foreign.
 *
 * Include this after lift_sync.h: it uses LiftMutex and
 * lift_mutex_owned_by_current from that header. The function lives in a
 * header so the host kernel-model test runs the exact production code.
 */
#ifndef LIFT_SEMA_LOCK_RELEASE_H
#define LIFT_SEMA_LOCK_RELEASE_H
#include <stdint.h>
extern void lift_mutex_watch_release(const void*,uint32_t) __attribute__((weak));
extern void lift_terminal_values(const char*,uint64_t,uint64_t,uint64_t,uint64_t) __attribute__((weak));
static unsigned lift_sema_lock_foreign_releases;
static inline void lift_sema_lock_release(LiftMutex *m,uint32_t tag,int slot) {
    if(!lift_mutex_owned_by_current(m)) {
        /* A real refusal must be visible in the P92 log: search for the
         * terminal record event=sema_lock_foreign_release. a=count,
         * b=mutex address, c=this thread's KThread tag, d=guest slot. */
        unsigned n=__atomic_add_fetch(&lift_sema_lock_foreign_releases,1,__ATOMIC_RELAXED);
        if(lift_terminal_values)
            lift_terminal_values("sema_lock_foreign_release",n,(uint64_t)(uintptr_t)m,(uint64_t)tag,(uint64_t)(int64_t)slot);
        return;
    }
    if(lift_mutex_watch_release)lift_mutex_watch_release(m,tag);
    lift_mutex_unlock(m);
}
#endif
