/* SPDX-License-Identifier: MIT */
#ifndef ME1_LABEL_ACCESS_H
#define ME1_LABEL_ACCESS_H
#include <stdint.h>
/* ARMv8 guest-memory publication contract (not a general ISO C mixed-atomic API):
 * - backing is normal shareable memory with stable lifetime and natural alignment;
 * - store64 publishes ONE 8-byte label aligned to 8 bytes;
 * - load32 polls a naturally aligned 4-byte location wholly contained in its low
 *   OR high half. A load may be narrower, NEVER wider than the published access;
 * - an acquire observing the new half orders subsequent reads after the release's
 *   preceding data writes. It does not promise a combined snapshot of two loads;
 * - compile ALL consumers/producers of this byte arena with -fno-strict-aliasing.
 *   This explicitly supports the ARMv8 overlapping-access contract, without
 *   claiming that differently typed _Atomic objects are portable ISO C atomics.
 * - a 4-byte-aligned 8-byte label uses two stores outside store64 (high relaxed,
 *   low release). Only low is a publication flag there; no atomic 64-bit load or
 *   high-half publication is promised for that fallback.
 */
static inline void label_store64_release(void *label,uint64_t value) {
    __atomic_store_n((uint64_t *)label,value,__ATOMIC_RELEASE);
}
static inline uint32_t label_load32_acquire(const void *half) {
    return __atomic_load_n((const uint32_t *)half,__ATOMIC_ACQUIRE);
}
#endif
