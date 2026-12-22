/* P-D3: enter the real game entry (_fn_0x80) with Codex's verified guest image.
 *
 * Contract followed (docs/08-guest-image-package.md):
 *   - copy image.bin at the host base that goes into x28
 *   - host base must also cover the stack and the TCB
 *   - patch every import slot with the address of a stub (observable crossing)
 *   - TLS: FS in x27, relative to x28; the context pointer lives at [x28+x27+0x70]
 *   - entry offset 128 -> _fn_0x80, never the original x86 code
 *   - RDI carries the argument block, not only RSP (Codex, chat)
 *
 * Argument block layout, from the lifted listing of _fn_0x80:
 *   ldr w14, [RDI]      -> argc (u32 at +0)
 *   RDI + 8             -> argv pointer
 * and RSI (x23) is kept as `argp` and later moved into RDI for the second call.
 */

#include <stdint.h>
#include "hle_call.h"

typedef struct {
    uint64_t vaddr;
    uint32_t type;
    void (*fn)(void);
    const char *name;
} import_slot;

extern const import_slot import_slots[];
extern const unsigned import_slots_len;

extern const uint8_t me1_image_start[];
extern const uint8_t me1_image_end[];

typedef struct {
    const char *name;
    void *fn;
} shim_entry;
extern const shim_entry shim_table[];
extern const unsigned shim_table_len;

extern const char *me1_name_for(uint64_t site);
void me1_threads_init(uint8_t *guest, uint64_t tls_base);
void me1_yield(void);
int me1_thread_create(uint64_t fn, uint64_t arg);
int me1_thread_join(int idx);
int me1_thread_detach(int idx);
int me1_thread_count(void);
int me1_current_slot(void);
void me1_thread_diag(void);
extern uint64_t me1_identity_for(uint64_t slot_vaddr);
extern uint64_t hle_dispatch(const char *name, const uint64_t *args);
#include "import_map.h"
#include "dispatch_functions.h"
typedef struct { uint64_t vaddr; const char *name; } obj_slot;
extern const obj_slot me1_object_slots[];
extern const unsigned me1_object_slot_count;

/* P-D4: the entry reaches these sites through the generic unresolved-import shim.
 * They are the crt's _init_env and atexit (plus __cxa_atexit), each with one relocation. */
#define SITE_INIT_ENV 0x1cf6380ull
#define SITE_ATEXIT 0x1cf6390ull

static uint64_t atexit_callbacks[8];
static unsigned atexit_count;

extern void _fn_0x80(void);
extern uint64_t call_guest_prologue(void *fn, uint64_t guest_base, uint64_t guest_sp,
                                    uint64_t fs_base, uint64_t rdi, uint64_t rsi);

#define UART_DR (*(volatile uint32_t *)0x09000000)
#define UART_FR (*(volatile uint32_t *)0x09000018)

#define GUEST_SIZE (3584u * 1024u * 1024u) /* 3.5 GB window (r89: 2 GB in P-D36, 1 GB in P-D35) */
#define ARGS_OFF 0x02F00000u   /* argument block */
#define STACK_OFF 0x02FB0000u  /* guest stack */
#define TLS_OFF 0x02FEF000u    /* TCB / TLS */
#define MAX_HITS 100000000u  /* hard stop only */
#define LOG_HITS 600u       /* how many crossings are printed */

uint8_t guest[GUEST_SIZE] __attribute__((aligned(4096)));
uint8_t host_stack[64 * 1024] __attribute__((aligned(16)));
static unsigned hits;
static unsigned printed_crossings;
/* First time each shim name is seen, log it: names that appear late are the interesting
 * ones (a blocking subsystem showing up after millions of crossings). */
static const char *first_seen[600];
/* Ring buffer of the last crossings: printed by the fault handler so the cause of a crash
 * is visible without guessing (name, site and guest return address). */
#define RING 8
static const char *ring_names[RING];
static uint64_t ring_sites[RING], ring_grets[RING];
static unsigned ring_pos;
static unsigned first_seen_count;
const char *last_shim_name;

static void putc_uart(char c) {
    /* Bounded wait: if the UART stops accepting bytes (FIFO never drains), a free-running
     * loop here would consume the whole CPU - observed as 99% of the tail traces sitting in
     * this loop and the game appearing frozen. Drop the character instead. */
    for (unsigned spin = 0; spin < 200000u && (UART_FR & (1u << 5)); spin++) {
    }
    UART_DR = (uint32_t)(unsigned char)c;
}
static void puts_uart(const char *s) {
    while (*s) putc_uart(*s++);
}
void me1_puts(const char *s) { puts_uart(s); }

