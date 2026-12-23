#include "lift_cpu_fault.h"
#include <stdlib.h>
#ifdef LIFT_PROFILE_ME2
#include <stdio.h>
#include "guest_context.h"
#endif
#ifdef __SWITCH__
#include <switch.h>
#endif
#if defined(__SWITCH__) && defined(LIFT_PROFILE_ME2)
extern void lift_me2_svc_exit_process(const char *kind) __attribute__((noreturn));
#endif

LiftCpuFault lift_cpu_first_fault;
unsigned lift_cpu_fault_state;

static unsigned copy_text(char *dst, unsigned cap, const char *src) {
    unsigned i = 0;
    if (!src) src = "";
    while (i + 1 < cap && src[i]) { dst[i] = src[i]; ++i; }
    dst[i] = 0;
    return src[i] != 0;
}

int lift_cpu_fault_snapshot(LiftCpuFault *out) {
    if (__atomic_load_n(&lift_cpu_fault_state, __ATOMIC_ACQUIRE) != 2) return 0;
    *out = lift_cpu_first_fault;
    return 1;
}

/* The optional sink observes the published RAM record. Recording and exit do
 * not depend on a sink or DIAG. The hosrun test sink writes this record to SD. */
__attribute__((weak)) void lift_cpu_fault_notify(const LiftCpuFault *fault) { (void)fault; }

