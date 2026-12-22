/* SPDX-License-Identifier: MIT */
#ifndef LIFT_WAIT_PROFILE_H
#define LIFT_WAIT_PROFILE_H
#include <stdint.h>
enum { LIFT_WAIT_VBLANK, LIFT_WAIT_SUBMIT_FLIP, LIFT_WAIT_EQUEUE_FLIP, LIFT_WAIT_SPIN, LIFT_WAIT_SLEEP, LIFT_WAIT_COUNT };
typedef struct { uint64_t gpu_wait_ms, spin_wait_ms, sleep_wait_ms, game_cpu_ms; } LiftWaitSample;
uint64_t lift_wait_begin(unsigned) __attribute__((weak));
void lift_wait_end(unsigned, uint64_t) __attribute__((weak));
void lift_wait_snapshot(LiftWaitSample *) __attribute__((weak));
void lift_wait_finish_sample(uint64_t) __attribute__((weak));
static inline uint64_t lift_wait_enter(unsigned kind) { return lift_wait_begin ? lift_wait_begin(kind) : 0; }
static inline void lift_wait_leave(unsigned kind, uint64_t token) { if (lift_wait_end) lift_wait_end(kind,token); }
#endif
