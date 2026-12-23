/* Freestanding libm for the guest (P-D36).
 *
 * The math imports (sin, cos, pow, atan2, ...) used to fall through to `return 0` in
 * hle_dispatch. They return in XMM0, which the shim never wrote, so sin(x) returned x.
 * The trampoline now captures XMM0-XMM7 (call.args[22 + 2*i] = low 64 bits of XMMi) and
 * loads d0 from the activation-local result when result.fp_set is non-zero.
 *
 * Accuracy target: ~1 ulp-class double results on the reduced ranges (Taylor/atanh series
 * with argument reduction), more than enough for float callers. No errno, no exceptions.
 * Tested on the host against the system libm: tests/hle/libm_test.c. */
#include <stdint.h>
#include "hle_call.h"
#include "../switch/source/lift_hle_route.h"

#ifdef LIFT_PROFILE_ME2
extern uint8_t *guest;
#else
extern uint8_t guest[];
#endif

static double bits2d(uint64_t b) { double d; __builtin_memcpy(&d, &b, 8); return d; }
static uint64_t d2bits(double d) { uint64_t b; __builtin_memcpy(&b, &d, 8); return b; }
static float bits2f(uint32_t b) { float f; __builtin_memcpy(&f, &b, 4); return f; }
static uint32_t f2bits(float f) { uint32_t b; __builtin_memcpy(&b, &f, 4); return b; }

#define M_PI_    3.14159265358979323846
#define M_PI_2_  1.57079632679489661923
#define M_LN2_   0.69314718055994530942
#define M_LN10_  2.30258509299404568402

static int m_isnan(double x) { return x != x; }
static int m_isinf(double x) { return (d2bits(x) & 0x7fffffffffffffffull) == 0x7ff0000000000000ull; }
static double m_fabs(double x) { return bits2d(d2bits(x) & 0x7fffffffffffffffull); }

double mth_sqrt(double x) {
#if defined(__aarch64__)
    double r;
    __asm__("fsqrt %d0, %d1" : "=w"(r) : "w"(x));
    return r;
#else
    if (x <= 0) return x == 0 ? x : bits2d(0x7ff8000000000000ull);
    double r = x > 1 ? x : 1;
    for (int i = 0; i < 80; i++) r = 0.5 * (r + x / r);
    return r;
#endif
}
static double m_trunc(double x) {
    if (m_fabs(x) >= 4503599627370496.0 || m_isnan(x)) return x;   /* 2^52 */
    return (double)(int64_t)x;
}
static double m_floor(double x) { double t = m_trunc(x); return t > x ? t - 1 : t; }
static double m_round(double x) { return x < 0 ? -m_floor(-x + 0.5) : m_floor(x + 0.5); }

static double m_ldexp(double x, int n) {
    if (x == 0 || m_isnan(x) || m_isinf(x)) return x;
    while (n > 1000) { x *= 0x1p1000; n -= 1000; }
    while (n < -1000) { x *= 0x1p-1000; n += 1000; }
    /* 2^n as a double (n in [-1022, 1023]); subnormal tails handled by two steps */
    if (n < -1022) { x *= 0x1p-1022; n += 1022; }
    return x * bits2d((uint64_t)(n + 1023) << 52);
}
static double m_frexp(double x, int *e) {
    *e = 0;
    if (x == 0 || m_isnan(x) || m_isinf(x)) return x;
    uint64_t b = d2bits(x);
    int ex = (int)((b >> 52) & 0x7ff);
    if (ex == 0) { x *= 0x1p64; b = d2bits(x); ex = (int)((b >> 52) & 0x7ff) - 64; }
    *e = ex - 1022;
    return bits2d((b & 0x800fffffffffffffull) | (1022ull << 52));
}