static void puthex(uint64_t v) {
    static const char *d = "0123456789abcdef";
    puts_uart("0x");
    for (int i = 60; i >= 0; i -= 4) putc_uart(d[(v >> i) & 0xF]);
}
static void putdec(uint64_t v) {
    char b[24];
    int i = 0;
    if (!v) {
        putc_uart('0');
        return;
    }
    while (v && i < 24) {
        b[i++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (i) putc_uart(b[--i]);
}

/* Called by trampoline.S with x0 = shim pointer, x1 = call site. */
/* Mid-function probes (runtime/bare/probe.S, tools/probe_at.py). frame[i] = x<i>; the
 * x86 registers live in RAX=x19 RBX=x20 RCX=x21 RDX=x22 RSI=x23 RDI=x24 RBP=x25 RSP=x26,
 * R8..R15 = x8..x15, guest base = x28. */
static void probe_wstr(uint64_t g) {
    puts_uart("\"");
    for (unsigned i = 0; i < 96 && g + i * 2 + 2 <= GUEST_SIZE; i++) {
        uint16_t c = *(uint16_t *)(void *)(guest + g + i * 2);
        if (!c) break;
        putc_uart((c >= 32 && c < 127) ? (char)c : '?');
    }
    puts_uart("\"");
}
void me1_probe(uint64_t id, const uint64_t *f) {
    static unsigned count[64];
    if (id < 64 && count[id]++ >= 24) return;
    static const char *nm[16] = {"RAX","RBX","RCX","RDX","RSI","RDI","RBP","RSP",
                                 "R8","R9","R10","R11","R12","R13","R14","R15"};
    static const unsigned rx[16] = {19,20,21,22,23,24,25,26,8,9,10,11,12,13,14,15};
    puts_uart("[probe "); putdec(id); puts_uart("]");
    for (int i = 0; i < 16; i++) {
        puts_uart(" "); puts_uart(nm[i]); puts_uart("="); puthex(f[rx[i]]);
    }
    puts_uart("\n");
    if (id == 3) {   /* 0x8e932d: operator<<(FArchive&, FShaderType*&) after Ar << FName */
        uint64_t rbp = f[25], ar = f[20];
        puts_uart("   fname@rbp-0x28=");
        if (rbp >= 0x28 && rbp < GUEST_SIZE) puthex(*(uint64_t *)(void *)(guest + rbp - 0x28));
        if (ar + 0x20 <= GUEST_SIZE) {
            puts_uart(" ar.vt="); puthex(*(uint64_t *)(void *)(guest + ar));
            uint64_t vt = *(uint64_t *)(void *)(guest + ar);
            if (vt + 0x40 <= GUEST_SIZE) { puts_uart(" ar.vt[7]="); puthex(*(uint64_t *)(void *)(guest + vt + 0x38)); }
        }
        puts_uart("\n");
        if (count[3] == 1) {
            uint64_t el = *(uint64_t *)(void *)(guest + 0x2747bd0u);
            puts_uart("   N2T elems="); puthex(el);
            puts_uart(" num="); puthex(*(uint32_t *)(void *)(guest + 0x2747bd8u));
            puts_uart(" hashsize="); puthex(*(uint32_t *)(void *)(guest + 0x2747c18u));
            puts_uart("\n   raw 2747b80:");
            for (int q = 0; q < 20; q++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + 0x2747b80u + 8u * q)); }
            puts_uart("\n   GNames tables:");
            for (int q = 0; q < 8; q++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + 0x263cea0u + 8u * q)); }
            puts_uart("\n");
            for (int e = 0; e < 10 && el + 24u * e + 24 <= GUEST_SIZE; e++) {
                puts_uart("   n2t key="); puthex(*(uint64_t *)(void *)(guest + el + 24u * e));
                puts_uart(" type="); puthex(*(uint64_t *)(void *)(guest + el + 24u * e + 8));
                puts_uart("\n");
            }
        }
    }
    if (id == 2) {   /* 0x13c7cb0: global shader map lookup, map in R15, FShaderType* in RBX */
        uint64_t map = f[15];
        if (map + 0x50 <= GUEST_SIZE) {
            puts_uart("   shadermap Num="); puthex(*(uint32_t *)(void *)(guest + map + 0x8));
            puts_uart(" HashSize="); puthex(*(uint32_t *)(void *)(guest + map + 0x48));
            puts_uart(" type="); puthex(f[20]);
            puts_uart("\n");
            if (count[2] == 1) {
                uint64_t t = f[20];
                puts_uart("   type obj:");
                for (int q = 0; q < 10 && t + 8u * q + 8 <= GUEST_SIZE; q++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + t + 8u * q)); }
                puts_uart("\n");
                uint64_t el = *(uint64_t *)(void *)(guest + map);
                for (int e = 0; e < 12; e++) {
                    uint64_t k = *(uint64_t *)(void *)(guest + el + 24u * e);
                    puts_uart("   key "); puthex(k);
                    puts_uart(" v="); puthex(*(uint64_t *)(void *)(guest + el + 24u * e + 8));
                    puts_uart("\n");
                }
            }
        }
    }
    if (id == 1) {   /* 0x6bc729: GConfig TMap find, hash in ECX, key in R13, map in RDI */
        uint64_t map = f[24];
        puts_uart("   key="); probe_wstr(f[13]);
        puts_uart(" hash=0x"); puthex(f[21] & 0xffffffffu);
        if (map + 0x50 <= GUEST_SIZE) {
            puts_uart(" HashSize="); puthex(*(uint32_t *)(void *)(guest + map + 0x48));
            puts_uart(" Num?="); puthex(*(uint32_t *)(void *)(guest + map + 0x8));
        }
        puts_uart("\n");
        if (count[1] == 1 && map + 0x50 <= GUEST_SIZE) {
            uint64_t elems = *(uint64_t *)(void *)(guest + map);
            uint64_t hp = *(uint64_t *)(void *)(guest + map + 0x40);
            uint64_t buckets = hp ? hp : map + 0x38;
            uint32_t hs = *(uint32_t *)(void *)(guest + map + 0x48);
            puts_uart("   elems="); puthex(elems); puts_uart(" buckets@"); puthex(buckets); puts_uart("\n");
            for (uint32_t b = 0; b < hs && b < 32; b++) {
                puts_uart("   bucket "); putdec(b); puts_uart(" -> ");
                puthex(*(uint32_t *)(void *)(guest + buckets + 4u * b)); puts_uart("\n");
            }
            for (uint32_t e = 0; e < 20; e++) {
                uint64_t el = elems + (uint64_t)e * 0x88u;
                if (el + 0x88 > GUEST_SIZE) break;
                puts_uart("   elem "); putdec(e); puts_uart(" next=");
                puthex(*(uint32_t *)(void *)(guest + el + 0x80));
                puts_uart(" hidx="); puthex(*(uint32_t *)(void *)(guest + el + 0x84));
                puts_uart(" key=");
                probe_wstr(*(uint64_t *)(void *)(guest + el));
                puts_uart(" raw:");
                for (int q = 0; q < 4; q++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + el + 8u * q)); }
                {
                    uint64_t kp = *(uint64_t *)(void *)(guest + el);
                    if (kp && kp + 16 <= GUEST_SIZE) {
                        puts_uart(" @kp:");
                        for (int q = 0; q < 2; q++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + kp + 8u * q)); }
                    }
                }
                puts_uart("\n");
            }
        }
    }
}
static unsigned null_src_reports;
/* Trace window: libc_shims sets this to N and the next N crossings are printed. */
unsigned me1_trace_budget;
static void sym_host(uint64_t pc);
static uint64_t diag_pc;
static uint64_t diag_tick;
static unsigned diag_pending;
uint64_t diag_memcpy_bins[5];
uint64_t diag_memcpy_total;
void me1_memcpy_note(uint64_t n) {
    unsigned b = n < 16 ? 0 : n < 64 ? 1 : n < 256 ? 2 : n < 4096 ? 3 : 4;
    diag_memcpy_bins[b]++;
    diag_memcpy_total++;
}
static int str_eq_pd(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
/* Per-thread HLE statistics (diagnostic only, no behaviour change). Counts crossings per
 * (thread slot, import), notes errors from sce* calls, and remembers which import each
 * thread is currently inside (a thread parked in a wait shows up as in=<name>). Reported
 * with the 250k-crossing [prof] window as [thrprof] lines. */
#define HS_SLOTS 64   /* slot+1; index 0 = main thread (slot -1) */
#define HS_TAB 1024
typedef struct { const char *name; unsigned slot; unsigned n, errs; uint64_t lastret; } HsEnt;
static HsEnt hs_tab[HS_TAB];
static const char *hs_in[HS_SLOTS];
static uint64_t hs_in_gret[HS_SLOTS], hs_in_hits[HS_SLOTS];
static const char *hs_last[HS_SLOTS];
static uint64_t hs_last_gret[HS_SLOTS];
static unsigned hs_err_logged;
static unsigned hs_idx(int slot) { unsigned s = (unsigned)(slot + 1); return s < HS_SLOTS ? s : HS_SLOTS - 1; }
static void hs_enter(int slot, const char *name, uint64_t gret, unsigned hn) {
    unsigned s = hs_idx(slot);
    hs_in[s] = name; hs_in_gret[s] = gret; hs_in_hits[s] = hn;
    hs_last[s] = name; hs_last_gret[s] = gret;
}
static void hs_leave(int slot, const char *name, uint64_t ret) {
    unsigned s = hs_idx(slot);
    hs_in[s] = 0;
    unsigned h = (unsigned)((((uintptr_t)name >> 3) * 2654435761u) + s * 40503u) & (HS_TAB - 1);
    HsEnt *e = 0;
    for (unsigned k = 0; k < HS_TAB; k++, h = (h + 1) & (HS_TAB - 1)) {
        if (hs_tab[h].name == name && hs_tab[h].slot == s) { e = &hs_tab[h]; break; }
        if (!hs_tab[h].name) { e = &hs_tab[h]; e->name = name; e->slot = s; break; }
    }
    if (!e) return;
    e->n++; e->lastret = ret;
    if (name && name[0] == 's' && name[1] == 'c' && name[2] == 'e' &&
        ((ret >> 32) == 0 || (ret >> 32) == 0xffffffffu) && (int32_t)ret < 0) {   /* 64-bit counters are not errors */
        if (e->errs++ < 2 && hs_err_logged < 200) {
            hs_err_logged++;
            puts_uart("[hleerr] slot="); putdec((uint64_t)s - 1u); puts_uart(" "); puts_uart(name);
            puts_uart(" ret=0x"); puthex(ret); puts_uart("\n");
        }
    }
}
static void hs_report(void) {
    for (unsigned s = 0; s < HS_SLOTS; s++) {
        unsigned tot = 0;
        for (unsigned k = 0; k < HS_TAB; k++) if (hs_tab[k].name && hs_tab[k].slot == s) tot += hs_tab[k].n;
        if (!tot && !hs_in[s]) continue;
        puts_uart("[thrprof] slot="); putdec(s == 0 ? 0xffffu : (uint64_t)s - 1u);
        puts_uart(" calls="); putdec(tot);
        puts_uart(" in="); puts_uart(hs_in[s] ? hs_in[s] : "-");
        if (hs_in[s]) { puts_uart(" since_hit="); putdec(hs_in_hits[s]); puts_uart(" gret=0x"); puthex(hs_in_gret[s]); }
        puts_uart(" last="); puts_uart(hs_last[s] ? hs_last[s] : "-");
        puts_uart(" lgret=0x"); puthex(hs_last_gret[s]);
        puts_uart(" top:");
        for (int t = 0; t < 6; t++) {
            unsigned best = 0, bi = 0;
            for (unsigned k = 0; k < HS_TAB; k++)
                if (hs_tab[k].name && hs_tab[k].slot == s && hs_tab[k].n > best) { best = hs_tab[k].n; bi = k; }
            if (!best) break;
            puts_uart(" "); puts_uart(hs_tab[bi].name); puts_uart("="); putdec(best);
            if (hs_tab[bi].errs) { puts_uart("(err="); putdec(hs_tab[bi].errs); puts_uart(" last=0x"); puthex(hs_tab[bi].lastret); puts_uart(")"); }
            hs_tab[bi].n = 0;
        }
        for (unsigned k = 0; k < HS_TAB; k++)
            if (hs_tab[k].name && hs_tab[k].slot == s) hs_tab[k].n = 0;
        puts_uart("\n");
    }
}

void host_shim_hit(const void *shim, uint64_t site, LiftHleCall *call) {
    /* The assembly invocation owns this snapshot through callbacks/yields. */
    const uint64_t *A = call->args;
    if (hits >= MAX_HITS) return;
    hits++;
    const unsigned hnow = hits;   /* other threads advance hits while this one yields */
    if (diag_pending) {
        diag_pending = 0;
        puts_uart("[diag] guest_ms="); putdec(diag_tick * 2u);
        puts_uart(" pc=0x"); puthex(diag_pc);
        puts_uart(" at="); sym_host(diag_pc);
        puts_uart(" current="); putdec((uint64_t)(me1_current_slot() < 0 ? 0xffff : me1_current_slot()));
        puts_uart(" threads="); putdec((uint64_t)me1_thread_count());
        puts_uart(" last="); puts_uart(last_shim_name ? last_shim_name : "?");
        puts_uart("\n");
        me1_thread_diag();
    }
    { extern void me1_heapwatch_tick(uint64_t); me1_heapwatch_tick(hnow); }   /* P-D38 debug */
    const char *name = 0;
    /* P-D36: the name of a (shim, site) pair never changes; resolving it took two linear
     * scans (~2250 compares) plus two lookups on EVERY crossing. Cache it by site. */
    static uint64_t nc_site[4096];
    static const void *nc_shim[4096];
    static const char *nc_name[4096];
    unsigned nh = (unsigned)((site >> 4) ^ (site >> 16)) & 4095u;
    if (nc_site[nh] == site && nc_shim[nh] == shim) {
        name = nc_name[nh];
    } else {
        for (unsigned i = 0; i < import_slots_len; i++) {
            if ((const void *)import_slots[i].fn == shim) {
                name = import_slots[i].name;
                break;
            }
        }
        for (unsigned i = 0; !name && i < shim_table_len; i++) {
            if (shim_table[i].fn == shim) name = shim_table[i].name;
        }
        /* P-C2: the emitter bound 173 wrappers to _shim_unresolved_stub. Recover the real
         * identity from the site address so the shim that runs is the right one. */
        const Me1Import *imp = me1_import_by_entry(site);
        if (imp && imp->resolved_name) name = imp->resolved_name;
        /* The producer's lookup misses some sites at run time (e.g. malloc at 0x1cf4e80), so
         * fall back to a sorted table generated from the same map. */
        {
            const char *from_table = me1_name_for(site);
            if (from_table) name = from_table;
        }
        nc_site[nh] = site;
        nc_shim[nh] = shim;
        nc_name[nh] = name;
    }

    last_shim_name = name;
    {
        uint64_t gsp = A[7];
        ring_names[ring_pos] = name;
        ring_sites[ring_pos] = site;
        ring_grets[ring_pos] = (gsp + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + gsp) : 0;
        ring_pos = (ring_pos + 1) % RING;
    }
    /* Preemption: a cooperative thread that busy-loops through HLE calls would otherwise
     * starve the others (observed: the worker spun and the main thread waited forever).
     * Handing over every 500 crossings keeps both making progress. */
    if ((hits % 500u) == 0) me1_yield();
    if (name) {
        unsigned i = 0;
        for (; i < first_seen_count; i++)
            if (first_seen[i] == name) break;
        if (i == first_seen_count && first_seen_count < 600) {
            first_seen[first_seen_count++] = name;
            puts_uart("[new] ");
            puts_uart(name);
            puts_uart(" site=0x");
            puthex(site);
            puts_uart(" at hits=");
            putdec(hits);
            puts_uart("\n");
        }
    }
    {   /* P-D36 profile: crossings per import, top 12 every 250k crossings */
        static const char *pn[512];
        static unsigned pc[512];
        unsigned h = (unsigned)(((uintptr_t)name >> 3) * 2654435761u) & 511u;
        for (unsigned k = 0; k < 512; k++, h = (h + 1) & 511u) {
            if (pn[h] == name) { pc[h]++; break; }
            if (!pn[h]) { pn[h] = name; pc[h] = 1; break; }
        }
        if ((hnow % 250000u) == 0) {
            { extern void me1_irq_report(void); me1_irq_report(); }
            puts_uart("[prof] hits="); putdec(hnow); puts_uart(" thr="); putdec((uint64_t)me1_thread_count());
            for (int t = 0; t < 30; t++) {
                unsigned best = 0, bi = 0;
                for (unsigned k = 0; k < 512; k++) if (pc[k] > best) { best = pc[k]; bi = k; }
                if (!best) break;
                puts_uart(" "); puts_uart(pn[bi] ? pn[bi] : "?"); puts_uart("="); putdec(best);
                pc[bi] = 0;   /* reset: each report covers the last window */
            }
            for (unsigned k = 0; k < 512; k++) pc[k] = 0;
            { extern _Thread_local unsigned long recomp_lookup_calls;
              puts_uart(" [diagstats] memcpy="); putdec(diag_memcpy_total);
              puts_uart(" bins="); putdec(diag_memcpy_bins[0]); puts_uart(",");
              putdec(diag_memcpy_bins[1]); puts_uart(","); putdec(diag_memcpy_bins[2]); puts_uart(",");
              putdec(diag_memcpy_bins[3]); puts_uart(","); putdec(diag_memcpy_bins[4]);
              puts_uart(" recomp="); putdec((uint64_t)recomp_lookup_calls); }
            puts_uart("\n");
            hs_report();
        }
    }
    if ((hnow % 200000u) == 0) {
        puts_uart("[hot] hits=");
        putdec(hits);
        puts_uart(" name=");
        puts_uart(name ? name : "?");
        puts_uart(" site=0x");
        puthex(site);
        puts_uart(" gret=0x");
        {
            uint64_t gsp = A[7];
            puthex((gsp + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + gsp) : 0);
        }
        puts_uart(" flag=0x");
        puthex(*(uint32_t *)(void *)(guest + 0x026012B8u));
        puts_uart(" threads=");
        putdec((uint64_t)me1_thread_count());
        puts_uart("\n");
    }
    if (me1_trace_budget) {
        uint64_t gsp = A[7];
        me1_trace_budget--;
        puts_uart("[tw] "); puts_uart(name ? name : "?");
        puts_uart(" gret="); puthex((gsp + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + gsp) : 0);
        puts_uart(" rdi="); puthex(A[5]);
        puts_uart(" rsi="); puthex(A[4]);
        puts_uart(" rdx="); puthex(A[3]);
        puts_uart("\n");
    }
    /* P-D35: copies whose source is a NULL-ish guest pointer read the image header
     * ("/libexec/ld-elf.so") and poison strings; report them with the guest return. */
    if (name && A[4] < 0x1000 && null_src_reports < 40 &&
        (str_eq_pd(name, "memcpy") || str_eq_pd(name, "memmove") || str_eq_pd(name, "wcsncpy") ||
         str_eq_pd(name, "wcscpy") || str_eq_pd(name, "strcpy") || str_eq_pd(name, "strncpy") ||
         str_eq_pd(name, "wcscat") || str_eq_pd(name, "strcat") || str_eq_pd(name, "wcslen") ||
         str_eq_pd(name, "wcscmp") || str_eq_pd(name, "wcsncmp"))) {
        uint64_t gsp = A[7];
        null_src_reports++;
        puts_uart("[nullsrc] "); puts_uart(name);
        puts_uart(" rdi="); puthex(A[5]);
        puts_uart(" rsi="); puthex(A[4]);
        puts_uart(" rdx="); puthex(A[3]);
        puts_uart(" gret="); puthex((gsp + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + gsp) : 0);
        puts_uart("\n");
    }
    if (name && A[5] < 0x1000 && null_src_reports < 40 &&
        (str_eq_pd(name, "wcslen") || str_eq_pd(name, "strlen"))) {
        uint64_t gsp = A[7];
        null_src_reports++;
        puts_uart("[nullsrc] "); puts_uart(name);
        puts_uart(" rdi="); puthex(A[5]);
        puts_uart(" gret="); puthex((gsp + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + gsp) : 0);
        puts_uart("\n");
    }
    /* P-D35 watch: report every change of the global object at guest 0x2777c00 (vtable
     * slot), both between crossings (guest code wrote it) and inside a shim. */
    {
        static uint64_t watch_last;
        uint64_t *w = (uint64_t *)(void *)(guest + 0x2777c00u);
        if (*w != watch_last) {
            puts_uart("[watch] 2777c00 ");
            puthex(watch_last); puts_uart(" -> "); puthex(*w);
            puts_uart(" before shim "); puts_uart(name ? name : "?");
            puts_uart(" hits="); putdec(hits); puts_uart("\n");
            watch_last = *w;
        }
        {
            int hs_slot = me1_current_slot();
            hs_enter(hs_slot, name, (A[7] + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + A[7]) : 0, hnow);
            call->result.value = hle_dispatch_frame(name, A, &call->result);
            hs_leave(hs_slot, name, call->result.value);
        }
        if (*w != watch_last) {
            puts_uart("[watch] 2777c00 ");
            puthex(watch_last); puts_uart(" -> "); puthex(*w);
            puts_uart(" INSIDE shim "); puts_uart(name ? name : "?");
            puts_uart(" rdi="); puthex(A[5]);
            puts_uart(" hits="); putdec(hits); puts_uart("\n");
            watch_last = *w;
        }
    }

    /* P-D4: site-based resolution of the crt's unresolved imports. */
    /* Canary diagnostics: print the guard the game reads and the frame copy it compares. */
    if (name) {
        const char *pat = "__stack_chk_fail";
        int is_fail = 1;
        for (int k = 0; pat[k] && is_fail; k++)
            if (name[k] != pat[k]) is_fail = 0;
        if (is_fail) {
            extern const obj_slot me1_object_slots[];
            extern const unsigned me1_object_slot_count;
            uint64_t guard = 0, frame = 0;
            for (unsigned i = 0; i < me1_object_slot_count; i++) {
                const char *nm = me1_object_slots[i].name;
                const char *g2 = "__stack_chk_guard";
                int is_guard = 1;
                for (int k = 0; g2[k] && is_guard; k++)
                    if (nm[k] != g2[k]) is_guard = 0;
                if (is_guard)
                    guard = *(uint64_t *)(void *)(guest + me1_object_slots[i].vaddr);
            }
            uint64_t rdi = A[5];
            if (rdi + 8 < GUEST_SIZE) frame = *(uint64_t *)(void *)(guest + rdi);
            /* Same data the failing epilogue compares: RAX=[RBX] vs [RBP-0x10].
             * x20 = RBX (guard pointer, guest offset), x25 = RBP (frame pointer). */
            uint64_t rbx = A[1];
            uint64_t rbp = A[6];
            uint64_t via_rbx = 0, frame_copy = 0;
            if (rbx + 8 <= GUEST_SIZE) via_rbx = *(uint64_t *)(void *)(guest + rbx);
            if (rbp >= 0x10 && rbp < GUEST_SIZE) frame_copy = *(uint64_t *)(void *)(guest + rbp - 0x10);
            for (unsigned k = 0; k < 4; k++) {
                uint64_t off = 0x03001000u + k * 0x10u;
                puts_uart("[probe ");
                putdec(k);
                puts_uart("] left=");
                puthex(*(uint64_t *)(void *)(guest + off));
                puts_uart(" right=");
                puthex(*(uint64_t *)(void *)(guest + off + 8));
                puts_uart("\n");
            }
            puts_uart("[canary] guard=");
            puthex(guard);
            puts_uart(" rbx=");
            puthex(rbx);
            puts_uart(" [rbx]=");
            puthex(via_rbx);
            puts_uart(" rbp=");
            puthex(rbp);
            puts_uart(" [rbp-0x10]=");
            puthex(frame_copy);
            puts_uart("\n");
        }
    }
    if (site == SITE_INIT_ENV) {
        name = "_init_env (resolved by site)";
    } else if (site == SITE_ATEXIT) {
        name = "atexit (resolved by site)";
        if (atexit_count < 8) atexit_callbacks[atexit_count++] = A[5]; /* RDI=fn */
    }
    if (printed_crossings++ < LOG_HITS) {
    puts_uart("[hle] ");
    puts_uart(name ? name : "(direct shim)");
    puts_uart(" site=");
    puthex(site);
    puts_uart(" rdi=");
    puthex(A[5]); /* x24 */
    puts_uart(" rsi=");
    puthex(A[4]); /* x23 */
    puts_uart(" gret=");
    {
        uint64_t gsp = A[7];
        uint64_t gret = (gsp + 8 <= GUEST_SIZE) ? *(uint64_t *)(void *)(guest + gsp) : 0;
        puthex(gret);
    }
    puts_uart(" ra=");
    puthex(A[8]);
    puts_uart(" rdx=");
    puthex(A[3]); /* x22 */
    puts_uart("\n");
    }
}

/* Experiment: only JUMP_SLOT (type 7) gets a host bridge address; data slots (type 1) keep
 * whatever the image has, because a host pointer there is not a valid guest offset. */
static unsigned count_type(uint32_t t) {
    unsigned n = 0;
    for (unsigned i = 0; i < import_slots_len; i++)
        if (import_slots[i].type == t) n++;
    return n;
}

/* Provisional policy for data imports (type 1): every slot points at a distinct zeroed
 * guest cell, so the guest never sees a host pointer. Wrong semantics, but it keeps all
 * accesses inside guest memory while P-C2 classifies function vs data properly. */
#define DATA_CELLS_OFF 0x03000000u
static unsigned data_cells;

/* P-C2 integration: function slots get their guest identity (PLT address) from Codex's
 * table; JUMP_SLOT slots keep my policy (host bridge address); the four object slots get
 * real guest storage here. */
static void patch_imports(void) {
    for (unsigned i = 0; i < import_slots_len; i++) {
        if (import_slots[i].type != 7) continue;
        uint64_t vaddr = import_slots[i].vaddr;
        if (vaddr + 8 > GUEST_SIZE) continue;
        uint64_t ident = me1_identity_for(vaddr);
        *(uint64_t *)(void *)(guest + vaddr) = ident ? ident : (uint64_t)import_slots[i].fn;
    }
    int rc = me1_apply_function_imports(guest, GUEST_SIZE);
    puts_uart("apply_function_imports rc=");
    putdec((uint64_t)(rc == 0 ? 1 : 0));
    puts_uart("\n");
    /* object slots: 4 zeroed guest cells, 64 bytes each */
    for (unsigned i = 0; i < me1_object_slot_count; i++) {
        uint64_t cell = DATA_CELLS_OFF + (uint64_t)i * 64u;
        uint8_t *p = guest + cell;
        for (int k = 0; k < 64; k++) p[k] = 0;
        *(uint64_t *)(void *)(guest + me1_object_slots[i].vaddr) = cell;
        /* Canary: a non-zero, stable value the game copies into stack frames. */
        const char *nm = me1_object_slots[i].name;
        int is_guard = 0;
        if (nm) {
            const char *pat = "__stack_chk_guard";
            is_guard = 1;
            for (int k = 0; pat[k] && is_guard; k++)
                if (nm[k] != pat[k]) is_guard = 0;
        }
        if (is_guard) *(uint64_t *)(void *)(guest + cell) = 0x5A5A5A5Aull;
    }
}

void main(void) {
    uint64_t copy = (uint64_t)(me1_image_end - me1_image_start);
    puts_uart("me1-sw2 P-D3: guest image ");
    putdec(copy);
    puts_uart(" bytes, slots type7=");
    putdec(count_type(7));
    puts_uart(" type1=");
    putdec(count_type(1));
    puts_uart(" (of ");
    putdec(import_slots_len);
    puts_uart(")");
    puts_uart("\n");

    for (uint64_t i = 0; i < copy; i++) guest[i] = me1_image_start[i];
    patch_imports();

    /* argument block: argc at +0, argv pointer at +8; strings and array above */
    uint8_t *args = guest + ARGS_OFF;
    uint64_t *argv = (uint64_t *)(void *)(guest + ARGS_OFF + 0x40);
    char *name0 = (char *)(void *)(guest + ARGS_OFF + 0x80);
    /* P-D35: the real path of the executable in the package. UE3 derives the game name
     * ("Bio" from "...BioGame") and the base directory from argv[0]; "MassEffe" (the old
     * truncated value) produced "BIOeGame" / "OrbGame" paths. */
    const char *nm = "/app0/ME1/LTCG-BioGame.elf";
    int k = 0;
    for (; nm[k]; k++) name0[k] = nm[k];
    name0[k] = 0;
    argv[0] = ARGS_OFF + 0x80;
    argv[1] = 0;
    *(uint32_t *)args = 1;                         /* argc */
    *(uint64_t *)(args + 8) = ARGS_OFF + 0x40;     /* argv */

    /* TLS/TCB: zeroed block, context pointer at +0x70 as the contract requires */
    uint8_t *tcb = guest + TLS_OFF;
    for (int i = 0; i < 0x200; i++) tcb[i] = 0;
    *(uint64_t *)(tcb + 0x70) = TLS_OFF; /* guest-relative context pointer */

    /* Experiment: the crt branch at 0x28237 tests the "initialised" flag at guest 0x2646958
     * and takes a deliberate poison path when it is zero. Force it to confirm the hypothesis. */
    if (0x2646960u < GUEST_SIZE) *(uint64_t *)(void *)(guest + 0x2646958u) = 1;
    { extern void me1_oodle_selftest(void); me1_oodle_selftest(); }   /* P-D37 */
    me1_threads_init(guest, TLS_OFF);
    { extern void timer_start(void); timer_start(); }   /* P-D36: preemption */
    puts_uart("entering _fn_0x80 (rdi=args, rsi=argv)\n");
    uint64_t rax = call_guest_prologue((void *)_fn_0x80, (uint64_t)guest, STACK_OFF, TLS_OFF,
                                       ARGS_OFF, ARGS_OFF + 0x40);
    puts_uart("atexit callbacks: ");
    putdec(atexit_count);
    for (unsigned i = 0; i < atexit_count; i++) {
        puts_uart(" ");
        puthex(atexit_callbacks[i]);
    }
    puts_uart("\nguest returned rax=");
    puthex(rax);
    puts_uart(" hits=");
    putdec(hits);
    puts_uart("\n");
    for (;;) {
        __asm__ volatile("nop");
    }
}

/* ---- MMU: RAM as Normal cacheable, UART as Device ------------------------------
 * Bare metal with the MMU off treats every access as Device, and unaligned SIMD to
 * Device memory is UNPREDICTABLE (measured: `str q0` at addr+8 faults on every QEMU
 * CPU model even with SCTLR.A=0). With 1 GB block entries and RAM mapped as Normal
 * write-back, unaligned SIMD behaves as on the console (tests/arm64/mmu_unaligned.c). */
static unsigned long mmu_l1[512] __attribute__((aligned(4096)));

void mmu_enable(void) {
    for (int i = 0; i < 512; i++) mmu_l1[i] = 0;
    mmu_l1[0] = 0x00000000UL | 0x1UL | (1UL << 2) | (1UL << 10);              /* Device */
    mmu_l1[1] = 0x40000000UL | 0x1UL | (1UL << 10) | (3UL << 8);              /* Normal WB */
    /* The 1 GB guest window (P-D35) ends past 0x80000000: QEMU runs with -m 2048. */
    mmu_l1[2] = 0x80000000UL | 0x1UL | (1UL << 10) | (3UL << 8);              /* Normal WB */
    mmu_l1[3] = 0xC0000000UL | 0x1UL | (1UL << 10) | (3UL << 8);              /* Normal WB */
    mmu_l1[4] = 0x100000000UL | 0x1UL | (1UL << 10) | (3UL << 8);             /* 3.5 GB window ends ~0x12a000000, -m 4096 */
    unsigned long mair = (0xFFUL) | (0x00UL << 8);
    /* IPS=1 (36-bit PA): with the 3.5 GB guest window the BSS, and mmu_l1 itself, sit above
     * 4 GB; IPS=0 made the table walk take an address size fault (ESR 0x86000000). */
    unsigned long tcr = (25UL) | (1UL << 8) | (1UL << 10) | (3UL << 12) | (1UL << 23) | (1UL << 32);
    __asm__ volatile("msr mair_el1, %0" ::"r"(mair));
    __asm__ volatile("msr tcr_el1, %0" ::"r"(tcr));
    __asm__ volatile("msr ttbr0_el1, %0" ::"r"((unsigned long)mmu_l1));
    __asm__ volatile("dsb sy\nisb\ntlbi vmalle1\ndsb sy\nisb");
    unsigned long sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1UL << 0) | (1UL << 2) | (1UL << 12);   /* M, C, I */
    sctlr &= ~(1UL << 1);                             /* A off */
    __asm__ volatile("msr sctlr_el1, %0\nisb" ::"r"(sctlr));
}
/* `_start` runs before anything initialises a stack, so it must not have a compiler
 * prologue: a normal function starts with `stp x29,x30,[sp,#-0x20]!` and, with SP still 0,
 * that wrote to 0xffffffffffffffe0 (measured: FAR=0xffffffffffffffe0, ELR=_start). */
