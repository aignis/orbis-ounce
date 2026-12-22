/* arm64 side of the lifter differential test for QEMU virt bare metal (P-D37), ported from
 * PS4Recomp cmd/lifter-difftest-asm/harness/asm_main.c (macOS arm64 process).
 *
 * Runs every lifted test function lt_N from the same states as the native side and writes the
 * DtResult records to a host file through Arm semihosting. Memory: RAM 0x40000000-0x7FFFFFFF is
 * identity-mapped Normal WB (x28 = mem_base = 0, so lifted memory operands hit the scratch at
 * DT_SCRATCH_BASE directly); a fault in a test is caught by the vector in this file and the test
 * is recorded with status 2.
 *   qemu-system-aarch64 -M virt -cpu max -m 1024 -nographic \
 *       -semihosting-config enable=on,target=native -kernel asm_dt.elf      (writes asm.bin) */
#include <stddef.h>
#include <stdint.h>
#include "harness.h"

typedef struct { uint64_t lo, hi; } __attribute__((aligned(16))) xmm_reg_t;
typedef struct GuestContext {   /* layout prefix of pkg/runtime/core/recomp_context.h */
    uint64_t gpr[16], rip, fs_base, gs_base;
    uint8_t cf, zf, sf, of, pf, af, df;
    xmm_reg_t xmm[16], ymmh[16];
    double fpu_stack[8];
    int fpu_top;
    uint16_t fpu_cw, fpu_sw;
    uint32_t mxcsr;
    uint64_t mmx[8];
    uint8_t rest[4096];
} GuestContext;
_Static_assert(offsetof(GuestContext, mxcsr) == 0x2e8, "mxcsr");
_Static_assert(offsetof(GuestContext, mmx) == 0x2f0, "mmx");
_Static_assert(offsetof(GuestContext, fpu_stack) == 0x2a0, "fpu_stack");
_Static_assert(offsetof(GuestContext, fpu_top) == 0x2e0, "fpu_top");
_Static_assert(offsetof(GuestContext, fpu_cw) == 0x2e4, "fpu_cw");
_Static_assert(offsetof(GuestContext, fpu_sw) == 0x2e6, "fpu_sw");
_Static_assert(offsetof(GuestContext, zf) == 0x99, "zf");
_Static_assert(offsetof(GuestContext, sf) == 0x9a, "sf");
_Static_assert(offsetof(GuestContext, df) == 0x9e, "df");

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

/* exact ldexp for finite doubles (dt_make_state uses __builtin_ldexp with small exponents) */
double ldexp(double x, int e) {
    while (e > 0) { x *= 2.0; e--; }
    while (e < 0) { x *= 0.5; e++; }
    return x;
}

extern const uint64_t lt_count __asm__("_lt_count");
extern void (*const lt_table[])(DtState *, uint64_t fs_base) __asm__("_lt_table");
extern const uint64_t lt_regsets[][17] __asm__("_lt_regsets");

/* ---- semihosting ---- */
static int64_t sh(uint64_t op, void *blk) {
    register uint64_t x0 __asm__("x0") = op;
    register uint64_t x1 __asm__("x1") = (uint64_t)(uintptr_t)blk;
    __asm__ volatile("hlt #0xf000" : "+r"(x0) : "r"(x1) : "memory");
    return (int64_t)x0;
}
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static void sh_puts(const char *s) { sh(0x04, (void *)s); }
static void sh_hex(uint64_t v) {
    char b[19]; b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 16; i++) b[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    b[18] = 0; sh_puts(b);
}

/* ---- MMU (same mapping as runtime/bare/pd3_entry.c) ---- */
static unsigned long l1[512] __attribute__((aligned(4096)));
static void mmu_enable(void) {
    for (int i = 0; i < 512; i++) l1[i] = 0;
    l1[0] = 0x00000000UL | 0x1UL | (1UL << 2) | (1UL << 10);      /* Device (UART) */
    l1[1] = 0x40000000UL | 0x1UL | (1UL << 10) | (3UL << 8);      /* Normal WB */
    unsigned long mair = 0xFFUL, tcr = 25UL | (1UL << 8) | (1UL << 10) | (3UL << 12) | (1UL << 23);
    __asm__ volatile("msr mair_el1, %0" ::"r"(mair));
    __asm__ volatile("msr tcr_el1, %0" ::"r"(tcr));
    __asm__ volatile("msr ttbr0_el1, %0" ::"r"((unsigned long)l1));
    __asm__ volatile("dsb sy\nisb\ntlbi vmalle1\ndsb sy\nisb");
    unsigned long sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= 1UL | (1UL << 2) | (1UL << 12);
    sctlr &= ~(1UL << 1);
    __asm__ volatile("msr sctlr_el1, %0\nisb" ::"r"(sctlr));
}

