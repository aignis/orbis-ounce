/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_AUDIO_TIMING_H
#define LIFT_AUDIO_TIMING_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Phase durations are wall ns; CPU samples are separate. outside: return-to-next resolved dispatch, same
 * native tag/guest/port (includes other guest/HLE work and scheduling).
 * dispatch: resolved dispatch-to-Audio3d entry; lock: Audio3d mutex wait.
 * body includes io_lock and native (sequential); io_lock is before native.
 * body includes native; native includes full/mutex waits: never add subsets.
 * origin=0 means direct HLE, with no outer dispatch observation. */
typedef struct LiftAudioTiming {
 uint64_t start,entry,locked,end,outside,tag,site,seq,generation;
 uint64_t native_ns,full_ns,mutex_ns,io_lock_ns;
 uint64_t thread_generation,cpu_start,cpu_locked,cpu_end,cpu_outside;
 uint64_t wait_start,wait_locked,wait_end,wait_outside;
 int cpu_start_rc,cpu_locked_rc,cpu_end_rc,outside_cpu_valid;
 unsigned io_lock_calls;
 unsigned port,op,bridged,phase,empty_index;
 int guest_slot,native_slot;
 struct LiftAudioTiming *previous;
} LiftAudioTiming;
/* CPU samples: slot18 only, rc=0 valid. wait_ns covers native_pause and native
 * semaphore conditions only, includes their reschedule delay. It is a subset
 * of wall time, not a scheduler-only metric. Port and thread generations differ. */
int lift_audio_thread_sample(uint64_t *cpu_ns,uint64_t *generation,uint64_t *wait_ns);
void lift_audio_timing_io_lock(uint64_t,uint64_t);
unsigned lift_audio_timing_op(const char *);
void lift_audio_timing_dispatch_begin(LiftAudioTiming *,unsigned,unsigned,uint64_t);
void lift_audio_timing_dispatch_end(LiftAudioTiming *);
LiftAudioTiming *lift_audio_timing_hle_begin(LiftAudioTiming *,unsigned,unsigned);
void lift_audio_timing_locked(LiftAudioTiming *);
void lift_audio_timing_hle_end(LiftAudioTiming *);
void lift_audio_timing_native(unsigned,uint64_t,uint64_t);
void lift_audio_timing_wait(unsigned,int,uint64_t,uint64_t);
void lift_audio_timing_empty(unsigned,uint64_t);
#ifdef __cplusplus
}
#endif
#endif