/* ---- exception reporting (see runtime/bare/exceptions.S) --------------------
 * Prints the faulting state so a bad guest register can be traced: the first real fault
 * stores through a corrupted R14, which only the register dump reveals. */
extern uint64_t exc_frame[31];


/* ---- guest symbolization (uses the dispatch table as a function boundary index) ---- */
typedef struct { uint64_t guest_addr; void (*fn)(void); } dispatch_row;
extern const dispatch_row recomp_dispatch_rows[];
extern const size_t recomp_dispatch_count;

/* Symbolize a HOST address (a faulting ELR): the dispatch table maps guest -> host, so the
 * nearest entry below the PC identifies the recompiled function. */
static void sym_host(uint64_t pc) {
    size_t lo = 0, hi = recomp_dispatch_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if ((uint64_t)(uintptr_t)recomp_dispatch_rows[mid].fn <= pc)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0) { puthex(pc); return; }
    const dispatch_row *row = &recomp_dispatch_rows[lo - 1];
    uint64_t base = (uint64_t)(uintptr_t)row->fn;
    puts_uart("_fn_0x");
    puthex(row->guest_addr);
    puts_uart("+0x");
    puthex(pc - base);
}

static void sym_guest(uint64_t addr) {
    size_t lo = 0, hi = recomp_dispatch_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (recomp_dispatch_rows[mid].guest_addr <= addr)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0) {
        puthex(addr);
        return;
    }
    uint64_t start = recomp_dispatch_rows[lo - 1].guest_addr;
    puts_uart("_fn_0x");
    puthex(start);
    puts_uart("+0x");
    puthex(addr - start);
}
/* ---- periodic PC sampler (generic timer, ~10 ms) ---------------------------- */
uint64_t timer_reload;
static unsigned irq_samples;

