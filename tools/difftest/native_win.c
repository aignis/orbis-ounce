/* Native x86-64 side of the lifter differential test, ported from PS4Recomp
 * cmd/lifter-difftest-asm/harness/native_main.c (macOS + Rosetta 2) to Windows x64 (P-D37).
 *
 *   clang -O1 -I <harness dir> -DDT_SCRATCH_BASE=0x60000000ULL tools/difftest/native_win.c \
 *         out/difftest/native_tests_win.s -o out/difftest/native_dt.exe
 *   native_dt.exe native.bin [special]
 *
 * Differences from the original: VirtualAlloc at the fixed scratch address instead of mmap; a
 * vectored exception handler that resumes in nt_recover (restores the host stack saved by the
 * stub) instead of signals + siglongjmp; the stubs and the x87 helpers use the System V ABI
 * (sysv_abi); the 80-bit x87 registers are converted by hand (long double is 64-bit here). */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "harness.h"

#define SYSV __attribute__((sysv_abi))

__asm__(".text\n"
        ".globl dt_x87_load\n.p2align 4\ndt_x87_load:\n"
        "  fninit\n"
        "1:\n  testl %esi, %esi\n  jz 2f\n  fincstp\n  decl %esi\n  jmp 1b\n"
        "2:\n  testl %edx, %edx\n  jz 3f\n  fldl 56(%rdi)\n"
        "3:\n  fldl 48(%rdi)\n  fldl 40(%rdi)\n  fldl 32(%rdi)\n  fldl 24(%rdi)\n"
        "  fldl 16(%rdi)\n  fldl 8(%rdi)\n  fldl 0(%rdi)\n  fnclex\n  ret\n"
        ".globl dt_x87_save\n.p2align 4\ndt_x87_save:\n  fxsave (%rdi)\n  fninit\n  ret\n"
        /* resume point after a fault inside a test stub: back to the host frame the stub saved */
        ".globl nt_recover\n.p2align 4\nnt_recover:\n"
        "  movq _g_saved_rsp(%rip), %rsp\n  cld\n  vzeroupper\n  ldmxcsr _g_host_mxcsr(%rip)\n"
        "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbp\n  popq %rbx\n  ret\n");
SYSV void dt_x87_load(const double *st, unsigned k, int full);
SYSV void dt_x87_save(void *fx);
void nt_recover(void);

extern const uint64_t nt_count __asm__("_nt_count");
extern SYSV void (*const nt_table[])(DtState *) __asm__("_nt_table");
extern const uint64_t nt_regsets[][17] __asm__("_nt_regsets");

static double f80_to_double(const uint8_t *p) {
    uint64_t m; uint16_t se;
    memcpy(&m, p, 8); memcpy(&se, p + 8, 2);
    int sign = se >> 15, e = se & 0x7fff;
    double v;
    if (e == 0 && m == 0) v = 0.0;
    else if (e != 0 && !(m >> 63)) {
        /* unnormal / pseudo-infinity / pseudo-NaN: FLD m80 loads it unchanged, any use is an
         * invalid operation; modelled (as the lifter does) as the real indefinite */
        uint64_t u = 0xfff8000000000000ull; memcpy(&v, &u, 8); return v;
    } else if (e == 0x7fff) {
        if ((m << 1) == 0) v = __builtin_inf();
        else { uint64_t u = 0x7ff8000000000000ull | ((m >> 11) & 0x7ffffffffffffull); memcpy(&v, &u, 8); }
    } else v = __builtin_ldexp((double)m, e - 16383 - 63);   /* rounds to nearest */
    return sign ? -v : v;
}

static void dt_x87_unpack(const uint8_t *fx, DtState *st) {
    uint16_t fcw, fsw;
    memcpy(&fcw, fx, 2);
    memcpy(&fsw, fx + 2, 2);
    unsigned top = (fsw >> 11) & 7, ftw = fx[4];
    st->fcw = fcw;
    st->fsw = fsw;
    st->ftop = top;
    st->ftag = 0;
    for (int i = 0; i < 8; i++) {
        st->st[i] = 0;
        if (ftw >> ((top + i) & 7) & 1) {
            st->st[i] = f80_to_double(fx + 32 + 16 * i);
            st->ftag |= 1u << i;
        }
    }
}

static volatile LONG fault_code;
static LONG CALLBACK on_fault(EXCEPTION_POINTERS *ep) {
    DWORD c = ep->ExceptionRecord->ExceptionCode;
    if (c == DBG_PRINTEXCEPTION_C || c == 0x406D1388 /* thread name */) return EXCEPTION_CONTINUE_SEARCH;
    fault_code = (LONG)c;
    ep->ContextRecord->Rip = (DWORD64)(uintptr_t)nt_recover;
    ep->ContextRecord->EFlags &= ~0x400u;   /* DF = 0 */
    return EXCEPTION_CONTINUE_EXECUTION;
}

int main(int argc, char **argv) {
    int special = argc > 2 && atoi(argv[2]);
    uint8_t *scr = VirtualAlloc((void *)(uintptr_t)DT_SCRATCH_BASE, DT_SCRATCH_SIZE,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (scr != (uint8_t *)(uintptr_t)DT_SCRATCH_BASE) { fprintf(stderr, "VirtualAlloc at %llx failed\n",
                                                                (unsigned long long)DT_SCRATCH_BASE); return 1; }
    FILE *out = fopen(argv[1], "wb");
    if (!out) { perror("fopen"); return 1; }
    AddVectoredExceptionHandler(1, on_fault);
    unsigned faults = 0;
    for (unsigned t = 0; t < nt_count; t++) {
        for (unsigned k = 0; k < DT_TRIALS; k++) {
            DtResult res;
            memset(&res, 0, sizeof(res));
            memset(scr, 0, DT_SCRATCH_SIZE);
            dt_make_state(&res.st, scr, t, k, special, nt_regsets[t]);
            static uint8_t fx[512] __attribute__((aligned(16)));
            int full = res.st.ftag == 0xff;
            fault_code = 0;
            dt_x87_load(res.st.st, (res.st.ftop + 7 + full) & 7, full);
            nt_table[t](&res.st);
            if (fault_code == 0) {
                dt_x87_save(fx);
                dt_x87_unpack(fx, &res.st);
            } else {
                __asm__ volatile("fninit");
                res.status = (DWORD)fault_code == EXCEPTION_ILLEGAL_INSTRUCTION ? 1 : 2;
                faults++;
            }
            memcpy(res.mem, scr + (DT_MEM_TARGET - DT_SCRATCH_BASE) - 32, DT_MEM_WINDOW);
            fwrite(&res, sizeof(res), 1, out);
        }
    }
    fclose(out);
    fprintf(stderr, "native: %llu tests x %d trials, %u faults\n", (unsigned long long)nt_count, DT_TRIALS, faults);
    return 0;
}