/* sin/cos on |r| <= pi/4 */
static double k_sin(double r) {
    double r2 = r * r, t = r, s = r;
    for (int n = 1; n <= 10; n++) { t *= -r2 / ((2 * n) * (2 * n + 1)); s += t; }
    return s;
}
static double k_cos(double r) {
    double r2 = r * r, t = 1, s = 1;
    for (int n = 1; n <= 10; n++) { t *= -r2 / ((2 * n - 1) * (2 * n)); s += t; }
    return s;
}
/* x = k*pi/2 + r; returns r, *q = k mod 4 */
static double m_reduce(double x, int *q) {
    double k = m_round(x * (1.0 / M_PI_2_));
    /* pi/2 split in three parts for Cody-Waite reduction */
    const double p1 = 1.57079632673412561417e+00, p2 = 6.07710050650619224932e-11,
                 p3 = 2.02226624879595063154e-21;
    double r = ((x - k * p1) - k * p2) - k * p3;
    int64_t ki = (int64_t)k;
    *q = (int)(ki & 3);
    return r;
}
double mth_sin(double x) {
    if (m_isnan(x) || m_isinf(x)) return bits2d(0x7ff8000000000000ull);
    int q; double r = m_reduce(x, &q);
    switch (q) { case 0: return k_sin(r); case 1: return k_cos(r); case 2: return -k_sin(r); default: return -k_cos(r); }
}
double mth_cos(double x) {
    if (m_isnan(x) || m_isinf(x)) return bits2d(0x7ff8000000000000ull);
    int q; double r = m_reduce(x, &q);
    switch (q) { case 0: return k_cos(r); case 1: return -k_sin(r); case 2: return -k_cos(r); default: return k_sin(r); }
}
double mth_tan(double x) { return mth_sin(x) / mth_cos(x); }

/* atan on |x| <= tan(pi/12): series */
static double k_atan(double x) {
    double x2 = x * x, t = x, s = x;
    for (int n = 1; n <= 30; n++) { t *= -x2; s += t / (2 * n + 1); }
    return s;
}
double mth_atan(double x) {
    if (m_isnan(x)) return x;
    int neg = x < 0;
    if (neg) x = -x;
    double r, off = 0;
    int inv = 0;
    if (x > 1) { x = 1 / x; inv = 1; }
    /* atan(x) = pi/6 + atan((x - 1/sqrt3) / (1 + x/sqrt3)) for x > tan(pi/12) */
    const double t12 = 0.26794919243112270647, isq3 = 0.57735026918962576451;
    if (x > t12) { x = (x - isq3) / (1 + x * isq3); off = M_PI_ / 6; }
    r = off + k_atan(x);
    if (inv) r = M_PI_2_ - r;
    return neg ? -r : r;
}
double mth_atan2(double y, double x) {
    if (m_isnan(x) || m_isnan(y)) return x + y;
    if (x == 0) {
        if (y == 0) return (d2bits(x) >> 63) ? ((d2bits(y) >> 63) ? -M_PI_ : M_PI_) : y;
        return y > 0 ? M_PI_2_ : -M_PI_2_;
    }
    if (m_isinf(x) && m_isinf(y)) {
        double a = x > 0 ? M_PI_ / 4 : 3 * M_PI_ / 4;
        return y > 0 ? a : -a;
    }
    double a = mth_atan(y / x);
    if (x < 0) a += ((d2bits(y) >> 63) ? -M_PI_ : M_PI_);
    return a;
}
double mth_asin(double x) {
    if (x > 1 || x < -1) return bits2d(0x7ff8000000000000ull);
    return mth_atan2(x, mth_sqrt((1 - x) * (1 + x)));
}
double mth_acos(double x) {
    if (x > 1 || x < -1) return bits2d(0x7ff8000000000000ull);
    return mth_atan2(mth_sqrt((1 - x) * (1 + x)), x);
}

