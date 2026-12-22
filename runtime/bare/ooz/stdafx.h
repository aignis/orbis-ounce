// Portable replacement for ooz's MSVC stdafx.h (P-D37).
// Builds the ooz decoder bare-metal on aarch64 (runtime) and on the x86 host (tests)
// without <intrin.h>/<emmintrin.h>: the SSE2 intrinsics ooz uses are reimplemented with
// clang vector extensions, so both builds run the exact same code.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
void *ooz_malloc(size_t);
void ooz_free(void *);
#ifdef __cplusplus
}
#endif
#define malloc ooz_malloc
#define free ooz_free
#define assert(x) ((void)0)
#define __forceinline inline __attribute__((always_inline))

typedef unsigned char byte;
typedef unsigned char uint8;
typedef unsigned int uint32;
typedef unsigned long long uint64;
typedef signed long long int64;
typedef signed int int32;
typedef unsigned short uint16;
typedef signed short int16;
typedef unsigned int uint;

// ---- SSE2 subset -------------------------------------------------------------------------
// Load/store helpers take void* on purpose: ooz casts unaligned addresses to __m128i*, and a
// typed pointer would let clang assume 16-byte alignment for the memcpy (crash at -O1).
typedef long long ooz_v2i64 __attribute__((vector_size(16), aligned(16)));
typedef unsigned char ooz_v16u8 __attribute__((vector_size(16)));
typedef signed char ooz_v16s8 __attribute__((vector_size(16)));
typedef unsigned short ooz_v8u16 __attribute__((vector_size(16)));
typedef unsigned int ooz_v4u32 __attribute__((vector_size(16)));
typedef float ooz_v4f __attribute__((vector_size(16)));
#define __m128i ooz_v2i64
#define __m128 ooz_v4f
typedef struct { unsigned long long v; } ooz_m64;
#define __m64 ooz_m64
#define _MM_HINT_T0 0
#define _mm_prefetch(p, h) __builtin_prefetch((p))

static inline __m128i _mm_loadu_si128(const void *p) { __m128i r; memcpy(&r, p, 16); return r; }
static inline void _mm_storeu_si128(void *p, __m128i v) { memcpy(p, &v, 16); }
static inline __m128i _mm_loadl_epi64(const void *p) { __m128i r = {0, 0}; memcpy(&r, p, 8); return r; }
static inline void _mm_storel_epi64(void *p, __m128i v) { memcpy(p, &v, 8); }
static inline __m128 _mm_castsi128_ps(__m128i v) { return (__m128)v; }
static inline void _mm_storeh_pi(void *p, __m128 v) { memcpy(p, (const char *)&v + 8, 8); }
static inline __m128i _mm_add_epi8(__m128i a, __m128i b) { return (__m128i)((ooz_v16u8)a + (ooz_v16u8)b); }
static inline __m128i _mm_sub_epi8(__m128i a, __m128i b) { return (__m128i)((ooz_v16u8)a - (ooz_v16u8)b); }
static inline __m128i _mm_and_si128(__m128i a, __m128i b) { return a & b; }
static inline __m128i _mm_xor_si128(__m128i a, __m128i b) { return a ^ b; }
static inline __m128i _mm_cmpeq_epi8(__m128i a, __m128i b) { return (__m128i)((ooz_v16u8)a == (ooz_v16u8)b); }
static inline __m128i _mm_max_epu8(__m128i a, __m128i b) {
    ooz_v16u8 x = (ooz_v16u8)a, y = (ooz_v16u8)b;
    ooz_v16u8 r; for (int i = 0; i < 16; i++) r[i] = x[i] > y[i] ? x[i] : y[i];
    return (__m128i)r;
}
static inline int _mm_movemask_epi8(__m128i a) {
    ooz_v16u8 x = (ooz_v16u8)a; int m = 0;
    for (int i = 0; i < 16; i++) m |= ((x[i] >> 7) & 1) << i;
    return m;
}
static inline __m128i _mm_set1_epi8(char c) {
    ooz_v16u8 r; for (int i = 0; i < 16; i++) r[i] = (unsigned char)c; return (__m128i)r;
}
static inline __m128i _mm_set1_epi32(int c) {
    ooz_v4u32 r = {(unsigned)c, (unsigned)c, (unsigned)c, (unsigned)c}; return (__m128i)r;
}
static inline __m128i ooz_shuffle_epi32(__m128i a, int imm) {
    ooz_v4u32 x = (ooz_v4u32)a, r;
    for (int i = 0; i < 4; i++) r[i] = x[(imm >> (2 * i)) & 3];
    return (__m128i)r;
}
#define _mm_shuffle_epi32(a, imm) ooz_shuffle_epi32((a), (imm))
static inline __m128i ooz_slli_si128(__m128i a, int n) {   // byte shift towards higher lanes
    ooz_v16u8 x = (ooz_v16u8)a, r;
    for (int i = 0; i < 16; i++) r[i] = (i >= n) ? x[i - n] : 0;
    return (__m128i)r;
}
#define _mm_slli_si128(a, n) ooz_slli_si128((a), (n))
static inline __m128i _mm_srli_epi16(__m128i a, int n) {
    if (n > 15) return (__m128i){0, 0};
    return (__m128i)((ooz_v8u16)a >> (unsigned short)n);
}
static inline __m128i _mm_unpacklo_epi8(__m128i a, __m128i b) {
    ooz_v16u8 x = (ooz_v16u8)a, y = (ooz_v16u8)b, r;
    for (int i = 0; i < 8; i++) { r[2 * i] = x[i]; r[2 * i + 1] = y[i]; }
    return (__m128i)r;
}
static inline __m128i _mm_unpackhi_epi8(__m128i a, __m128i b) {
    ooz_v16u8 x = (ooz_v16u8)a, y = (ooz_v16u8)b, r;
    for (int i = 0; i < 8; i++) { r[2 * i] = x[8 + i]; r[2 * i + 1] = y[8 + i]; }
    return (__m128i)r;
}

// ---- MSVC bit intrinsics -----------------------------------------------------------------
#define _BitScanReverse ooz_BitScanReverse
#define _BitScanForward ooz_BitScanForward
#define _rotl ooz_rotl
static inline unsigned char _BitScanReverse(unsigned long *idx, uint32 m) {
    if (!m) return 0; *idx = 31 - __builtin_clz(m); return 1;
}
static inline unsigned char _BitScanForward(unsigned long *idx, uint32 m) {
    if (!m) return 0; *idx = __builtin_ctz(m); return 1;
}
static inline uint32 _rotl(uint32 v, int s) { s &= 31; return s ? (v << s) | (v >> (32 - s)) : v; }
#define _byteswap_ulong(x) __builtin_bswap32((uint32)(x))
#define _byteswap_uint64(x) __builtin_bswap64((uint64)(x))
#define _byteswap_ushort(x) __builtin_bswap16((uint16)(x))
