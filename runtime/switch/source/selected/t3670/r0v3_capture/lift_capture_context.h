/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
int lift_capture_mark_prepare(unsigned,uint64_t);
void lift_capture_mark_commit(void);
void lift_capture_observe_phase(unsigned,uint64_t);
uint64_t lift_capture_reserved_id(void);
uint64_t lift_capture_reserved_generation(void);
int lift_capture_mark_ready(void);
int lift_capture_write_identity(FILE*);
#ifdef __cplusplus
}
#endif