static __attribute__((noreturn)) void fail(unsigned kind, uint64_t site, uint64_t function,
                                        const char *helper, const char *message, uint64_t host_return) {
    unsigned empty = 0;
    if (__atomic_compare_exchange_n(&lift_cpu_fault_state, &empty, 1, 0,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        LiftCpuFault *f = &lift_cpu_first_fault;
        f->version = 1; f->kind = kind; f->site = site;
        f->function = function; f->host_return = host_return;
        f->helper_truncated = copy_text(f->helper, sizeof f->helper, helper);
        f->message_truncated = copy_text(f->message, sizeof f->message, message);
#ifdef LIFT_PROFILE_ME2
        {
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            char cbuf[512];
            snprintf(cbuf, sizeof cbuf,
                     "[ME2_CPU_FAULT] kind=%u site=0x%llx function=0x%llx helper=%s message=%s host_return=0x%llx",
                     kind, (unsigned long long)site, (unsigned long long)function,
                     helper ? helper : "-", message ? message : "-",
                     (unsigned long long)host_return);
            fprintf(stderr, "%s\n", cbuf);
            fflush(stderr);
            if (me2_rlog_line) me2_rlog_line(cbuf);
        }
#endif
        __atomic_store_n(&lift_cpu_fault_state, 2, __ATOMIC_RELEASE);
        lift_cpu_fault_notify(f);
    } else {
        /* A second failing thread must not terminate the process before the
         * winning thread publishes the first record. No sink is awaited. */
        while (__atomic_load_n(&lift_cpu_fault_state, __ATOMIC_ACQUIRE) == 1) {
#ifdef __aarch64__
            __asm__ volatile("yield");
#endif
        }
    }
#ifdef __SWITCH__
#ifdef LIFT_PROFILE_ME2
    lift_me2_svc_exit_process("svcExitProcess:cpu_fault");
#else
    svcExitProcess();
#endif
#else
    _Exit(86);
#endif
    __builtin_unreachable(); // Both platform termination APIs have a noreturn contract.
}

void lift_cpu_unsupported_fault(uint64_t site, uint64_t function, const char *message,
                                uint64_t host_return) {
    fail(LIFT_CPU_UNSUPPORTED, site, function, "_recomp_unsupported_instruction", message, host_return);
}

void lift_cpu_helper_fault(const char *helper, uint64_t host_return) {
    fail(LIFT_CPU_INCOMPLETE_HELPER, 0, 0, helper, "runtime helper is not implemented", host_return);
}

#ifdef LIFT_PROFILE_ME2
static int32_t pcmp_elem(const uint8_t *p, int i, int is_word, int is_signed) {
    if (is_word) {
        uint16_t u = (uint16_t)p[i * 2] | ((uint16_t)p[i * 2 + 1] << 8);
        return is_signed ? (int32_t)(int16_t)u : (int32_t)u;
    }
    uint8_t u = p[i];
    return is_signed ? (int32_t)(int8_t)u : (int32_t)u;
}

/*
 * Exact Intel SDM VPCMPISTRI / VPCMPESTRI semantics.
 * Matches the lifted call site ABI in PS4Recomp output (e.g. _fn_0x2942e40, _fn_0x2942300):
 *   x0 = ctx (LiftGuestContext*)
 *   x1 = src (xmm2/m128 operand -> sets ZF on null/short length)
 *   x2 = dst (xmm1 operand       -> sets SF on null/short length)
 *   w3 = imm8
 */
static void pcmp_stri_common(LiftGuestContext *ctx, const uint8_t *src, const uint8_t *dst,
                             uint8_t imm8, int is_explicit) {
    const int is_word   = (imm8 & 0x01) != 0;
    const int is_signed = (imm8 & 0x02) != 0;
    const int agg       = (imm8 >> 2) & 0x03;
    const int polarity  = (imm8 >> 4) & 0x03;
    const int msb       = (imm8 & 0x40) != 0;
    const int n         = is_word ? 8 : 16;

    int32_t a[16], b[16];
    int a_len = n, b_len = n;
    for (int i = 0; i < n; ++i) {
        a[i] = pcmp_elem(dst, i, is_word, is_signed);
        b[i] = pcmp_elem(src, i, is_word, is_signed);
    }
    if (is_explicit) {
        int32_t ra = (int32_t)(uint32_t)ctx->rax;
        int32_t rb = (int32_t)(uint32_t)ctx->rdx;
        a_len = (ra < 0) ? ((ra <= -n) ? n : -ra) : ((ra > n) ? n : ra);
        b_len = (rb < 0) ? ((rb <= -n) ? n : -rb) : ((rb > n) ? n : rb);
    } else {
        for (int i = 0; i < n; ++i) {
            if (a[i] == 0 && a_len == n) a_len = i;
            if (b[i] == 0 && b_len == n) b_len = i;
        }
    }
    const int a_short = (a_len < n);
    const int b_short = (b_len < n);

    uint32_t int_res1 = 0;
    switch (agg) {
    case 0: /* equal any */
        for (int j = 0; j < b_len; ++j) {
            for (int i = 0; i < a_len; ++i) {
                if (a[i] == b[j]) { int_res1 |= (1u << j); break; }
            }
        }
        break;
    case 1: /* ranges */
        for (int j = 0; j < b_len; ++j) {
            for (int i = 0; i + 1 < a_len; i += 2) {
                if (b[j] >= a[i] && b[j] <= a[i + 1]) { int_res1 |= (1u << j); break; }
            }
        }
        break;
    case 2: /* equal each */
        for (int j = 0; j < n; ++j) {
            int va = (j < a_len);
            int vb = (j < b_len);
            if (va && vb) {
                if (a[j] == b[j]) int_res1 |= (1u << j);
            } else if (!va && !vb) {
                int_res1 |= (1u << j);
            }
        }
        break;
    case 3: /* equal ordered */
        for (int j = 0; j < n; ++j) {
            int match = 1;
            for (int i = 0; i < n - j; ++i) {
                if (i >= a_len) break;
                if (j + i >= b_len) { match = 0; break; }
                if (a[i] != b[j + i]) { match = 0; break; }
            }
            if (match) int_res1 |= (1u << j);
        }
        break;
    }

    const uint32_t full_mask = (1u << n) - 1u;
    uint32_t int_res2 = int_res1;
    switch (polarity) {
    case 0: /* positive */
    case 2: /* masked positive */
        int_res2 = int_res1 & full_mask;
        break;
    case 1: /* negative */
        int_res2 = (~int_res1) & full_mask;
        break;
    case 3: { /* masked negative: invert only valid src (b) lanes */
        uint32_t valid_b = (1u << b_len) - 1u;
        int_res2 = (int_res1 ^ valid_b) & full_mask;
        break;
    }
    }

    uint64_t idx;
    if (int_res2 == 0) {
        idx = (uint64_t)n;
    } else if (msb) {
        idx = (uint64_t)(31 - __builtin_clz(int_res2));
    } else {
        idx = (uint64_t)__builtin_ctz(int_res2);
    }

    ctx->rcx = idx;
    ctx->cf  = (int_res2 != 0) ? 1 : 0;
    ctx->zf  = b_short ? 1 : 0;
    ctx->sf  = a_short ? 1 : 0;
    ctx->of  = (uint8_t)(int_res2 & 1u);
    ctx->pf  = 0;
    ctx->af  = 0;
}

void _recomp_vpcmpistri(LiftGuestContext *ctx, const uint8_t *src, const uint8_t *dst, uint8_t imm8) {
    pcmp_stri_common(ctx, src, dst, imm8, 0);
}

void _recomp_vpcmpe_stri(LiftGuestContext *ctx, const uint8_t *src, const uint8_t *dst, uint8_t imm8) {
    pcmp_stri_common(ctx, src, dst, imm8, 1);
}
#endif