void irq_report(uint64_t pc) {
    if (irq_samples >= 24) return;              /* keep the log bounded */
    irq_samples++;
    puts_uart("[irq] pc=0x");
    puthex(pc);
    puts_uart("\n");
}

/* P-D36: preemptive scheduling. The EL1 physical timer (PPI 14 = INTID 30) interrupts
 * every 2 ms through the GICv2 of QEMU virt (distributor 0x08000000, CPU interface
 * 0x08010000). When the interrupted PC is inside the lifted corpus (never inside the
 * runtime, which is not reentrant) the handler yields to the next thread: a guest busy
 * wait with no HLE calls used to freeze the whole game under cooperative scheduling. */
#define GICD ((volatile uint32_t *)0x08000000)
#define GICC ((volatile uint32_t *)0x08010000)
extern char __lift_begin[], __lift_end[];
extern void me1_irq_mark(int on);
extern int me1_preempt_enabled;
extern void me1_diag_sample(uint64_t host_pc);
static uint64_t irq_ticks, irq_preempts;
static uint64_t prof_pc[64];
static int prof_slot[64];
static unsigned prof_n;

void timer_start(void) {
    uint64_t f;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    timer_reload = f / 500u;                    /* 2 ms */
    GICD[0] = 1;                                /* GICD_CTLR: enable */
    GICD[0x100 / 4] = 1u << 30;                 /* GICD_ISENABLER0: INTID 30 */
    ((volatile uint8_t *)GICD)[0x400 + 30] = 0x80;  /* priority */
    GICC[1] = 0xF0;                             /* GICC_PMR */
    GICC[0] = 1;                                /* GICC_CTLR: enable */
    __asm__ volatile("msr cntp_tval_el0, %0" ::"r"(timer_reload));
    __asm__ volatile("mov x0, #1\nmsr cntp_ctl_el0, x0\nisb" ::: "x0");
#ifdef ME1_DIAGNOSTIC_NO_PREEMPT
    me1_preempt_enabled = 0;
#else
    me1_preempt_enabled = 1;
#endif
    __asm__ volatile("msr daifclr, #2" ::: "memory");   /* unmask IRQ */
}

