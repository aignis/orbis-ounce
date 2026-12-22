/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Adapted from cpypwn/bloodborne-ounce (runner/sync/bb_futex.h, GPL-2.0-or-later). */
#ifndef LIFT_FUTEX_H
#define LIFT_FUTEX_H

#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

#ifdef __SWITCH__
uint32_t svcWaitForAddress(void *address, uint32_t arb_type, int64_t value, int64_t timeout);
uint32_t svcSignalToAddress(void *address, uint32_t signal_type, int32_t value, int32_t count);
#else
#include <pthread.h>
#endif

typedef _Atomic uint32_t LiftFutexWord;

enum { LIFT_FUTEX_ALL = -1 };

#ifdef __SWITCH__
#if defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
extern void lift_pc_sampler_set_wait_site(uint8_t site);
#endif
static inline void lift_futex_wait(LiftFutexWord *word, uint32_t expected, int64_t timeout_ns) {
#if defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
    lift_pc_sampler_set_wait_site(6u);
#endif
    svcWaitForAddress((void *)word, 2 /* ArbitrationType_WaitIfEqual */, (int64_t)(int32_t)expected, timeout_ns);
#if defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
    lift_pc_sampler_set_wait_site(0u);
#endif
}

static inline void lift_futex_wake(LiftFutexWord *word, int32_t count) {
    svcSignalToAddress((void *)word, 0 /* SignalType_Signal */, 0, count);
}
#else
static pthread_mutex_t lift_futex_host_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t lift_futex_host_cond = PTHREAD_COND_INITIALIZER;

static inline void lift_futex_wait(LiftFutexWord *word, uint32_t expected, int64_t timeout_ns) {
    if (timeout_ns == 0) return;
    pthread_mutex_lock(&lift_futex_host_lock);
    if (atomic_load_explicit(word, memory_order_seq_cst) == expected) {
        if (timeout_ns < 0) {
            pthread_cond_wait(&lift_futex_host_cond, &lift_futex_host_lock);
        } else {
            struct timespec end;
            clock_gettime(CLOCK_REALTIME, &end);
            const int64_t ns = (int64_t)end.tv_nsec + timeout_ns % 1000000000;
            end.tv_sec += (time_t)(timeout_ns / 1000000000 + ns / 1000000000);
            end.tv_nsec = (long)(ns % 1000000000);
            pthread_cond_timedwait(&lift_futex_host_cond, &lift_futex_host_lock, &end);
        }
    }
    pthread_mutex_unlock(&lift_futex_host_lock);
}

static inline void lift_futex_wake(LiftFutexWord *word, int32_t count) {
    (void)word;
    (void)count;
    pthread_mutex_lock(&lift_futex_host_lock);
    pthread_cond_broadcast(&lift_futex_host_cond);
    pthread_mutex_unlock(&lift_futex_host_lock);
}
#endif

#endif
