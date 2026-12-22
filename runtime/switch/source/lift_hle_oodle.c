/* Switch-side platform layer for the real Oodle HLE (runtime/bare/ooz/ooz_glue.cpp).
 * Rewrites the guest-facing wrapper from runtime/bare/oodle_hle.c without its
 * memcpy/memmove/memset definitions (newlib provides them) and swaps me1_log for stdio. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

long long me1_ooz_decompress(const unsigned char *src, size_t src_len, unsigned char *dst, size_t dst_len);

/* ooz_glue.cpp is built with -DOOZ_HOST: it expects the embedder to supply these. */
void *ooz_malloc(size_t n) { return malloc(n); }
void ooz_free(void *p) { free(p); }

static void hle_log(const char *s, uint64_t v) { printf("%s0x%llx\n", s, (unsigned long long)v); }

static unsigned oodle_calls, oodle_fails;

int64_t me1_oodle_decompress_guest(uint64_t src, uint64_t src_len, uint64_t dst, uint64_t dst_len,
                                   unsigned char *base) {
    long long r = 0;
    if (src && dst && dst_len && src_len)
        r = me1_ooz_decompress(base + src, (size_t)src_len, base + dst, (size_t)dst_len);
    oodle_calls++;
    if (r <= 0) {
        oodle_fails++;
        if (oodle_fails <= 16) {
            hle_log("[oodle] FAIL src=", src);
            hle_log("        src_len=", src_len);
            hle_log("        dst=", dst);
            hle_log("        dst_len=", dst_len);
        }
        return 0;
    }
    if (oodle_calls <= 4 || (oodle_calls & 1023) == 0) {
        uint64_t h = 1469598103934665603ull;
        for (uint64_t i = 0; i < (uint64_t)r; i++) h = (h ^ base[dst + i]) * 1099511628211ull;
        hle_log("[oodle] ok calls=", oodle_calls);
        hle_log("        len=", (uint64_t)r);
        hle_log("        fnv=", h);
    }
    return r;
}