void me1_irq(uint64_t *frame) {
    uint32_t iar = GICC[0x0C / 4];              /* GICC_IAR: acknowledge */
    uint32_t id = iar & 0x3ffu;
    if (id == 1023u) return;                    /* spurious */
    if (id != 30u) { GICC[0x10 / 4] = iar; return; }
    __asm__ volatile("msr cntp_tval_el0, %0" ::"r"(timer_reload));
    GICC[0x10 / 4] = iar;                       /* EOI before a possible switch */
    irq_ticks++;
    uint64_t elr = frame[31];
    int in_lift = elr >= (uint64_t)(uintptr_t)__lift_begin && elr < (uint64_t)(uintptr_t)__lift_end;
    if ((irq_ticks % 2500u) == 0) { diag_pc = elr; diag_tick = irq_ticks; diag_pending = 1; }
    if (in_lift && prof_n < 64 && (irq_ticks % 50u) == 0) { prof_slot[prof_n] = me1_current_slot(); prof_pc[prof_n++] = elr; }
    if (in_lift && me1_preempt_enabled) {
        irq_preempts++;
        me1_irq_mark(1);
        me1_yield();
        me1_irq_mark(0);
    }
    if ((irq_ticks % 500u) == 0) me1_diag_sample(elr);
}
void me1_irq_report(void) {
    puts_uart("[sched] ticks="); putdec(irq_ticks);
    puts_uart(" preempts="); putdec(irq_preempts); puts_uart("\n");
    for (unsigned i = 0; i < prof_n; i++) { puts_uart("[pcsample] slot="); putdec(prof_slot[i] < 0 ? 0xffffu : (uint64_t)prof_slot[i]); puts_uart(" "); sym_host(prof_pc[i]); puts_uart("\n"); }
    prof_n = 0;
}

