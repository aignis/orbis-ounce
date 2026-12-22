/* Isolated-function test runtime for P-D1/P-D2.
 *
 * No shims, no stub table, no ignored symbols: it links only the runtime, the bridge and
 * the one extracted function under test. What it prints is the answer of that function.
 *
 *   test 1 (P-D1): _fn_0x423d0 returns RDI+8      (from the lifted listing)
 *   test 2 (P-D2): _fn_0x4934a0 stores S0 at [RDI+96] in guest memory
 */

#include <stdint.h>

#define UART_DR (*(volatile uint32_t *)0x09000000)
#define UART_FR (*(volatile uint32_t *)0x09000018)
#define GUEST_SIZE (64u * 1024u)

extern uint64_t call_guest_rdi(void *fn, uint64_t guest_base, uint64_t guest_sp, uint64_t arg);
extern uint64_t call_guest_rdi_s(void *fn, uint64_t guest_base, uint64_t guest_sp, uint64_t arg,
                                 uint32_t bits);
extern void _fn_0x423d0(void);
extern void _fn_0x4934a0(void);

static uint8_t guest[GUEST_SIZE] __attribute__((aligned(4096)));
static uint8_t guest_stack[32 * 1024] __attribute__((aligned(16)));
static int failures;

static void putc_uart(char c) {
    while (UART_FR & (1u << 5)) {
    }
    UART_DR = (uint32_t)(unsigned char)c;
}
static void puts_uart(const char *s) {
    while (*s) putc_uart(*s++);
}
static void puthex(uint64_t v) {
    static const char *d = "0123456789abcdef";
    puts_uart("0x");
    for (int i = 60; i >= 0; i -= 4) putc_uart(d[(v >> i) & 0xF]);
}

static void expect(const char *what, uint64_t got, uint64_t want) {
    puts_uart(what);
    puts_uart(": got ");
    puthex(got);
    puts_uart(" want ");
    puthex(want);
    if (got == want) {
        puts_uart("  PASS\n");
    } else {
        puts_uart("  FAIL\n");
        failures++;
    }
}

void main(void) {
    puts_uart("me1-sw2 isolated-function tests\n");

    /* P-D1: fn_0x423d0 = return RDI + 8, two independent inputs */
    uint64_t r1 = call_guest_rdi((void *)_fn_0x423d0, (uint64_t)guest, 0, 0x1000);
    expect("fn_0x423d0(0x1000)", r1, 0x1008);
    uint64_t r2 = call_guest_rdi((void *)_fn_0x423d0, (uint64_t)guest, 0, 0x20000);
    expect("fn_0x423d0(0x20000)", r2, 0x20008);

    /* P-D2: fn_0x4934a0 stores S0 (float) at guest[RDI+96] */
    const uint64_t arg = 0x400; /* inside the guest image */
    const uint32_t bits = 0x3FC00000u; /* 1.5f */
    puts_uart("test2: calling fn_0x4934a0...\n");
    uint64_t r3 = call_guest_rdi_s((void *)_fn_0x4934a0, (uint64_t)guest, 0, arg, bits);
    puts_uart("test2: returned\n");
    uint32_t stored;
    __builtin_memcpy(&stored, guest + arg + 96, sizeof(stored));
    expect("fn_0x4934a0 stored float", stored, bits);
    (void)r3;

    puts_uart(failures ? "RESULT: FAIL\n" : "RESULT: PASS\n");
    for (;;) {
        __asm__ volatile("nop");
    }
}

/* Entry point: set a real stack, then run main(). */
__attribute__((noreturn)) void _start(void) {
    /* Bare metal starts with FP/SIMD trapped; the guest code uses s0/s1 constantly. */
    __asm__ volatile(
        "mrs x0, cpacr_el1\n"
        "orr x0, x0, #(3 << 20)\n"
        "msr cpacr_el1, x0\n"
        "isb\n" ::: "x0");
    __asm__ volatile("mov sp, %0" ::"r"(guest_stack + sizeof(guest_stack)));
    __asm__ volatile("b main");
    __builtin_unreachable();
}