/* ---- fault recovery: the vector returns into dt_recover with the frame saved by dt_run ---- */
uint64_t dt_saved_sp, dt_fault_esr, dt_fault_elr;
void dt_run(void (*fn)(DtState *, uint64_t), DtState *st, uint64_t fs);   /* returns 0 normally */
__asm__(".text\n.globl dt_run\n.p2align 2\ndt_run:\n"
        "  stp x29, x30, [sp, #-96]!\n  stp x19, x20, [sp, #16]\n  stp x21, x22, [sp, #32]\n"
        "  stp x23, x24, [sp, #48]\n  stp x25, x26, [sp, #64]\n  stp x27, x28, [sp, #80]\n"
        "  mov x3, sp\n  adrp x4, dt_saved_sp\n  str x3, [x4, :lo12:dt_saved_sp]\n"
        "  mov x16, x0\n  mov x0, x1\n  mov x1, x2\n  blr x16\n"
        "dt_recover:\n"
        "  adrp x4, dt_saved_sp\n  ldr x3, [x4, :lo12:dt_saved_sp]\n  mov sp, x3\n"
        "  ldp x19, x20, [sp, #16]\n  ldp x21, x22, [sp, #32]\n  ldp x23, x24, [sp, #48]\n"
        "  ldp x25, x26, [sp, #64]\n  ldp x27, x28, [sp, #80]\n  ldp x29, x30, [sp], #96\n"
        "  msr fpcr, xzr\n  ret\n"
        /* vector table: every entry records ESR/ELR and erets into dt_recover */
        ".p2align 11\n.globl dt_vectors\ndt_vectors:\n"
        ".rept 16\n"
        "  mrs x0, esr_el1\n  adrp x1, dt_fault_esr\n  str x0, [x1, :lo12:dt_fault_esr]\n"
        "  mrs x0, elr_el1\n  adrp x1, dt_fault_elr\n  str x0, [x1, :lo12:dt_fault_elr]\n"
        "  adr x0, dt_recover\n  msr elr_el1, x0\n  mov x0, #0x3c5\n  msr spsr_el1, x0\n  eret\n"
        "  .p2align 7\n"
        ".endr\n");

__attribute__((used)) uint64_t stack_mem[0x10000] __attribute__((aligned(16)));
__attribute__((naked, noreturn)) void _start(void) {
    __asm__ volatile("adrp x0, stack_mem\n add x0, x0, :lo12:stack_mem\n add x0, x0, #0x80000\n mov sp, x0\n"
                     "mrs x0, cpacr_el1\n orr x0, x0, #(3 << 20)\n msr cpacr_el1, x0\n isb\n"
                     "adrp x0, dt_vectors\n add x0, x0, :lo12:dt_vectors\n msr vbar_el1, x0\n isb\n"
                     "b main\n");
}

static GuestContext ctx;
static DtResult res;
static DtState st;

int main(void) {
    mmu_enable();
    uint8_t *scr = (uint8_t *)(uintptr_t)DT_SCRATCH_BASE;
    const char *path = "out/difftest/asm.bin";
    uint64_t ob[3] = {(uint64_t)(uintptr_t)path, 5 /* "wb" */, slen(path)};
    int64_t fd = sh(0x01, ob);
    if (fd < 0) { sh_puts("cannot open out/difftest/asm.bin\n"); goto done; }
    uint64_t faults = 0;
    for (unsigned t = 0; t < lt_count; t++) {
        for (unsigned k = 0; k < DT_TRIALS; k++) {
            memset(&res, 0, sizeof(res));
            memset(scr, 0, DT_SCRATCH_SIZE);
            dt_make_state(&res.st, scr, t, k, 0, lt_regsets[t]);
            memset(&ctx, 0, sizeof(ctx));
            ctx.mxcsr = res.st.mxcsr;
            ctx.fpu_cw = res.st.fcw;
            ctx.df = (uint8_t)(res.st.flags >> 10 & 1);
            ctx.fpu_top = (int)res.st.ftop;
            for (int i = 0; i < 8; i++) ctx.fpu_stack[(res.st.ftop + i) & 7] = res.st.st[i];
            GuestContext *cp = &ctx;
            memcpy(scr + (DT_FAKE_TCB - DT_SCRATCH_BASE) + 0x70, &cp, sizeof(cp));
            memcpy(&st, &res.st, sizeof(st));
            dt_fault_esr = 0;
            dt_run(lt_table[t], &st, DT_FAKE_TCB);
            if (dt_fault_esr == 0) {
                memcpy(&res.st, &st, sizeof(st));
                res.st.mxcsr = ctx.mxcsr;
                res.st.flags = (res.st.flags & ~0x400ULL) | (uint64_t)(ctx.df & 1) << 10;
                unsigned top = (unsigned)ctx.fpu_top & 7;
                res.st.ftop = top;
                for (int i = 0; i < 8; i++) res.st.st[i] = ctx.fpu_stack[(top + i) & 7];
                res.st.fcw = ctx.fpu_cw;
                res.st.fsw = (uint16_t)((ctx.fpu_sw & ~0x3800) | (top << 11));
                res.st.ftag = 0xff;
            } else {
                res.status = (dt_fault_esr >> 26) == 0 ? 1 : 2;   /* EC 0 = undefined instruction */
                faults++;
            }
            memcpy(res.mem, scr + (DT_MEM_TARGET - DT_SCRATCH_BASE) - 32, DT_MEM_WINDOW);
            uint64_t wb[3] = {(uint64_t)fd, (uint64_t)(uintptr_t)&res, sizeof(res)};
            sh(0x05, wb);
        }
        if ((t & 511) == 0) { sh_puts("asm: test "); sh_hex(t); sh_puts("\n"); }
    }
    uint64_t cb[1] = {(uint64_t)fd};
    sh(0x02, cb);
    sh_puts("asm: done, faults="); sh_hex(faults); sh_puts("\n");
done:;
    uint64_t ex[2] = {0x20026, 0};   /* ADP_Stopped_ApplicationExit */
    sh(0x18, ex);
    for (;;) __asm__ volatile("wfi");
}
