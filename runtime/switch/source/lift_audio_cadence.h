/* SPDX-License-Identifier: GPL-2.0-or-later
 * T684: aggregate observations only. ns use CLOCK_MONOTONIC; frames are stereo
 * time-domain frames, not samples or bytes. No I/O, allocations or waits here. */
#ifndef LIFT_AUDIO_CADENCE_H
#define LIFT_AUDIO_CADENCE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint64_t lift_audio_cadence_ns(void);
/* Counters accumulate for the process. Reopening a slot excludes closed time
 * from call gaps. Occupancy is in 256-frame grains; source call_ns includes
 * conversion and producer backpressure. empty_age is since a completed submit,
 * empty_active is an approximate observation, not proof of a lock conflict. */
void lift_audio_cadence_source_open(unsigned port);
void lift_audio_cadence_3d_open(unsigned port,unsigned grain,unsigned depth,unsigned buffer_mode);
void lift_audio_cadence_3d_link(unsigned port,int audioout_handle);
/* Worker-only bookkeeping; played means audout completed the containing buffer. */
void lift_audio_cadence_pop(unsigned slot,unsigned device_buffer);
void lift_audio_cadence_played(unsigned device_buffer);
void lift_audio_cadence_begin(unsigned port,unsigned frames,uint64_t ns,unsigned queued);
void lift_audio_cadence_end(unsigned port,unsigned frames,uint64_t begin,uint64_t end,unsigned queued);
void lift_audio_cadence_retry(unsigned port,int full);
void lift_audio_cadence_release(uint64_t begin,uint64_t end,unsigned queued);
void lift_audio_cadence_empty(unsigned grain_index,uint64_t ns);
void lift_audio_cadence_hold(unsigned queued);
enum LiftAudioCadence3d { LAC_BED, LAC_ADVANCE, LAC_PUSH };
void lift_audio_cadence_3d(unsigned port,unsigned operation,unsigned grain,unsigned depth,
 unsigned before,unsigned after,unsigned frames,uint32_t result,uint64_t begin,uint64_t end);
#ifdef __cplusplus
}
#endif
#endif