void exc_report(void) {
    uint64_t esr, far, elr, spsr;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    __asm__ volatile("mrs %0, elr_el1" : "=r"(elr));
    __asm__ volatile("mrs %0, spsr_el1" : "=r"(spsr));
    puts_uart("\n[exc] ESR=");   puthex(esr);
    puts_uart(" FAR=");          puthex(far);
    puts_uart(" ELR=");          puthex(elr);
    puts_uart(" SPSR=");         puthex(spsr);
    puts_uart(" at=");           sym_host(elr);
    puts_uart("\n");
    static const char *const names[31] = {
        "x0","x1","x2","x3","x4","x5","x6","x7","x8","x9","x10","x11","x12","x13","x14","x15",
        "x16","x17","x18","x19","x20","x21","x22","x23","x24","x25","x26","x27","x28","x29","x30"};
    for (int i = 0; i < 31; i++) {
        puts_uart(names[i]); puts_uart("="); puthex(exc_frame[i]); puts_uart(" ");
        if ((i & 3) == 3) puts_uart("\n");
    }
    puts_uart("\n[probe r15] at _fn_0x2c1a0 entry=");
    puthex(*(uint64_t *)(void *)(guest + 0x03003010u));
    puts_uart(" at _fn_0x281b0 entry=");
    puthex(*(uint64_t *)(void *)(guest + 0x03003020u));
    puts_uart("\n");
    puts_uart("\n[probe 6c09c0] RAX=");
    puthex(*(uint64_t *)(void *)(guest + 0x03003030u));
    puts_uart(" RCX=");
    puthex(*(uint64_t *)(void *)(guest + 0x03003040u));
    puts_uart(" R15=");
    puthex(*(uint64_t *)(void *)(guest + 0x03003050u));
    puts_uart("\n");
    puts_uart("\n[probe 6b6490] RDI=");
    puthex(*(uint64_t *)(void *)(guest + 0x03003060u));
    /* P-D35: the global object at guest 0x2777c00 (built by the static constructor at
     * 0x164983e) is called through [vtable+8] just before the fault. */
    {
        uint64_t obj = 0x2777c00u, vt = *(uint64_t *)(void *)(guest + obj);
        puts_uart("\n[exc] obj@2777c00:");
        for (unsigned k = 0; k < 4; k++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + obj + k * 8u)); }
        puts_uart("\n[exc] vtable:");
        for (unsigned k = 0; k < 16 && vt + k * 8u + 8 <= GUEST_SIZE; k++) {
            puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + vt + k * 8u));
        }
        puts_uart("\n[exc] vt@23d8dc8:");
        for (unsigned k = 0; k < 4; k++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + 0x23d8dc8u + k * 8u)); }
        puts_uart("\n[exc] vt@23dab98:");
        for (unsigned k = 0; k < 4; k++) { puts_uart(" "); puthex(*(uint64_t *)(void *)(guest + 0x23dab98u + k * 8u)); }
    }
    puts_uart("\n");
    puts_uart("\n[exc] last crossings:\n");
    for (unsigned k = 0; k < RING; k++) {
        unsigned idx = (ring_pos + k) % RING;
        if (!ring_names[idx]) continue;
        puts_uart("  ");
        puts_uart(ring_names[idx]);
        puts_uart(" site=0x");
        puthex(ring_sites[idx]);
        puts_uart(" gret=0x");
        puthex(ring_grets[idx]);
        puts_uart("\n");
    }
    {
        extern uint64_t me1_heap_top(void), me1_direct_top(void);
        puts_uart("[exc] heap_top=0x"); puthex(me1_heap_top());
        puts_uart(" direct_top=0x"); puthex(me1_direct_top()); puts_uart("\n");
    }
    puts_uart("[exc] guest call chain (x26 upward):\n");
    uint64_t gsp = exc_frame[26];
    for (int k = 0; k < 20; k++) {
        uint64_t off = gsp + (uint64_t)k * 8;
        if (off + 8 > GUEST_SIZE) break;
        uint64_t v = *(uint64_t *)(void *)(guest + off);
        if (v >= 0x20 && v < 0x2800000ull) {      /* inside the guest image */
            puts_uart("  ["); putdec((uint64_t)k); puts_uart("] ");
            sym_guest(v);
            puts_uart("\n");
        }
    }
    puts_uart("\n");
}
__attribute__((naked, noreturn)) void _start(void) {
    __asm__ volatile(
        "adrp x0, host_stack\n"
        "add  x0, x0, :lo12:host_stack\n"
        "add  x0, x0, #0x10000\n"      /* sizeof(host_stack) */
        "mov  sp, x0\n"
        "mrs  x0, cpacr_el1\n"
        "orr  x0, x0, #(3 << 20)\n"    /* FP/SIMD on */
        "msr  cpacr_el1, x0\n"
        "isb\n"
        "adrp x0, exc_vector\n"
        "add  x0, x0, :lo12:exc_vector\n"
        "msr  vbar_el1, x0\n"
        "isb\n"
        "bl   mmu_enable\n"
        "bl   timer_start\n"            /* RAM as Normal, UART as Device */
        "adrp x0, host_stack\n"
        "add  x0, x0, :lo12:host_stack\n"
        "add  x0, x0, #0x10000\n"
        "mov  sp, x0\n"
        "b    main\n");
}
/* _recomp_dispatch_external: the emitter's slow path for indirect calls. x0 = guest RIP. */
extern const dispatch_entry me1_function_dispatch[];
extern const size_t me1_function_dispatch_count;