double mth_exp(double x) {
    if (m_isnan(x)) return x;
    if (x > 709.78) return bits2d(0x7ff0000000000000ull);
    if (x < -745.2) return 0;
    double k = m_round(x / M_LN2_);
    const double l1 = 6.93147180369123816490e-01, l2 = 1.90821492927058770002e-10;
    double r = (x - k * l1) - k * l2;            /* |r| <= ln2/2 */
    double t = 1, s = 1;
    for (int n = 1; n <= 18; n++) { t *= r / n; s += t; }
    return m_ldexp(s, (int)k);
}
double mth_log(double x) {
    if (m_isnan(x) || x < 0) return bits2d(0x7ff8000000000000ull);
    if (x == 0) return bits2d(0xfff0000000000000ull);
    if (m_isinf(x)) return x;
    int e;
    double m = m_frexp(x, &e);                    /* m in [0.5, 1) */
    if (m < 0.70710678118654752440) { m *= 2; e--; }
    double z = (m - 1) / (m + 1), z2 = z * z, t = z, s = z;
    for (int n = 1; n <= 30; n++) { t *= z2; s += t / (2 * n + 1); }
    return 2 * s + e * M_LN2_;
}
double mth_log10(double x) { return mth_log(x) / M_LN10_; }
double mth_pow(double x, double y) {
    if (y == 0) return 1;
    if (m_isnan(x) || m_isnan(y)) return x + y;
    if (x == 1) return 1;
    double yi = m_trunc(y);
    int y_int = yi == y, y_odd = y_int && m_fabs(y) < 9007199254740992.0 && ((int64_t)yi & 1);
    if (x == 0) {
        if (y < 0) return bits2d(0x7ff0000000000000ull | (y_odd ? (d2bits(x) & 0x8000000000000000ull) : 0));
        return y_odd ? x : 0;
    }
    if (x < 0) {
        if (!y_int) return bits2d(0x7ff8000000000000ull);
        double r = mth_exp(y * mth_log(-x));
        return y_odd ? -r : r;
    }
    /* small integer exponents exactly, like most libms do for common cases */
    if (y_int && m_fabs(y) <= 64) {
        double r = 1, b = x;
        int64_t n = (int64_t)m_fabs(y);
        while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
        return y < 0 ? 1 / r : r;
    }
    return mth_exp(y * mth_log(x));
}
double mth_fmod(double x, double y) {
    if (y == 0 || m_isnan(x) || m_isnan(y) || m_isinf(x)) return bits2d(0x7ff8000000000000ull);
    if (m_isinf(y)) return x;
    double ay = m_fabs(y), ax = m_fabs(x), r = ax;
    if (ax < ay) return x;
    /* long division by doubling: exact for representable values */
    while (r >= ay) {
        double d = ay;
        while (d * 2 <= r && d * 2 > d) d *= 2;
        r -= d;
    }
    return x < 0 ? -r : r;
}

/* decimal string -> double (strtod/atof/wcstod). wide: chars are 2 bytes. */
static double m_strtod(uint64_t s, int wide, uint64_t *endp, uint64_t gsize) {
#define CH(i) ((s + (uint64_t)(i) * (wide ? 2u : 1u) + (wide ? 2u : 1u) <= gsize) ? \
               (wide ? *(uint16_t *)(void *)(guest + s + (uint64_t)(i) * 2u) : guest[s + (uint64_t)(i)]) : 0u)
    uint64_t i = 0;
    while (CH(i) == ' ' || (CH(i) >= 9 && CH(i) <= 13)) i++;
    int neg = 0;
    if (CH(i) == '+' || CH(i) == '-') { neg = CH(i) == '-'; i++; }
    uint64_t start = i;
    double v = 0;
    int digits = 0, exp10 = 0;
    while (CH(i) >= '0' && CH(i) <= '9') { v = v * 10 + (CH(i) - '0'); i++; digits++; }
    if (CH(i) == '.') {
        i++;
        while (CH(i) >= '0' && CH(i) <= '9') { v = v * 10 + (CH(i) - '0'); exp10--; i++; digits++; }
    }
    if (!digits) { if (endp) *endp = s; return 0; }
    if ((CH(i) | 32) == 'e') {
        uint64_t j = i + 1;
        int eneg = 0, ev = 0, ed = 0;
        if (CH(j) == '+' || CH(j) == '-') { eneg = CH(j) == '-'; j++; }
        while (CH(j) >= '0' && CH(j) <= '9') { if (ev < 10000) ev = ev * 10 + (int)(CH(j) - '0'); j++; ed++; }
        if (ed) { exp10 += eneg ? -ev : ev; i = j; }
    }
    (void)start;
    if (exp10) {
        double p = 1, b = 10;
        int n = exp10 < 0 ? -exp10 : exp10;
        while (n) { if (n & 1) p *= b; b *= b; n >>= 1; }
        v = exp10 < 0 ? v / p : v * p;
    }
    if (endp) *endp = s + i * (wide ? 2u : 1u);
    return neg ? -v : v;
#undef CH
}

static int m_streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

