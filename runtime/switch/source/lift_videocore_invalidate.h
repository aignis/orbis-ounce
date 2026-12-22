/* SPDX-License-Identifier: MIT */
#ifndef LIFT_VIDEOCORE_INVALIDATE_H
#define LIFT_VIDEOCORE_INVALIDATE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef LIFT_VC_INVAL_TLS_COALESCE
#define LIFT_VC_INVAL_TLS_COALESCE 0
#endif
#ifdef LIFT_VIDEOCORE
#include "lift_videocore_abi.h"
extern int lift_vc_active;
extern void lift_vc_note_fast_invalidation(void) __attribute__((weak));
#if LIFT_VC_INVAL_TLS_COALESCE
extern void lift_vc_invalidate_tls_record(uint64_t start, uint64_t end) __attribute__((weak));
extern void lift_vc_invalidate_tls_flush(void) __attribute__((weak));
static inline void lift_vc_invalidate_tls_flush_safe(void) {
    if (lift_vc_invalidate_tls_flush) lift_vc_invalidate_tls_flush();
}
#else
#define lift_vc_invalidate_tls_flush_safe() ((void)0)
#endif
static inline void lift_vc_invalidate_source(uint64_t addr, uint64_t size, int fast) {
    if (!__atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE) || !size) return;
    const uint64_t low=UINT64_C(0x40000000), high=UINT64_C(0xe0000000);
    uint64_t end = addr < high ? (size <= high - addr ? addr + size : high) : high;
    if (addr >= high || end <= low) {
#ifdef ME1_HOST_VC_MOCK
        extern unsigned long long lift_vc_mock_filtered;
        __atomic_fetch_add(&lift_vc_mock_filtered, 1, __ATOMIC_RELAXED);
#endif
        return;
    }
    uint64_t start = addr < low ? low : addr;
#if LIFT_VC_INVAL_TLS_COALESCE
    if (fast && lift_vc_invalidate_tls_record) {
        lift_vc_invalidate_tls_record(start, end);
        return;
    }
    if (!fast) lift_vc_invalidate_tls_flush_safe();
#endif
    if (fast && lift_vc_note_fast_invalidation) lift_vc_note_fast_invalidation();
    lift_vc_invalidate_memory(start, (size_t)(end-start));
}
static inline void lift_vc_invalidate_checked(uint64_t addr, uint64_t size) { lift_vc_invalidate_source(addr,size,0); }
static inline void lift_vc_invalidate_fast(uint64_t addr, uint64_t size) { lift_vc_invalidate_source(addr,size,1); }
static inline void lift_vc_note_hle_result(const char *name, const uint64_t *a, uint64_t ret) {
    if ((!strcmp(name, "sceFiosFHReadSync") || !strcmp(name, "sceFiosFHPreadSync")) &&
        (int64_t)ret > 0 && ret <= a[2])
        lift_vc_invalidate_checked(a[3], ret);
    if ((!strcmp(name, "sceKernelMunmap") || !strcmp(name, "sceKernelUnmapDirectMemory") ||
         !strcmp(name, "sceKernelReleaseDirectMemory") || !strcmp(name, "sceKernelReleaseFlexibleMemory") ||
         !strcmp(name, "sceKernelCheckedReleaseDirectMemory") || !strcmp(name, "munmap")) && ret == 0)
        lift_vc_invalidate_checked(a[5], a[4]);
}
#else
#define lift_vc_invalidate_tls_flush_safe() ((void)0)
#define lift_vc_note_hle_result(name, args, ret) ((void)0)
#define lift_vc_invalidate_checked(addr, size) ((void)0)
#define lift_vc_invalidate_fast(addr, size) ((void)0)
#endif
#endif
