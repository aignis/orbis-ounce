/* Minimal bare-metal ARM64 runtime for executing lifted PS4 code under QEMU.
 *
 * What it provides:
 *   - the guest memory image (zeroed; the entry path only needs stack + zeroed globals)
 *   - a guest stack with an ARGC/ARGV frame, as Orbis' crt expects
 *   - the shim dispatcher (_recomp_call_shim lives in trampoline.S and calls us)
 *   - UART logging so we can see which HLE functions the game asks for
 *
 * Register convention of the lifted code (from PS4Recomp):
 *   RAX-RDI -> x19-x25, R8-R15 -> x8-x15, x26 = guest RSP (offset), x27 = FS base,
 *   x28 = guest memory base.  x0-x7 are scratch.
 */

#include <stdint.h>

#define UART_DR (*(volatile uint32_t *)0x09000000)
#define UART_FR (*(volatile uint32_t *)0x09000018)

#define GUEST_SIZE (48u * 1024u * 1024u)
#define GUEST_SP_OFFSET 0x02F00000u /* inside the guest image */
#define MAX_HITS 48

typedef struct {
    const char *name;
    void *fn;
} shim_entry;

extern const shim_entry shim_table[];
extern const unsigned shim_table_len;

/* entry point of the game, and the assembly bridge into guest code */
extern void _fn_0x80(void);
extern uint64_t call_guest_entry(void *fn, uint64_t guest_base, uint64_t guest_sp, uint64_t fs_base);

static uint8_t guest[GUEST_SIZE] __attribute__((aligned(4096)));
static uint8_t tls_block[0x1000] __attribute__((aligned(16)));
static unsigned hits;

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

static void putdec(uint64_t v) {
    char buf[24];
    int i = 0;
    if (v == 0) {
        putc_uart('0');
        return;
    }
    while (v && i < (int)sizeof(buf)) {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0) putc_uart(buf[--i]);
}

/* Called from trampoline.S with x0 = shim pointer, x1 = guest call site. */
void host_shim_hit(const void *shim, uint64_t site) {
    if (hits >= MAX_HITS) return;
    hits++;
    const char *name = "?";
    for (unsigned i = 0; i < shim_table_len; i++) {
        if (shim_table[i].fn == shim) {
            name = shim_table[i].name;
            break;
        }
    }
    puts_uart("[hle] ");
    puts_uart(name);
    puts_uart(" @ ");
    puthex(site);
    puts_uart("\n");
}

/* Orbis crt expects the stack to hold argc/argv; build the narrowest frame that works. */
static void build_initial_stack(uint64_t sp, uint64_t guest_base) {
    uint64_t *stack = (uint64_t *)(void *)(guest + sp);
    uint64_t *arg0 = (uint64_t *)(void *)(guest + GUEST_SP_OFFSET - 0x200);
    arg0[0] = 0;            /* "MassEffect" would be nicer, but the crt only needs a C string */
    stack[0] = 1;           /* argc */
    stack[1] = (uint64_t)((uint8_t *)arg0 - guest); /* argv[0] */
    stack[2] = 0;           /* argv[1] = NULL */
    stack[3] = 0;           /* envp  = NULL */
    (void)guest_base;
}

void _start(void) {
    puts_uart("me1-sw2 runtime: entering lifted guest code at 0x80\n");
    build_initial_stack(GUEST_SP_OFFSET, (uint64_t)guest);

    uint64_t rax = call_guest_entry((void *)_fn_0x80, (uint64_t)guest, GUEST_SP_OFFSET,
                                    (uint64_t)tls_block);
    puts_uart("guest returned, RAX=");
    puthex(rax);
    puts_uart(" after ");
    putdec(hits);
    puts_uart(" HLE calls\n");
    for (;;) {
        __asm__ volatile("nop");
    }
}