unsigned me1_math_resolve(const char *name) {
    if (!name) return LIFT_OP_UNKNOWN;
    if (m_streq(name,"sin")) return LIFT_OP_sin;
    if (m_streq(name,"sinf")) return LIFT_OP_sinf;
    if (m_streq(name,"cos")) return LIFT_OP_cos;
    if (m_streq(name,"cosf")) return LIFT_OP_cosf;
    if (m_streq(name,"tan")) return LIFT_OP_tan;
    if (m_streq(name,"tanf")) return LIFT_OP_tanf;
    if (m_streq(name,"asin")) return LIFT_OP_asin;
    if (m_streq(name,"asinf")) return LIFT_OP_asinf;
    if (m_streq(name,"acos")) return LIFT_OP_acos;
    if (m_streq(name,"acosf")) return LIFT_OP_acosf;
    if (m_streq(name,"atan")) return LIFT_OP_atan;
    if (m_streq(name,"atanf")) return LIFT_OP_atanf;
    if (m_streq(name,"exp")) return LIFT_OP_exp;
    if (m_streq(name,"expf")) return LIFT_OP_expf;
    if (m_streq(name,"log")) return LIFT_OP_log;
    if (m_streq(name,"logf")) return LIFT_OP_logf;
    if (m_streq(name,"log10")) return LIFT_OP_log10;
    if (m_streq(name,"log10f")) return LIFT_OP_log10f;
    if (m_streq(name,"sqrt")) return LIFT_OP_sqrt;
    if (m_streq(name,"sqrtf")) return LIFT_OP_sqrtf;
    if (m_streq(name,"floor")) return LIFT_OP_floor;
    if (m_streq(name,"floorf")) return LIFT_OP_floorf;
    if (m_streq(name,"round")) return LIFT_OP_round;
    if (m_streq(name,"roundf")) return LIFT_OP_roundf;
    if (m_streq(name,"trunc")) return LIFT_OP_trunc;
    if (m_streq(name,"truncf")) return LIFT_OP_truncf;
    if (m_streq(name,"atan2")) return LIFT_OP_atan2;
    if (m_streq(name,"atan2f")) return LIFT_OP_atan2f;
    if (m_streq(name,"pow")) return LIFT_OP_pow;
    if (m_streq(name,"powf")) return LIFT_OP_powf;
    if (m_streq(name,"fmod")) return LIFT_OP_fmod;
    if (m_streq(name,"fmodf")) return LIFT_OP_fmodf;
    if (m_streq(name,"exp2f")) return LIFT_OP_exp2f;
    if (m_streq(name,"exp2")) return LIFT_OP_exp2;
    if (m_streq(name,"ceil")) return LIFT_OP_ceil;
    if (m_streq(name,"ceilf")) return LIFT_OP_ceilf;
    if (m_streq(name,"fabs")) return LIFT_OP_fabs;
    if (m_streq(name,"fabsf")) return LIFT_OP_fabsf;
    if (m_streq(name,"ldexp")) return LIFT_OP_ldexp;
    if (m_streq(name,"ldexpf")) return LIFT_OP_ldexpf;
    if (m_streq(name,"frexp")) return LIFT_OP_frexp;
    if (m_streq(name,"frexpf")) return LIFT_OP_frexpf;
    if (m_streq(name,"modf")) return LIFT_OP_modf;
    if (m_streq(name,"modff")) return LIFT_OP_modff;
    if (m_streq(name,"sincos")) return LIFT_OP_sincos;
    if (m_streq(name,"sincosf")) return LIFT_OP_sincosf;
    if (m_streq(name,"__isnanf")) return LIFT_OP___isnanf;
    if (m_streq(name,"__isfinitef")) return LIFT_OP___isfinitef;
    if (m_streq(name,"__isnan")) return LIFT_OP___isnan;
    if (m_streq(name,"__isfinite")) return LIFT_OP___isfinite;
    if (m_streq(name,"atof")) return LIFT_OP_atof;
    if (m_streq(name,"strtod")) return LIFT_OP_strtod;
    if (m_streq(name,"wcstod")) return LIFT_OP_wcstod;
    if (m_streq(name,"strtof")) return LIFT_OP_strtof;
    if (m_streq(name,"abs")) return LIFT_OP_abs;
    if (m_streq(name,"labs")) return LIFT_OP_labs;
    if (m_streq(name,"llabs")) return LIFT_OP_llabs;
    return LIFT_OP_UNKNOWN;
}

