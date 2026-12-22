/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {uint64_t handle,ticks,frequency,wall_ns;int32_t rc;} LiftMainAbsolute;
int lift_threads_main_absolute(LiftMainAbsolute*);
void lift_joint_begin(uint64_t capture_id);
void lift_joint_cut(uint64_t capture_id,uint64_t cut_id);
void lift_joint_end(void);
void lift_joint_admit(uint64_t ticket);
void lift_joint_event_done(uint64_t ticket);
void lift_joint_present_begin(uint64_t generation,uint64_t id);
void lift_joint_wait(uint64_t ticket);
void lift_joint_present_end(uint64_t generation,uint64_t id,uint64_t state);
#ifdef __cplusplus
}
#endif
