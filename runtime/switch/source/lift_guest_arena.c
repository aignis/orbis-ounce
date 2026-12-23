#include "lift_guest_arena.h"
#ifdef LIFT_PROFILE_ME2
#include "guest_context.h"
#endif
#include <stdio.h>
#include <string.h>
#include <errno.h>
#ifdef __SWITCH__
#include <switch.h>
#include <stdlib.h>
#include <malloc.h>
/* Switch 2 / libounce: the loader hands the NRO its whole heap as an override (~9.3 GB) and the stock
 * __libnx_initheap uses it without svcSetHeapSize (a custom initheap aborts with 0x2B20F, see PROGRESS).
 * The arena is one block from that heap.  aligned_alloc(2 MiB, 3.5 GiB) returned ENOMEM on the console, so:
 * malloc(size + 2 MiB) aligned by hand, then aligned_alloc with smaller alignments; if all fail, the sizes
 * 3.0/2.5/2.0 GiB and the total obtainable in 64 MiB chunks are only PROBED and logged (the guest needs the
 * full 0xe0000000: libc_shims/heapwatch hard-code GUEST_SIZE, the direct-memory arena is 0x40000000..0xE0000000
 * and GNM buffers live there), never used. */
extern struct mallinfo mallinfo(void) __attribute__((weak));
static void *g_arena_raw;

static void log_heap(const char *when) {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    printf("LIFT_HEAP %s svc_total=0x%llx svc_used=0x%llx svc_free_approx=0x%llx", when, (unsigned long long)total,
           (unsigned long long)used, (unsigned long long)(total > used ? total - used : 0));
    if (mallinfo) { struct mallinfo mi = mallinfo(); printf(" malloc_arena=0x%llx malloc_inuse=0x%llx malloc_free=0x%llx",
        (unsigned long long)(unsigned)mi.arena, (unsigned long long)(unsigned)mi.uordblks, (unsigned long long)(unsigned)mi.fordblks); }
    printf("%s", "\n");
    fflush(stdout);
}

static void probe_chunks(void) {
    enum { MAXC = 160 };
    static void *c[MAXC];
    int n = 0;
    while (n < MAXC && (c[n] = malloc(64u << 20)) != NULL) n++;
    printf("LIFT_ARENA_PROBE chunks64MiB=%d total=0x%llx", n, (unsigned long long)n * (64ull << 20));
    printf("%s", "\n");
    while (n > 0) free(c[--n]);
}

