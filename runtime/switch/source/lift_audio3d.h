// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef LIFT_AUDIO3D_H
#define LIFT_AUDIO3D_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int me1_audio3d_hle(const char *,const uint64_t *,uint8_t *,uint64_t,uint64_t *);
int32_t me1_audio_native_output(int32_t,const void *);
#ifdef __cplusplus
}
#endif
#endif
