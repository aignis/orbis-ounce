/* P-D37: guest-facing side of the Oodle replacement, plus the mem* functions the ooz build
 * needs (the runtime itself had no memcpy/memset/memmove symbols). */
#include <stddef.h>
#include <stdint.h>

void me1_log(const char *s, uint64_t v);
long long me1_ooz_decompress(const unsigned char *src, size_t src_len, unsigned char *dst, size_t dst_len);

__attribute__((no_builtin("memcpy"))) void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *dd = d; const unsigned char *ss = s;
    while (n >= 8) { uint64_t v; __builtin_memcpy_inline(&v, ss, 8); __builtin_memcpy_inline(dd, &v, 8); dd += 8; ss += 8; n -= 8; }
    while (n--) *dd++ = *ss++;
    return d;
}
__attribute__((no_builtin("memmove"))) void *memmove(void *d, const void *s, size_t n) {
    unsigned char *dd = d; const unsigned char *ss = s;
    if (dd == ss || n == 0) return d;
    if (dd < ss || dd >= ss + n) return memcpy(d, s, n);
    while (n--) dd[n] = ss[n];
    return d;
}
__attribute__((no_builtin("memset"))) void *memset(void *d, int c, size_t n) {
    unsigned char *dd = d;
    while (n--) *dd++ = (unsigned char)c;
    return d;
}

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
            me1_log("[oodle] FAIL src=", src);
            me1_log("        src_len=", src_len);
            me1_log("        dst=", dst);
            me1_log("        dst_len=", dst_len);
        }
        return 0;
    }
    if (oodle_calls <= 4 || (oodle_calls & 1023) == 0) {
        /* FNV-1a of the output: compare with the host build (tests/hle/ooz_test.cpp) */
        uint64_t h = 1469598103934665603ull;
        for (uint64_t i = 0; i < (uint64_t)r; i++) h = (h ^ base[dst + i]) * 1099511628211ull;
        me1_log("[oodle] ok calls=", oodle_calls);
        me1_log("        len=", (uint64_t)r);
        me1_log("        fnv=", h);
        h = 1469598103934665603ull;
        for (uint64_t i = 0; i < src_len; i++) h = (h ^ base[src + i]) * 1099511628211ull;
        me1_log("        src_len=", src_len);
        me1_log("        src_fnv=", h);
    }
    return r;
}

/* Boot self-test: decode the embedded block into guest scratch memory and compare with the
 * hash of the host build's output (0x498bb57539ff089e, tests/hle/ooz_test.cpp). */
extern const unsigned char oodle_test_start[], oodle_test_end[];
static unsigned char selftest_buf[0x32dfc + 64];
void me1_oodle_selftest(void) {
    unsigned char *scratch = selftest_buf;
    size_t n = (size_t)(oodle_test_end - oodle_test_start);
    long long r = me1_ooz_decompress(oodle_test_start, n, scratch, 0x32dfc);
    uint64_t h = 1469598103934665603ull;
    for (long long i = 0; i < r; i++) h = (h ^ scratch[i]) * 1099511628211ull;
    me1_log(h == 0x498bb57539ff089eull ? "[oodle] selftest PASS fnv=" : "[oodle] selftest FAIL fnv=", h);
    if (h != 0x498bb57539ff089eull) {
        static const unsigned char ref_head[16] = {0x02,0,0,0,0x41,0,0x03,0,0,0,0x41,0x31,0,0x03,0,0};
        for (long long i = 0; i < r; i++) {
            /* report the first byte position where the output stops being plausible */
            if (i < 16 && scratch[i] != ref_head[i]) { me1_log("        head differs at ", (uint64_t)i); break; }
        }
        me1_log("        len=", (uint64_t)r);
    }
}