int lift_arena_map(void) {
    const size_t want = (size_t)LIFT_GUEST_SIZE, align = 0x200000u;
    void *p = NULL;
    log_heap("before");
    errno = 0;
    g_arena_raw = malloc(want + align);
    printf("LIFT_ARENA_TRY malloc(0x%llx+2MiB) -> %p errno=%d", (unsigned long long)want, g_arena_raw, errno);
    printf("%s", "\n");
    if (g_arena_raw) p = (void *)(((uintptr_t)g_arena_raw + align - 1) & ~(uintptr_t)(align - 1));
    if (!p) {
        errno = 0; p = aligned_alloc(0x10000u, want);
        printf("LIFT_ARENA_TRY aligned_alloc(64KiB, 0x%llx) -> %p errno=%d", (unsigned long long)want, p, errno);
        printf("%s", "\n");
        if (p) g_arena_raw = p;
    }
    if (!p) {
        errno = 0; p = aligned_alloc(align, want);
        printf("LIFT_ARENA_TRY aligned_alloc(2MiB, 0x%llx) -> %p errno=%d", (unsigned long long)want, p, errno);
        printf("%s", "\n");
        if (p) g_arena_raw = p;
    }
    if (!p) {
        static const unsigned long long probes[] = { 3072ull << 20, 2560ull << 20, 2048ull << 20 };
        for (unsigned i = 0; i < 3; i++) {
            errno = 0;
            void *q = malloc((size_t)probes[i]);
            printf("LIFT_ARENA_PROBE malloc(0x%llx) -> %p errno=%d", probes[i], q, errno);
            printf("%s", "\n");
            free(q);
        }
        probe_chunks();
        log_heap("after_fail");
        return -ENOMEM;
    }
    guest = (uint8_t *)p;
    printf("LIFT_ARENA_OK raw=%p guest=%p size=0x%llx", g_arena_raw, p, (unsigned long long)want);
    printf("%s", "\n");
    log_heap("after");
    return 0;
}
#else
#include <sys/mman.h>
int lift_arena_map(void) {
    void *p = mmap(NULL, LIFT_GUEST_SIZE, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return -errno;
    guest = (uint8_t *)p;
    return 0;
}
#endif

#ifdef __SWITCH__
extern int lift_early_mark(const char *tag);
#define IMG_MARK(t) lift_early_mark(t)
#else
#define IMG_MARK(t) ((void)0)
#endif
long lift_arena_load_image(const char *path) {
    IMG_MARK("LIFT_IMAGE_FOPEN");
    FILE *f = fopen(path, "rb");
    if (!f) { IMG_MARK("LIFT_IMAGE_FOPEN_FAIL"); return -errno; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || (unsigned long long)n > LIFT_ARGS_OFF) { fclose(f); IMG_MARK("LIFT_IMAGE_BAD_SIZE"); return -EFBIG; }
    IMG_MARK("LIFT_IMAGE_FREAD");
    size_t got = fread(guest, 1, (size_t)n, f);
    fclose(f);
    IMG_MARK("LIFT_IMAGE_FREAD_DONE");
    return got == (size_t)n ? n : -EIO;
}

extern void me1_threads_init(uint64_t tls_base);
#ifdef LIFT_PROFILE_ME2
const LiftTlsModule lift_tls_modules[] = {
    {1, 0x2600060ULL, 0x0ULL, 0x20ULL, 0x8ULL, 0x20ULL},
    {2, 0x27d4020ULL, 0x0ULL, 0x40ULL, 0x8ULL, 0x60ULL},
    {3, 0x2a18020ULL, 0x180ULL, 0x480ULL, 0x10ULL, 0x4e0ULL},
};
const size_t lift_tls_module_count = sizeof lift_tls_modules / sizeof lift_tls_modules[0];
#endif
void lift_arena_init_state(void) {
    me1_threads_init(LIFT_TLS_OFF);
#ifdef LIFT_PROFILE_ME2
    /* PS4 x86-64 addresses static TLS below FS. Clear the complete reserved
     * block first, then lay down each module template without touching it
     * again. The largest module occupies [FS-0x960, FS-0x4e0). */
    memset(guest + LIFT_TLS_OFF - 0x1000u, 0, 0x1000u);
    for (size_t i = 0; i < lift_tls_module_count; ++i) {
        const LiftTlsModule *m = &lift_tls_modules[i];
        if (m->init_size && m->image_offset + m->init_size <= LIFT_GUEST_SIZE &&
            m->tls_offset >= m->init_size && m->tls_offset + m->total_size <= 0x1000u)
            memcpy(guest + LIFT_TLS_OFF - m->tls_offset, guest + m->image_offset, (size_t)m->init_size);
    }
#endif
    uint8_t *args = guest + LIFT_ARGS_OFF;
    uint64_t *argv = (uint64_t *)(void *)(guest + LIFT_ARGS_OFF + 0x40);
    const char *nm = LIFT_GUEST_ELF_PATH;
    memcpy(guest + LIFT_ARGS_OFF + 0x80, nm, strlen(nm) + 1);
    argv[0] = LIFT_ARGS_OFF + 0x80;
#ifdef LIFT_PROFILE_ME2
    /* ME2's entry routine treats argv[1] as its optional command-line string
     * and returns through its clean fallback when argc is below two. Supply an
     * empty string for the normal no-options launch instead of omitting it. */
    guest[LIFT_ARGS_OFF + 0x100] = 0;
    argv[1] = LIFT_ARGS_OFF + 0x100;
    argv[2] = 0;
    *(uint32_t *)args = 2;
#else
    argv[1] = 0;
    *(uint32_t *)args = 1;
#endif
    *(uint64_t *)(args + 8) = LIFT_ARGS_OFF + 0x40;
    uint8_t *tcb = guest + LIFT_TLS_OFF;
    memset(tcb, 0, 0x200);
    /* x27 models x86 FS.  Code around 0x1633210 reads FS:[0] as the
     * current TCB/context pointer before indexing it, so it must be the
     * guest-relative self pointer rather than the zero-filled default. */
    *(uint64_t *)(void *)tcb = LIFT_TLS_OFF;
#ifdef LIFT_PROFILE_ME2
    /* PS4Recomp lifted helpers (e.g. _recomp_vpcmpistri) read FS:[0x70] as the
     * host LiftGuestContext* pointer for the current thread. */
    *(uint64_t *)(tcb + 0x70) = (uint64_t)(uintptr_t)lift_guest_context_current();
#else
    *(uint64_t *)(tcb + 0x70) = LIFT_TLS_OFF;
#endif
#if !defined(LIFT_PROFILE_ME2)
    *(uint64_t *)(void *)(guest + 0x2646958u) = 1;   /* crt "initialised" flag, same experiment as pd3_entry.c */
#endif
}
