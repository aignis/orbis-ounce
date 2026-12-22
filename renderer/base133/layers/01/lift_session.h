/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_SESSION_H
#define LIFT_SESSION_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Production entry: mkdir reserves a never-reused build/run directory atomically.
 * Repeated entropy/clock values increment the full128-bit run identifier. */
void lift_session_boot_trace(const char *operation, int64_t result, int error, const char *path);
int lift_session_reserve(const char *root, const char *build_id, uint64_t a, uint64_t b);
const char *lift_session_directory(void);
int lift_session_path(char *out, size_t capacity, const char *name);
int lift_session_emergency_fd(void);
void lift_session_log_line(const char *line);
int lift_session_phase(const char *phase, const char *operation);
int lift_session_mark(const char *tag);
/* No allocation, stdio, diagnostic flag, ring/profile mutex or VMA query.
 * memory_type=-1 and type_bits=0 mean unavailable, never an inferred type. */
/* At most 64 KiB; bounded write/fsync attempts, fallback to emergency fd. */
int lift_session_fatal_write(const char *data, unsigned long size);
int lift_session_failure(const char *phase, const char *operation, int64_t result,
                         uint64_t size, int32_t memory_type, uint32_t type_bits);
/* Failed VMA buffer request copied from call inputs. The requested mask is
 * neither a VkMemoryRequirements mask nor a selected memory type. */
typedef struct {
    int32_t result;
    uint64_t size;
    uint32_t buffer_usage, buffer_flags, memory_usage, allocation_flags;
    uint32_t required_flags, preferred_flags, requested_memory_type_bits;
    uint32_t pool_present;
} LiftBufferAllocationFailure;
/* Same preopened-descriptor, no-heap/no-lock contract as failure(). */
int lift_session_buffer_failure(const char *phase, const LiftBufferAllocationFailure *request);
/* Explicit-path compatibility for host benches. Production NRO entry is reserve.
 * Returns1 only after durable RUN_BEGIN. */
int lift_session_start(const char *partial_path, const char *build_id, uint64_t random_a, uint64_t random_b);
/* Preopen the dedicated sample destination once, before sampler/guest start. */
int lift_session_attach_path(const char *path);
int lift_telemetry_errno(void);
/* An optional already-open diagnostic log receives the same identity; -1 disables it. */
void lift_session_attach_log(int fd);
const char *lift_session_build(void);
const char *lift_session_run(void);
/* Callback returns a byte count, or a negative value on failure. It must copy
 * snapshots before returning and must not retain locks on return. */
typedef int (*lift_profile_source)(char *out, size_t capacity, void *context);
void lift_profile_register(lift_profile_source source, void *context);
int lift_profile_sample(uint64_t tick, int final);
void lift_session_end(void);
int lift_profile_write_failed(void);
int lift_session_append_profile(const char *data, unsigned long size, int final);
int lift_session_append_audio(const char *data, unsigned long size, int final);
#ifdef __cplusplus
}
#endif
#endif
