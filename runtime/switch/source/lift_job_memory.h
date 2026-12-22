#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum {
    LIFT_VK_TRANSIENT, LIFT_VK_CHAIN_RT, LIFT_VK_CHAIN_CACHE, LIFT_VK_SCENE_COPY, LIFT_VK_COMPUTE_CACHE,
    LIFT_VK_GUEST_CACHE, LIFT_VK_TEXTURE, LIFT_VK_STAGING, LIFT_VK_UPLOAD_POOL,
    LIFT_VK_READBACK, LIFT_VK_OVERLAY, LIFT_VK_OWNER_COUNT
} LiftVkOwner;

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint64_t allocated, freed, peak_live, alloc_calls, free_calls; } LiftMemBytes;

typedef struct {
    LiftMemBytes heap, vk[LIFT_VK_OWNER_COUNT];
    uint64_t heap_failures, vk_untracked, vk_unknown_free, vk_device_release;
    uint64_t vk_alloc_attempts, vk_alloc_failures, vk_free_calls, vk_live_bytes, vk_peak_live;
} LiftMemorySample;

typedef struct {
    const char *phase;
    char cause[192];
} LiftJobFailure;

typedef enum {
    LIFT_JOB_OK, LIFT_JOB_DROPPED, LIFT_JOB_FAILED, LIFT_JOB_THREAD_FAILED
} LiftJobResult;

void lift_memory_sample(LiftMemorySample *sample);
void lift_memory_vk_attempt(int success);
void lift_memory_vk_alloc(uint64_t device, uint64_t handle, uint64_t bytes, LiftVkOwner owner);
void lift_memory_vk_free(uint64_t device, uint64_t handle);
void lift_memory_vk_destroy(uint64_t device);
void lift_job_failure_note(LiftJobFailure *failure, const char *phase, const char *cause);
void lift_job_memory_close(uint64_t attempt, uint64_t flip, LiftJobResult result, int first_in_streak,
                           const LiftMemorySample *before, const LiftJobFailure *failure);

enum { LIFT_JOB_MEMORY_DUMP_SIZE = 49152 };
size_t lift_job_memory_format(char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
