/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_AUDIO_CORE_H
#define LIFT_AUDIO_CORE_H
#include <stdint.h>
#define LIFT_AUDIO_FRAMES 256u
#define LIFT_AUDIO_SAMPLES (LIFT_AUDIO_FRAMES * 2u)
#define LIFT_AUDIO_RING_SIZE 16u
typedef struct {
    uint32_t read_pos, write_pos;
    int16_t samples[LIFT_AUDIO_RING_SIZE][LIFT_AUDIO_SAMPLES];
} LiftAudioRing;
int lift_audio_ring_push(LiftAudioRing *, const int16_t *);
int lift_audio_ring_pop(LiftAudioRing *, int16_t *);
uint32_t lift_audio_ring_count(const LiftAudioRing *);
uint32_t lift_audio_ring_produced(const LiftAudioRing *);
void lift_audio_convert(int16_t *out, const void *in, unsigned frames,
                        unsigned format, const int32_t volume[8]);
unsigned lift_audio_channels(unsigned format);
unsigned lift_audio_sample_bytes(unsigned format);
#endif
