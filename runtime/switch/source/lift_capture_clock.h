/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <time.h>
#endif
/* Same Horizon counter/origin as coordinated frame and CP endpoints. */
static inline uint64_t lift_capture_now_ns(void){
#ifdef __SWITCH__
 return armTicksToNs(armGetSystemTick());
#else
 struct timespec t; if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;
 return (uint64_t)t.tv_sec*1000000000ull+t.tv_nsec;
#endif
}