static uint32_t mth_fmodf_bits(uint32_t ux, uint32_t uy) {
    uint32_t ax = ux & 0x7fffffffu, ay = uy & 0x7fffffffu;
    if (ay == 0u || ax >= 0x7f800000u || ay > 0x7f800000u) return 0x7fc00000u;
    if (ax < ay) return ux;
    if (ax == ay) return ux & 0x80000000u;
    uint32_t ex = ax >> 23, ey = ay >> 23;
    if (ex != 0u && ey != 0u && (ex - ey) <= 24u) {
        double ax_d = (double)bits2f(ax), ay_d = (double)bits2f(ay);
        uint32_t q = (uint32_t)(ax_d / ay_d);
        double r = ax_d - (double)q * ay_d;
        if (r < 0.0) r += ay_d;
        else if (r >= ay_d) r -= ay_d;
        return (ux & 0x80000000u) | f2bits((float)r);
    }
    return f2bits((float)mth_fmod((double)bits2f(ux), (double)bits2f(uy)));
}

/* Returns 1 when `operation` is a math import it handled; *ret is the integer return (RAX). */
int me1_math_dispatch_op(unsigned operation, const uint64_t *a, uint64_t *ret, uint64_t gsize, LiftHleResult *result) {
    const uint64_t rdi = a[5], rsi = a[4];
    int is_f = 0;
    double r = 0;
    *ret = 0;
    switch (operation) {
    case LIFT_OP___isnanf:    *ret = ((uint32_t)a[22] & 0x7fffffffu) > 0x7f800000u; return 1;
    case LIFT_OP___isfinitef: *ret = ((uint32_t)a[22] & 0x7f800000u) != 0x7f800000u; return 1;
    case LIFT_OP___isnan:     *ret = (a[22] & 0x7fffffffffffffffull) > 0x7ff0000000000000ull; return 1;
    case LIFT_OP___isfinite:  *ret = (a[22] & 0x7ff0000000000000ull) != 0x7ff0000000000000ull; return 1;
    case LIFT_OP_fmodf:
        result->fp_bits = (uint64_t)mth_fmodf_bits((uint32_t)a[22], (uint32_t)a[24]);
        result->fp_set = 1;
        return 1;
    case LIFT_OP_fmod:   r = mth_fmod(bits2d(a[22]), bits2d(a[24])); goto out_d;
    case LIFT_OP_sin:    r = mth_sin(bits2d(a[22])); goto out_d;
    case LIFT_OP_sinf:   r = mth_sin((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_cos:    r = mth_cos(bits2d(a[22])); goto out_d;
    case LIFT_OP_cosf:   r = mth_cos((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_tan:    r = mth_tan(bits2d(a[22])); goto out_d;
    case LIFT_OP_tanf:   r = mth_tan((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_asin:   r = mth_asin(bits2d(a[22])); goto out_d;
    case LIFT_OP_asinf:  r = mth_asin((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_acos:   r = mth_acos(bits2d(a[22])); goto out_d;
    case LIFT_OP_acosf:  r = mth_acos((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_atan:   r = mth_atan(bits2d(a[22])); goto out_d;
    case LIFT_OP_atanf:  r = mth_atan((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_exp:    r = mth_exp(bits2d(a[22])); goto out_d;
    case LIFT_OP_expf:   r = mth_exp((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_log:    r = mth_log(bits2d(a[22])); goto out_d;
    case LIFT_OP_logf:   r = mth_log((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_log10:  r = mth_log10(bits2d(a[22])); goto out_d;
    case LIFT_OP_log10f: r = mth_log10((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_sqrt:   r = mth_sqrt(bits2d(a[22])); goto out_d;
    case LIFT_OP_sqrtf:  r = mth_sqrt((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_floor:  r = m_floor(bits2d(a[22])); goto out_d;
    case LIFT_OP_floorf: r = m_floor((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_round:  r = m_round(bits2d(a[22])); goto out_d;
    case LIFT_OP_roundf: r = m_round((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_trunc:  r = m_trunc(bits2d(a[22])); goto out_d;
    case LIFT_OP_truncf: r = m_trunc((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_atan2:  r = mth_atan2(bits2d(a[22]), bits2d(a[24])); goto out_d;
    case LIFT_OP_atan2f: r = mth_atan2((double)bits2f((uint32_t)a[22]), (double)bits2f((uint32_t)a[24])); is_f = 1; goto out_d;
    case LIFT_OP_pow:    r = mth_pow(bits2d(a[22]), bits2d(a[24])); goto out_d;
    case LIFT_OP_powf:   r = mth_pow((double)bits2f((uint32_t)a[22]), (double)bits2f((uint32_t)a[24])); is_f = 1; goto out_d;
    case LIFT_OP_exp2f:  r = mth_exp((double)bits2f((uint32_t)a[22]) * M_LN2_); is_f = 1; goto out_d;
    case LIFT_OP_exp2:   r = mth_exp(bits2d(a[22]) * M_LN2_); goto out_d;
    case LIFT_OP_ceil:   r = -m_floor(-bits2d(a[22])); goto out_d;
    case LIFT_OP_ceilf:  r = -m_floor(-(double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_fabs:   r = m_fabs(bits2d(a[22])); goto out_d;
    case LIFT_OP_fabsf:  r = m_fabs((double)bits2f((uint32_t)a[22])); is_f = 1; goto out_d;
    case LIFT_OP_ldexp:  r = m_ldexp(bits2d(a[22]), (int)(int32_t)rdi); goto out_d;
    case LIFT_OP_ldexpf: r = m_ldexp((double)bits2f((uint32_t)a[22]), (int)(int32_t)rdi); is_f = 1; goto out_d;
    case LIFT_OP_frexp:
    case LIFT_OP_frexpf: {
        int e;
        is_f = (operation == LIFT_OP_frexpf);
        r = m_frexp(is_f ? (double)bits2f((uint32_t)a[22]) : bits2d(a[22]), &e);
        if (rdi && rdi + 4 <= gsize) *(int32_t *)(void *)(guest + rdi) = e;
        goto out_d;
    }
    case LIFT_OP_modf:
    case LIFT_OP_modff: {
        is_f = (operation == LIFT_OP_modff);
        double v = is_f ? (double)bits2f((uint32_t)a[22]) : bits2d(a[22]), ip = m_trunc(v);
        if (rdi) {
            if (is_f && rdi + 4 <= gsize) *(uint32_t *)(void *)(guest + rdi) = f2bits((float)ip);
            if (!is_f && rdi + 8 <= gsize) *(uint64_t *)(void *)(guest + rdi) = d2bits(ip);
        }
        r = m_isinf(v) ? 0 : v - ip;
        goto out_d;
    }
    case LIFT_OP_sincos:
    case LIFT_OP_sincosf: {
        is_f = (operation == LIFT_OP_sincosf);
        double v = is_f ? (double)bits2f((uint32_t)a[22]) : bits2d(a[22]), s = mth_sin(v), c = mth_cos(v);
        if (is_f) {
            if (rdi && rdi + 4 <= gsize) *(uint32_t *)(void *)(guest + rdi) = f2bits((float)s);
            if (rsi && rsi + 4 <= gsize) *(uint32_t *)(void *)(guest + rsi) = f2bits((float)c);
        } else {
            if (rdi && rdi + 8 <= gsize) *(uint64_t *)(void *)(guest + rdi) = d2bits(s);
            if (rsi && rsi + 8 <= gsize) *(uint64_t *)(void *)(guest + rsi) = d2bits(c);
        }
        return 1;   /* void */
    }
    case LIFT_OP_atof: r = m_strtod(rdi, 0, 0, gsize); goto out_d;
    case LIFT_OP_strtod:
    case LIFT_OP_wcstod:
    case LIFT_OP_strtof: {
        uint64_t end = 0;
        r = m_strtod(rdi, operation == LIFT_OP_wcstod, &end, gsize);
        if (rsi && rsi + 8 <= gsize) *(uint64_t *)(void *)(guest + rsi) = end;
        if (operation == LIFT_OP_strtof) is_f = 1;
        goto out_d;
    }
    case LIFT_OP_abs:   { int32_t v = (int32_t)rdi; *ret = (uint32_t)(v < 0 ? -v : v); return 1; }
    case LIFT_OP_labs:
    case LIFT_OP_llabs: { int64_t v = (int64_t)rdi; *ret = (uint64_t)(v < 0 ? -v : v); return 1; }
    default:
        return 0;
    }
out_d:
    result->fp_bits = is_f ? (uint64_t)f2bits((float)r) : d2bits(r);
    result->fp_set = 1;
    return 1;
}

int me1_math_dispatch_frame(const char *name, const uint64_t *a, uint64_t *ret, uint64_t size, LiftHleResult *result) {
    return me1_math_dispatch_op(me1_math_resolve(name),a,ret,size,result);
}

/* Integer-only legacy C callers still have an activation-local result object. */
int me1_math_dispatch(const char *name,const uint64_t *a,uint64_t *ret,uint64_t size) {
    LiftHleResult local={0};return me1_math_dispatch_frame(name,a,ret,size,&local);
}
