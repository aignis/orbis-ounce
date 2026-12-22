/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_AUDIO_SW2_H
#define LIFT_AUDIO_SW2_H
#include <stdint.h>
int lift_audio_open(void);
unsigned lift_audio_submit_checked_port(unsigned, const void *, unsigned, unsigned, const int32_t[8]);
void lift_audio_submit_port(unsigned, const void *, unsigned, unsigned, const int32_t[8]);
void lift_audio_submit(const void *, unsigned, unsigned, const int32_t[8]);
void lift_audio_drain(void);
#endif