void recomp_note_target(uint64_t rip, unsigned long calls) {
    extern const char *last_shim_name;
    puts_uart("[ind] sample calls=");
    putdec(calls);
    puts_uart(" rip=");
    puthex(rip);
    puts_uart(" last=");
    puts_uart(last_shim_name ? last_shim_name : "?");
    puts_uart("\n");
}

/* Compact logger for the thread runtime. */
void me1_log(const char *s, uint64_t v) {
    puts_uart(s);
    puthex(v);
    puts_uart("\n");
}

void me1_dispatch_external_c(uint64_t rip, uint64_t gsp, LiftHleCall *call) {
    size_t lo = 0, hi = me1_function_dispatch_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (me1_function_dispatch[mid].guest_addr < rip)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < me1_function_dispatch_count && me1_function_dispatch[lo].guest_addr == rip &&
        me1_function_dispatch[lo].fn) {
        puts_uart("[ind] ");
        puts_uart(me1_function_dispatch[lo].name ? me1_function_dispatch[lo].name : "?");
        puts_uart(" rip=");
        puthex(rip);
        puts_uart("\n");
        me1_function_dispatch[lo].fn();
        return;
    }
    puts_uart("[ind] UNMAPPED rip=");
    puthex(rip);
    puts_uart(" from=");
    puthex(gsp + 8 <= GUEST_SIZE ? *(uint64_t *)(void *)(guest + gsp) : 0);
    {   /* P-D36 debug: allocator interface object used at 0x117dd4 */
        static int once;
        if (!once++) {
            uint64_t o = *(uint64_t *)(void *)(guest + 0x26013f0u);
            puts_uart(" [26013f0]="); puthex(o);
            if (o + 16 <= GUEST_SIZE) {
                uint64_t vt = *(uint64_t *)(void *)(guest + o);
                puts_uart(" vt="); puthex(vt);
                if (vt + 32 <= GUEST_SIZE) { puts_uart(" vt[3]="); puthex(*(uint64_t *)(void *)(guest + vt + 24)); }
            }
        }
    }
    puts_uart("\n");
    call->result.value = 0;   /* the trampoline returns call->result.value in RAX: do not leak the previous shim's */
}
