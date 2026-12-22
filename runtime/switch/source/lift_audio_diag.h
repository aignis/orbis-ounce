/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_AUDIO_DIAG_H
#define LIFT_AUDIO_DIAG_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
#define AUDIO_DIAG_PORTS 17u /* 16 HLE slots plus invalid/unattributed */
#define AUDIO_DIAG_OTHER 16u
#define AUDIO_DIAG_3D 12u
/* Cumulative independent atomic fields: snapshot is approximate across writers. */
enum AudioDiagCounter { AD_OPEN, AD_OPEN_FALLBACK, AD_OUTPUT, AD_OUTPUTS, AD_DRAIN,
 AD_OFFERED, AD_ACCEPTED, AD_DROP_FORMAT, AD_DROP_FREQ, AD_DROP_LEN, AD_DROP_PTR,
 AD_DROP_BACKEND, AD_ERRORS, AD_BLOCKS, AD_INPUT_NONZERO, AD_CONVERTED_NONZERO, AD_INIT, AD_CLOSE, AD_SETVOLUME, AD_COUNT };
enum AudioDiagBackend { AB_UNDERRUN, AB_REBUFFER, AB_RESUME, AB_POP_FRAMES,
 AB_ZERO_FRAMES, AB_INITIAL_ZERO_FRAMES, AB_APPEND, AB_APPEND_NONZERO, AB_RELEASE,
 AB_ERRORS, AB_DEVICE_SAMPLES, AB_DEVICE_PCM_SAMPLES, AB_COUNT };
typedef struct { uint64_t count[AD_COUNT]; uint32_t format, frequency, frames; } AudioDiagPort;
typedef struct { AudioDiagPort port[AUDIO_DIAG_PORTS]; uint64_t backend[AB_COUNT];
 uint64_t audio3d[AUDIO_DIAG_3D]; uint32_t state, last_error, last_error_site; } AudioDiagSnapshot;
void lift_audio_diag_add(unsigned port, enum AudioDiagCounter key, uint64_t n);
void lift_audio_diag_open(unsigned port,unsigned format,unsigned frequency,unsigned frames,int ready);
void lift_audio_diag_backend(enum AudioDiagBackend key,uint64_t n);
void lift_audio_diag_state(int state);
void lift_audio_diag_error(unsigned site,uint32_t rc);
void lift_audio_diag_3d(const char *name);
/* Resolution only; cached index makes recording two relaxed atomic operations.
 * Return values are observed verbatim; no guest state is changed. */
unsigned lift_audio_import_index(const char *name);
void lift_audio_import_record(unsigned index, uint64_t result);
void lift_audio_diag_block(unsigned port,const void *input,unsigned frames,unsigned format,const int16_t *converted);
/* Selected lifecycle imports only. Called after dispatch; never reads guest memory.
 * event_us is CLOCK_MONOTONIC microseconds (same epoch as telemetry ms).
 * Effective volume is the latest observed HLE channel gain, 0..32768; snapshots
 * are approximate across threads, as with existing counters. A bounded history
 * records state changes; overwrite/contention counts expose diagnostic loss. */
void lift_audio_diag_volume(unsigned port, const int32_t volume[8]);
void lift_audio_diag_lifecycle(const char *name,uint64_t site,const uint64_t *args,uint64_t result);
void lift_audio_diag_snapshot(AudioDiagSnapshot *out);
/* Consumer-owned, zero-initialized cursor. Do not copy/reset while in use.
 * Only this reader's nonblocking gate is held during the sink callback; never
 * invoke the reader with producer/backend/runtime locks held. No new I/O here. */
typedef struct { uint64_t last_ms, batch; unsigned busy, started; uint64_t event_seq; uint64_t timing_ms; unsigned timing_started; } AudioDiagReader;
#define AUDIO_DIAG_SCHEMA 1u
#define AUDIO_DIAG_PERIOD_MS 1000u
#define AUDIO_DIAG_LINE_BYTES 24576u
#define AUDIO_DIAG_MAX_LINES (3u + AUDIO_DIAG_PORTS + AUDIO_DIAG_3D + 32u + 34u + 38u)
typedef void (*AudioDiagSink)(void *context,const char *line);
/* Returns 1 for one emitted batch, 0 for not due/busy/backward clock, -1 for
 * invalid arguments. Null sink does not consume the cadence. Caller supplies
 * monotonic session milliseconds and a synchronous, nonthrowing callback that
 * copies/consumes the transient line; caller/sink owns build/session identity.
 * Cumulative snapshots remain approximate across counter writers. */
int lift_audio_diag_final(AudioDiagReader *reader,uint64_t now_ms, AudioDiagSink sink,void *context);
int lift_audio_diag_poll(AudioDiagReader *reader,uint64_t now_ms,
                         AudioDiagSink sink,void *context);
/* Compatibility single-reader cursor. Do not mix with poll for the same sink. */
void lift_audio_diag_emit(uint64_t now_ms,AudioDiagSink sink,void *context);
#ifdef __cplusplus
}
#endif
#endif
