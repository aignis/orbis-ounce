/* P-D38: libSceGnmDriver HLE. Command-writing functions ported from shadPS4
 * src/core/libraries/gnmdriver/gnmdriver.cpp (GPL-2.0-or-later), base PS4 (non-Neo) paths.
 *
 * Until now every sceGnm* import returned 0 without writing anything, so the engine "drew" into
 * empty command buffers. Here:
 *   - the PM4 writers produce exactly the packets the real driver writes (sizes are checked the
 *     same way, so the game's own command-buffer bookkeeping stays consistent);
 *   - sceGnmSubmit* walks the submitted DCB/CCB with a minimal command processor that performs
 *     the memory side effects the CPU waits for (EOP/EOS/ReleaseMem labels, WRITE_DATA), follows
 *     INDIRECT_BUFFER, and counts draws/dispatches;
 *   - the first submits are captured to out/gnm/ through semihosting (raw PM4 + a summary), for
 *     the host-side PM4 player / renderer.
 * Guest addresses are offsets into `guest` (mem_base = guest). */
#include <stddef.h>
#include <stdint.h>
#if OVERLAP_TRACE
extern void lift_overlap_trace_gnm(unsigned call);
#define TRACE_GNM(call) lift_overlap_trace_gnm(call)
#else
#define TRACE_GNM(call) ((void)0)
#endif
#include "gnm_init_seq.h"
#if defined(LIFT_OCCL_REAL_ONLY) && LIFT_OCCL_REAL_ONLY
#include <stdio.h>
#endif
#include "label_access.h"
#include "../hle_service_locks.h"
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
extern void lift_vc_invalidate_tls_flush(void) __attribute__((weak));
static inline void gnm_flush_vc_inval_tls(void) {
    if (lift_vc_invalidate_tls_flush) lift_vc_invalidate_tls_flush();
}
#else
#define gnm_flush_vc_inval_tls() ((void)0)
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
extern int lift_c2_early_flip_active(void) __attribute__((weak));
extern void lift_c2_note_first_submit(void) __attribute__((weak));
#endif
#if defined(ME1_C2_SKIP_CPU_PM4) && ME1_C2_SKIP_CPU_PM4
extern int lift_vc_active __attribute__((weak));
#endif
static LiftMutex gnm_lock=LIFT_NAMED_MUTEX_INITIALIZER(LIFT_LOCK_GNM,"gnm_driver");
static void gnm_enter(void){lift_mutex_lock(&gnm_lock);}
static void gnm_leave(void){lift_mutex_unlock(&gnm_lock);}

#ifdef LIFT_PROFILE_ME2
extern uint8_t *guest;
#else
extern uint8_t guest[];
#endif
void me1_log(const char *s, uint64_t v);
void me1_equeue_signal_flip(int32_t handle, uint64_t flip_arg);
void me1_puts(const char *s);
static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

#ifndef GNM_GUEST_SIZE
#ifdef LIFT_PROFILE_ME2
#define GNM_GUEST_SIZE (3584ull * 1024ull * 1024ull)
#else
#define GNM_GUEST_SIZE 0x80000000ull
#endif
#endif

enum {
    IT_NOP = 0x10, IT_DISPATCH_DIRECT = 0x15, IT_DISPATCH_INDIRECT = 0x16, IT_DRAW_INDIRECT = 0x24,
    IT_DRAW_INDEX_INDIRECT = 0x25, IT_DRAW_INDEX_2 = 0x27, IT_DRAW_INDEX_AUTO = 0x2d,
    IT_DRAW_INDEX_OFFSET_2 = 0x35, IT_WRITE_DATA = 0x37, IT_WAIT_REG_MEM = 0x3c,
    IT_INDIRECT_BUFFER = 0x3f, IT_EVENT_WRITE = 0x46, IT_EVENT_WRITE_EOP = 0x47,
    IT_EVENT_WRITE_EOS = 0x48, IT_RELEASE_MEM = 0x49, IT_DMA_DATA = 0x50, IT_ACQUIRE_MEM = 0x58,
    IT_SET_CONTEXT_REG = 0x69, IT_SET_SH_REG = 0x76, IT_SET_UCONFIG_REG = 0x79,
};
#define MARKER_PUSH 0x68750001u
#define MARKER_POP 0x68750002u
#define MARKER_SET 0x68750003u

static inline uint32_t hdr(uint32_t op, uint32_t count_minus_one, int compute, int pred) {
    return (3u << 30) | ((count_minus_one & 0x3fff) << 16) | ((op & 0xff) << 8) |
           ((compute & 1) << 1) | (pred & 1);
}
static inline int gok(uint64_t a, uint64_t n) { return a && a < GNM_GUEST_SIZE && n <= GNM_GUEST_SIZE - a; }
static inline uint32_t *gp32(uint64_t a) { return (uint32_t *)(void *)(guest + a); }

static uint32_t *nop(uint32_t *c, uint32_t data_dwords) {   /* WriteNop: header + N dwords */
    c[0] = hdr(IT_NOP, data_dwords - 1, 0, 0);
    c[1] = 0;
    return c + data_dwords + 1;
}
static uint32_t *set_reg(uint32_t *c, uint32_t op, int compute, uint32_t reg, const uint32_t *v, int n) {
    c[0] = hdr(op, (uint32_t)n, compute, 0);   /* body = reg + n values -> count-1 = n */
    c[1] = reg;
    for (int i = 0; i < n; i++) c[2 + i] = v[i];
    return c + 2 + n;
}
#define SH1(c, r, a) set_reg((c), IT_SET_SH_REG, 0, (r), (uint32_t[]){(a)}, 1)
#define SH2(c, r, a, b) set_reg((c), IT_SET_SH_REG, 0, (r), (uint32_t[]){(a), (b)}, 2)
#define SH3(c, r, a, b, d) set_reg((c), IT_SET_SH_REG, 0, (r), (uint32_t[]){(a), (b), (d)}, 3)
#define CSH1(c, r, a) set_reg((c), IT_SET_SH_REG, 1, (r), (uint32_t[]){(a)}, 1)
#define CTX1(c, r, a) set_reg((c), IT_SET_CONTEXT_REG, 0, (r), (uint32_t[]){(a)}, 1)
#define CTX2(c, r, a, b) set_reg((c), IT_SET_CONTEXT_REG, 0, (r), (uint32_t[]){(a), (b)}, 2)
/* "update" variants of the shader setters write a NOP carrying a SET_CONTEXT_REG header */
static uint32_t *nop_upd(uint32_t *c, uint32_t magic, const uint32_t *v, int n) {
    c[0] = hdr(IT_NOP, (uint32_t)n, 0, 0);
    c[1] = magic;
    for (int i = 0; i < n; i++) c[2 + i] = v[i];
    return c + 2 + n;
}

/* ---- statistics / capture ---- */
static uint64_t st_submits, st_draws, st_dispatches, st_labels, st_bad;
static uint64_t st_label_split; /* 8-byte label at address 4 mod 8; low-half publication only */
uint64_t me1_gnm_flips;
static unsigned captured;
#define CAPTURE_MAX 12

/* ---- live feed to the host replay player (P-D43) ------------------------------
 * Every submitted DCB/CCB is accumulated here between flips. sceVideoOutSubmitFlip
 * flushes the accumulated PM4 stream to a fixed host path (4-byte little-endian
 * payload size + raw bytes) and then bumps a 1-byte sequence file, so me1_replay
 * --live can poll for a new frame, read it and ack nothing (the runtime resets the
 * ring itself). Paths use forward slashes: Windows accepts them and they avoid C
 * escape issues. C:\Temp must exist on the host. */
static int64_t sh(uint64_t op, void *blk);   /* semihosting, defined below */

#define PM4_RING_BYTES (4u * 1024u * 1024u)
/* Base directory: ME1_LIVE_DIR=<dir> on the semihosting command line (run-runtime.ps1
 * -LiveDir passes it as -semihosting-config arg=...), else C:/Temp/. A bare-metal guest
 * cannot read the host environment, so the script forwards the variable this way.
 * The directory must not contain spaces (semihosting joins args with spaces). */
#define LIVE_DIR_DEFAULT "C:/Temp/"
#define LIVE_PATH_MAX 512
static char live_frame_path[LIVE_PATH_MAX], live_seq_path[LIVE_PATH_MAX];
static uint32_t live_frame_len, live_seq_len;
static uint8_t live_enabled;   /* only when the cmdline carries ME1_LIVE_DIR= (run-runtime.ps1); the NRO never does */
static int live_paths_ready;
static uint8_t pm4_ring[PM4_RING_BYTES];
static uint32_t pm4_ring_len;
static uint8_t live_seq;
static int live_overflow_logged;

static void live_append(uint64_t addr, uint32_t bytes) {
#if defined(ME1_C2_SKIP_CPU_PM4) && ME1_C2_SKIP_CPU_PM4
    if (!live_enabled) return;
#elif defined(ME1_PM4_BATCH)
    if (live_paths_ready && !live_enabled) return;
#endif
    if (!bytes || !gok(addr, bytes)) return;
    if ((uint64_t)pm4_ring_len + bytes > PM4_RING_BYTES) {
        if (!live_overflow_logged) {
            live_overflow_logged = 1;
            me1_log("[live] ring full, dropping bytes=", bytes);
        }
        return;
    }
    const uint8_t *src = (const uint8_t *)(const void *)(guest + addr);
    for (uint32_t i = 0; i < bytes; i++) pm4_ring[pm4_ring_len + i] = src[i];
    pm4_ring_len += bytes;
}

static uint32_t live_join(char *out, const char *dir, uint32_t dn, const char *file) {
    uint32_t k = 0;
    for (uint32_t i = 0; i < dn && k < LIVE_PATH_MAX - 32; i++) out[k++] = dir[i];
    if (k && out[k - 1] != '/' && out[k - 1] != '\\') out[k++] = '/';
    for (const char *f = file; *f; f++) out[k++] = *f;
    out[k] = 0;
    return k;
}

static void live_paths_init(void) {
    static char cmd[LIVE_PATH_MAX];
    static const char key[] = "ME1_LIVE_DIR=";
    const char *dir = LIVE_DIR_DEFAULT;
    uint32_t dn = sizeof LIVE_DIR_DEFAULT - 1;
    uint64_t cb[2] = {(uint64_t)(uintptr_t)cmd, sizeof cmd - 1};
    if (sh(0x15, cb) == 0) {                        /* SYS_GET_CMDLINE */
        uint64_t n = cb[1] < sizeof cmd ? cb[1] : sizeof cmd - 1;
        cmd[n] = 0;
        for (uint64_t i = 0; i < n; i++) {
            if (i && cmd[i - 1] != ' ') continue;   /* match at the start of an arg */
            uint32_t j = 0;
            while (key[j] && cmd[i + j] == key[j]) j++;
            if (key[j]) continue;
            const char *v = cmd + i + j;
            uint32_t vn = 0;
            while (v[vn] && v[vn] != ' ') vn++;
            if (vn) { dir = v; dn = vn; live_enabled = 1; }
            break;
        }
    }
    live_frame_len = live_join(live_frame_path, dir, dn, "me1_frame.pm4");
    live_seq_len = live_join(live_seq_path, dir, dn, "me1_seq");
    live_paths_ready = 1;
    if (live_enabled) {
        me1_puts("[live] frame path ");
        me1_puts(live_frame_path);
        me1_puts("\n");
    }
}

static void live_flush(void) {
    uint32_t len = pm4_ring_len;
    if (!live_paths_ready) live_paths_init();
    if (!live_enabled) { pm4_ring_len = 0; return; }   /* no live feed: no failing open per flip, ring does not grow */
    uint64_t ob[3] = {(uint64_t)(uintptr_t)live_frame_path, 5, live_frame_len};
    int64_t fd = sh(0x01, ob);                      /* SYS_OPEN, binary write */
    if (fd < 0) {
        me1_log("[live] frame open failed bytes=", len);
        return;                                     /* keep the ring for the next flip */
    }
    uint8_t hdr[4] = {(uint8_t)len, (uint8_t)(len >> 8), (uint8_t)(len >> 16), (uint8_t)(len >> 24)};
    uint64_t wb[3] = {(uint64_t)fd, (uint64_t)(uintptr_t)hdr, sizeof hdr};
    sh(0x05, wb);                                   /* SYS_WRITE size */
    if (len) {
        wb[1] = (uint64_t)(uintptr_t)pm4_ring;
        wb[2] = len;
        sh(0x05, wb);                               /* SYS_WRITE raw PM4 */
    }
    uint64_t cb[1] = {(uint64_t)fd};
    sh(0x02, cb);                                   /* SYS_CLOSE */

    /* Signal the new frame only after its bytes are on disk. */
    live_seq++;
    uint64_t sob[3] = {(uint64_t)(uintptr_t)live_seq_path, 5, live_seq_len};
    int64_t sfd = sh(0x01, sob);
    if (sfd >= 0) {
        uint64_t sb[3] = {(uint64_t)sfd, (uint64_t)(uintptr_t)&live_seq, 1};
        sh(0x05, sb);
        uint64_t scb[1] = {(uint64_t)sfd};
        sh(0x02, scb);
    }
    me1_log("[live] frame written bytes=", len);
    pm4_ring_len = 0;                               /* ring reset for the next frame */
}

static int64_t sh(uint64_t op, void *blk) {
#ifdef LIFT_PROFILE_ME2
    (void)op; (void)blk;
    return -1;
#else
    register uint64_t x0 __asm__("x0") = op;
    register uint64_t x1 __asm__("x1") = (uint64_t)(uintptr_t)blk;
    __asm__ volatile("hlt #0xf000" : "+r"(x0) : "r"(x1) : "memory");
    return (int64_t)x0;
#endif
}

/* SYS_WRITE returns the number of bytes not written (zero is success).  QEMU's
 * semihosting implementation takes a signed 32-bit length, so a full direct
 * memory range must not be submitted as one multi-gigabyte request. */
#define CAPTURE_WRITE_CHUNK (16u * 1024u * 1024u)
static int cap_write_all(int64_t fd, const void *p, uint64_t n) {
    const uint8_t *src = (const uint8_t *)p;
    while (n) {
        uint64_t chunk = n > CAPTURE_WRITE_CHUNK ? CAPTURE_WRITE_CHUNK : n;
        uint64_t wb[3] = {(uint64_t)fd, (uint64_t)(uintptr_t)src, chunk};
        int64_t rc = sh(0x05, wb);                 /* SYS_WRITE */
        if (rc != 0) {
            me1_log("[gnm] capture write failed, unwritten=", (uint64_t)rc);
            return -1;
        }
        src += chunk;
        n -= chunk;
    }
    return 0;
}
static void cap_write(const char *path, const void *p, uint64_t n) {
    uint64_t len = 0; while (path[len]) len++;
    uint64_t ob[3] = {(uint64_t)(uintptr_t)path, 5 /* wb */, len};
    int64_t fd = sh(0x01, ob);
    if (fd < 0) return;
    cap_write_all(fd, p, n);
    uint64_t cb[1] = {(uint64_t)fd};
    sh(0x02, cb);
}
static void cap_name(char *b, const char *pre, unsigned idx, unsigned sub, const char *suf) {
    int k = 0;
    for (const char *s = pre; *s; s++) b[k++] = *s;
    b[k++] = (char)('0' + idx / 100 % 10); b[k++] = (char)('0' + idx / 10 % 10); b[k++] = (char)('0' + idx % 10);
    b[k++] = '_'; b[k++] = (char)('0' + sub % 10);
    for (const char *s = suf; *s; s++) b[k++] = *s;
    b[k] = 0;
}

/* ---- minimal command processor: memory side effects + counting ---- */
/* Aligned labels use label_access.h; 4-mod-8 labels preserve the legacy dwords
 * with high relaxed then low release. The fallback is NOT atomic at 64 bits. */
static void put_label(uint64_t addr, uint32_t data_sel, uint32_t lo, uint32_t hi) {
    if (data_sel == 1) {
        if (addr & 3) { st_bad++; return; }
        if (!gok(addr,4)) return;
        __atomic_store_n(gp32(addr),lo,__ATOMIC_RELEASE);
    } else if (data_sel == 2 || data_sel == 3 || data_sel == 4) {
        if (addr & 3) { st_bad++; return; }
        if (!gok(addr,8)) return;
        uint64_t value = (uint64_t)lo | ((uint64_t)hi << 32);
        if (data_sel != 2) {
#ifdef GNM_HOST_TEST_CLOCK
            value = GNM_HOST_TEST_CLOCK();
#else
            /* Existing Switch clock policy: CNTPCT, never forbidden CNTVCT. */
            __asm__ volatile("mrs %0, cntpct_el0" : "=r"(value));
#endif
        }
        if (!(addr & 7)) {
            label_store64_release(guest+addr,value);
        } else {
            __atomic_store_n(&gp32(addr)[1],(uint32_t)(value>>32),__ATOMIC_RELAXED);
            __atomic_store_n(&gp32(addr)[0],(uint32_t)value,__ATOMIC_RELEASE);
            st_label_split++;
        }
    } else return;
    st_labels++;
}

#if defined(LIFT_OCCL_REAL_ONLY) && LIFT_OCCL_REAL_ONLY
extern void lift_session_log_line(const char *line) __attribute__((weak));
/* How many results the fake stamp would have overwritten: L2 translates slices before the submit, so
 * the GPU may already have answered. occl_early counts those answers. */
static void occl_note_skipped(uint64_t qa) {
    static uint64_t events, early;
    if (gok(qa, 8) && (__atomic_load_n(&gp32(qa)[1], __ATOMIC_RELAXED) >> 31)) early++;
    if (++events % 60000u) return;
    if (lift_session_log_line) {
        char line[96];
        snprintf(line, sizeof line, "OCCL_REAL_ONLY events=%llu occl_early=%llu",
                 (unsigned long long)events, (unsigned long long)early);
        lift_session_log_line(line);
    }
}
#endif
static int occl_stamp_skipped(const uint32_t *b, uint32_t n) {
    (void)b; (void)n;
#if defined(LIFT_OCCL_REAL_ONLY) && LIFT_OCCL_REAL_ONLY
    if (((b[0] & 0x3f) == 0x15 || (b[0] & 0x3f) == 0x39) && n >= 3)
        occl_note_skipped(b[1] | ((uint64_t)(b[2] & 0xffff) << 32));
    return 1;
#elif defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    return lift_c2_early_flip_active && lift_c2_early_flip_active();
#else
    return 0;
#endif
}

static void process_locked(uint64_t addr, uint64_t dwords, int depth) {
    if (depth > 4 || !gok(addr, dwords * 4)) { st_bad++; return; }
    const uint32_t *c = gp32(addr), *end = c + dwords;
    while (c < end) {
        uint32_t h = *c, type = h >> 30;
        if (type == 2) { c++; continue; }                     /* type-2 filler */
        if (type != 3) { st_bad++; return; }                  /* type 0/1 not expected */
        uint32_t op = (h >> 8) & 0xff, n = ((h >> 16) & 0x3fff) + 1;   /* body dwords */
        const uint32_t *b = c + 1;
        if (b + n > end) { st_bad++; return; }
        {   /* diagnostics: first sighting of each PM4 opcode / EVENT_WRITE event type */
            static uint64_t seen_op[4], seen_ev;
            if (!(seen_op[op >> 6 & 3] & (1ull << (op & 63)))) { seen_op[op >> 6 & 3] |= 1ull << (op & 63); me1_log("[gnm] first PM4 op=", op); }
            if (op == IT_EVENT_WRITE && !(seen_ev & (1ull << (b[0] & 63)))) { seen_ev |= 1ull << (b[0] & 63); me1_log("[gnm] first EVENT_WRITE ctl=", b[0]); }
        }
        switch (op) {
        case IT_DRAW_INDEX_2: case IT_DRAW_INDEX_AUTO: case IT_DRAW_INDEX_OFFSET_2:
        case IT_DRAW_INDIRECT: case IT_DRAW_INDEX_INDIRECT:
            st_draws++; break;
        case IT_DISPATCH_DIRECT: case IT_DISPATCH_INDIRECT:
            st_dispatches++; break;
        case IT_EVENT_WRITE:
            /* Under ME1_F3_OCCL_LATENCY1, vk_occlusion.cpp resolves real GPU queries; skip the
             * synchronous CPU pre-stamp so Begin/End don't get ValidBit with e_k = b_k + 1. */
#if !defined(ME1_F3_OCCL_LATENCY1) || !ME1_F3_OCCL_LATENCY1
            /* The stamp below is a fake "visible" answer. It only stays harmless while the GPU result
             * lands after it and before the guest reads the query. With frames overlapped the guest
             * reads first and draws every hidden object (T5487: 1084 -> 1790 draws/f), so leave the
             * query pending: the renderer publishes every dump and the engine waits for it. */
            if (occl_stamp_skipped(b, n)) break;
            /* ZPASS_DONE (0x15) / PIXEL_PIPE_STAT_DUMP (0x39, what Gnm's ZPass Begin/End emit): the occlusion-query result. Each render backend (RB) writes a 16-byte
             * entry {begin, end} (Begin writes at the query address, End at address + 8) with bit 63 set
             * as "valid". The engine polls those words (GetRenderQueryResult: AND of every word, wait for
             * bit 63); without the write the render thread waits forever. Report a growing sample count
             * so end > begin (visible). 8 RBs: sceKernelIsNeoMode() is 0 (base PS4). */
            if (((b[0] & 0x3f) == 0x15 || (b[0] & 0x3f) == 0x39) && n >= 3) {
                uint64_t qa = b[1] | ((uint64_t)(b[2] & 0xffff) << 32);
                static uint64_t zp_seq;
                static unsigned zp_logged;
                if (gok(qa, 8 * 16)) {
                    uint64_t v = (1ull << 63) | ++zp_seq;
                    for (int rb = 0; rb < 8; rb++) {
                        gp32(qa + 16 * rb)[0] = (uint32_t)v; gp32(qa + 16 * rb)[1] = (uint32_t)(v >> 32);
                    }
                    st_labels++;
                }
                if (zp_logged < 8) { zp_logged++; me1_log("[gnm] ZPASS/PIPE_STAT_DUMP addr=", qa); }
            }
#endif
            break;
        case IT_EVENT_WRITE_EOP:
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            if (!(lift_c2_early_flip_active && lift_c2_early_flip_active()))
#endif
                put_label(b[1] | ((uint64_t)(b[2] & 0xffff) << 32), (b[2] >> 29) & 7, b[3], b[4]);
            break;
        case IT_RELEASE_MEM:
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            if (!(lift_c2_early_flip_active && lift_c2_early_flip_active()))
#endif
                put_label(b[2] | ((uint64_t)b[3] << 32), (b[1] >> 29) & 7, b[4], b[5]);
            break;
        case IT_EVENT_WRITE_EOS:
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            if (!(lift_c2_early_flip_active && lift_c2_early_flip_active()) && ((b[2] >> 29) & 7) == 2)
                put_label(b[1] | ((uint64_t)(b[2] & 0xffff) << 32), 1, b[3], 0);
#else
            if (((b[2] >> 29) & 7) == 2) put_label(b[1] | ((uint64_t)(b[2] & 0xffff) << 32), 1, b[3], 0);
#endif
            break;
        case IT_WRITE_DATA: {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            /* With frames overlapped the CP may still be on N-1: publishing N's data at submit would
             * run ahead of it. The translator writes WRITE_DATA itself when it reaches the packet. */
            if (lift_c2_early_flip_active && lift_c2_early_flip_active()) break;
#endif
            uint32_t dst_sel = (b[0] >> 8) & 0xf;
            uint64_t a = b[1] | ((uint64_t)b[2] << 32);
            if ((dst_sel == 5 || dst_sel == 2) && n >= 3 && !(a & 3) && gok(a, (uint64_t)(n - 3) * 4)) {
                /* Any dword may be a polled publication flag (WAIT_REG_MEM is
                 * 32-bit acquire); the packet does not identify a final flag.
                 * Release each dword, preserving preceding data -> observed flag.
                 * This does not promise an atomic multi-dword packet. */
                for (uint32_t i = 0; i < n - 3; i++)
                    __atomic_store_n(&gp32(a)[i],b[3+i],__ATOMIC_RELEASE);
                st_labels++;
            }
            break;
        }
        case IT_INDIRECT_BUFFER:
            process_locked(b[0] | ((uint64_t)(b[1] & 0xffff) << 32), b[2] & 0xfffff, depth + 1);
            break;
        default: break;
        }
        c = b + n;
    }
}

/* The platform queue can pass a single packet or a contiguous run of packets.
 * process_locked walks the run under one lock acquisition. */
static void process(uint64_t addr,uint64_t dwords,int depth){
    gnm_enter();process_locked(addr,dwords,depth);gnm_leave();
}

/* Full frame capture for the host PM4 player (P-D38): at submit FULLCAP_AT, before the command
 * processor runs, write out/gnm/frame.me1cap = header, the submit list and every guest memory
 * range the GPU can reference (image/stacks, heap, direct memory) at its guest address.
 *   "ME1FRAME" u32 version=1 u32 nsub u32 nrange u32 0
 *   nsub x {u64 dcb, u64 dcb_bytes, u64 ccb, u64 ccb_bytes}
 *   nrange x {u64 addr, u64 bytes, bytes of data} */
/* Capture a frame well inside the continuous render loop.  Submit 20 still carries
 * initialization; 150 is reached by the running game and contains the steady-state
 * UI/material composition with its own shader and color-target state. */
#define FULLCAP_AT 150
uint64_t me1_heap_top(void), me1_direct_top(void);
static void full_capture(uint32_t count, const uint64_t *sub) {
    const char *path = "out/gnm/frame.me1cap";
    uint64_t ob[3] = {(uint64_t)(uintptr_t)path, 5, 20};
    int64_t fd = sh(0x01, ob);
    if (fd < 0) { me1_log("[gnm] full capture: open failed ", 0); return; }
    /* Shader program registers in the captured DCB resolve to the guest
     * window around 0x0a4xxxx/0x0bfxxxx.  The old image-only limit at
     * 0x09000000 dropped those pages, making offline shader replay unable to
     * resolve otherwise valid GPU addresses.  Extend up to the heap base;
     * this remains disjoint from the following heap range.  Compute V# tables
     * also live below 0x400000, so capture that low guest region as well. */
    uint64_t ranges[4][2] = {{0x0, 0x400000},
                             {0x400000, 0x10000000 - 0x400000},
                             {0x10000000, me1_heap_top() - 0x10000000},
                             {0x40000000, me1_direct_top() - 0x40000000}};
    uint32_t head[6] = {0x4631454d, 0x454d4152, 1, count, 4, 0};   /* "ME1FRAME" */
    int failed = cap_write_all(fd, head, sizeof head) ||
                 cap_write_all(fd, sub, 32ull * count);
    for (int r = 0; r < 4 && !failed; r++) {
        failed = cap_write_all(fd, ranges[r], sizeof ranges[r]) ||
                 cap_write_all(fd, guest + ranges[r][0], ranges[r][1]);
    }
    uint64_t cb[1] = {(uint64_t)fd};
    sh(0x02, cb);
    if (failed) { me1_log("[gnm] full capture: write failed ", 0); return; }
    me1_log("[gnm] full capture written, heap bytes=", ranges[1][1]);
    me1_log("      direct bytes=", ranges[2][1]);
}

static void submit_locked(uint32_t count, uint64_t dcb_addrs, uint64_t dcb_sizes, uint64_t ccb_addrs, uint64_t ccb_sizes) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    if (lift_c2_note_first_submit) lift_c2_note_first_submit();
#endif
#if defined(ME1_C2_SKIP_CPU_PM4) && ME1_C2_SKIP_CPU_PM4 && defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    if (lift_c2_early_flip_active && lift_c2_early_flip_active() &&
        (&lift_vc_active && __atomic_load_n(&lift_vc_active, __ATOMIC_ACQUIRE))) {
        st_submits++;
        return;
    }
#endif
    if (st_submits == FULLCAP_AT) {
        uint64_t sub[16 * 4];
        uint32_t k = 0;
        for (uint32_t i = 0; i < count && i < 16; i++, k++) {
            sub[4 * i + 0] = gok(dcb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + dcb_addrs))[i] : 0;
            sub[4 * i + 1] = gok(dcb_sizes, 4 * (i + 1)) ? gp32(dcb_sizes)[i] : 0;
            sub[4 * i + 2] = ccb_addrs && gok(ccb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + ccb_addrs))[i] : 0;
            sub[4 * i + 3] = ccb_sizes && gok(ccb_sizes, 4 * (i + 1)) ? gp32(ccb_sizes)[i] : 0;
        }
        full_capture(k, sub);
    }
    for (uint32_t i = 0; i < count && i < 16; i++) {
        uint64_t da = gok(dcb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + dcb_addrs))[i] : 0;
        uint32_t ds = gok(dcb_sizes, 4 * (i + 1)) ? gp32(dcb_sizes)[i] : 0;
        uint64_t ca = ccb_addrs && gok(ccb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + ccb_addrs))[i] : 0;
        uint32_t cs = ccb_sizes && gok(ccb_sizes, 4 * (i + 1)) ? gp32(ccb_sizes)[i] : 0;
        if (da && ds) live_append(da, ds);   /* frame stream for the live replay player */
        if (ca && cs) live_append(ca, cs);
        uint64_t d0 = st_draws;
        if (ca && cs) process_locked(ca, cs / 4, 0);
        if (da && ds) process_locked(da, ds / 4, 0);
        if (captured < CAPTURE_MAX && da && ds && gok(da, ds)) {
            char nm[64];
            cap_name(nm, "out/gnm/submit_", captured, i, "_dcb.pm4");
            cap_write(nm, guest + da, ds);
            if (ca && cs && gok(ca, cs)) { cap_name(nm, "out/gnm/submit_", captured, i, "_ccb.pm4"); cap_write(nm, guest + ca, cs); }
            me1_log("[gnm] captured submit dcb bytes=", ds);
            me1_log("      draws=", st_draws - d0);
        }
    }
    if (captured < CAPTURE_MAX) captured++;
    st_submits++;
    if (st_submits <= 4 || (st_submits & 255) == 0) {
        me1_log("[gnm] submits=", st_submits);
        me1_log("      draws=", st_draws);
        me1_log("      dispatches=", st_dispatches);
        me1_log("      labels=", st_labels);
        me1_log("      label_split=", st_label_split);
        me1_log("      bad=", st_bad);
    }
}

static uint64_t gstr_len(uint64_t a) { uint64_t n = 0; while (gok(a + n, 1) && guest[a + n] && n < 4096) n++; return n; }

static void submit(uint32_t count,uint64_t da,uint64_t ds,uint64_t ca,uint64_t cs){
    gnm_enter();submit_locked(count,da,ds,ca,cs);gnm_leave();
}

static int marker(uint32_t *c, uint32_t size, uint64_t str, uint32_t kind) {
    if (!c || !gok(str, 1)) return -1;
    uint64_t len = gstr_len(str);
    uint32_t psize = (uint32_t)(((len + 8) >> 2) + ((len + 0xc) >> 3) * 2);
    if (psize + 2 != size) return -1;
    c[0] = hdr(IT_NOP, psize, 0, 0);
    c[1] = kind;
    uint8_t *d = (uint8_t *)&c[2];
    for (uint64_t i = 0; i < psize * 4ull; i++) d[i] = i <= len ? (i < len ? guest[str + i] : 0) : 0;
    return 0;
}

/* VideoOut observation (P-D38): log the display buffers (address + attribute) the engine
 * registers and count flips; return values stay those of the generic path (0). */
static uint64_t vo_flips;

/* Scanline checksum (P-D42): FNV-1a over the first 64 KiB of the flipped buffer, so the
 * UART log shows the exact frame where the engine starts writing real pixels (hash != 0
 * and changing between flips) instead of the zeroed buffer it registered at startup. */
#define VO_MAX_BUFFERS 16
#define VO_HASH_BYTES (64u * 1024u)
static uint64_t vo_addr[VO_MAX_BUFFERS];
static uint32_t vo_addr_count;
static uint32_t vo_last_hash[VO_MAX_BUFFERS];

static uint32_t fnv1a32(const uint8_t *p, uint64_t n) {
    uint32_t h = 2166136261u;
    for (uint64_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

/* P-D42: raw dump of the 1080p framebuffer at 0xb520000 after the first submit flip.
 * RegisterBuffers supplies pitch/height, so the size follows the engine's own attributes;
 * this gives the renderer team the GPU-written pixels without a full frame snapshot.
 * Switch presents through VideoOut's render hook and has no semihost file sink. */
#if !defined(__SWITCH__)
#define VO_VRAM_ADDR 0xb520000ull
static uint64_t vo_fb_bytes = 1920ull * 1080ull * 4ull;
static int vram_dumped;
static void vram_dump_once(void) {
    if (vram_dumped) return;
    vram_dumped = 1;
    if (!gok(VO_VRAM_ADDR, vo_fb_bytes)) {
        me1_log("[vo] vram dump: range invalid bytes=", vo_fb_bytes);
        return;
    }
    static const char path[] = "out/gnm/vram_0xb520000.bin";
    uint64_t ob[3] = {(uint64_t)(uintptr_t)path, 5, sizeof path - 1}; /* SYS_OPEN, binary write */
    int64_t fd = sh(0x01, ob);
    if (fd < 0) {
        me1_log("[vo] vram dump: open failed ", 0);
        return;
    }
    uint64_t wb[3] = {(uint64_t)fd, (uint64_t)(uintptr_t)(guest + VO_VRAM_ADDR), vo_fb_bytes};
    sh(0x05, wb);                                          /* SYS_WRITE */
    uint64_t cb[1] = {(uint64_t)fd};
    sh(0x02, cb);                                          /* SYS_CLOSE */
    me1_log("[vo] vram dump written bytes=", vo_fb_bytes);
}
#endif

static int me1_videoout_observe_locked(const char *n, const uint64_t *a) {
    if (seq(n, "SetBufferAttribute")) {
        /* (attribute, pixelFormat, tilingMode, aspectRatio, width, height,
         *  pitchInPixel); x86 R8/R9 are saved in a[10]/a[11], and the
         * seventh argument is [guest RSP+8]. */
        uint64_t p = a[5];
#ifdef LIFT_PROFILE_ME2
        uint32_t pitch = (a[7] && a[7] <= GNM_GUEST_SIZE - 12 && gok(a[7] + 8, 4))
            ? *(uint32_t *)(void *)(guest + a[7] + 8) : 0;
#else
        uint32_t pitch = (a[7] + 8 < GNM_GUEST_SIZE)
            ? *(uint32_t *)(void *)(guest + a[7] + 8) : 0;
#endif
        if (gok(p, 40)) {
            uint32_t *v = gp32(p);
            v[0] = (uint32_t)a[4]; v[1] = (uint32_t)a[3];
            v[2] = (uint32_t)a[2]; v[3] = (uint32_t)a[10];
            v[4] = (uint32_t)a[11]; v[5] = pitch; v[6] = 0;
            v[7] = 0; v[8] = 0; v[9] = 0;
        }
        return 0;
    } else if (seq(n, "RegisterBuffers")) {
        /* (handle, startIndex, const void *const *addresses, int bufferNum, const attr *) */
        uint64_t addrs = a[3], num = a[2] & 0xffffffff;
        /* R8 is shim_args[1].  a[10] is the saved guest x11 scratch register,
         * not a call argument. */
        uint64_t attr = a[1];
        uint32_t start = (uint32_t)a[4];
        me1_log("[vo] RegisterBuffers start=", start);
        me1_log("     attr_ptr=", attr);
        me1_log("     num=", num);
        vo_addr_count = 0;
        for (uint64_t i = 0; i < num && i < VO_MAX_BUFFERS; i++) {
            if (!gok(addrs + 8 * i, 8)) continue;
            uint64_t ad = ((uint64_t *)(void *)(guest + addrs))[i];
            me1_log("     addr=", ad);
            uint32_t idx = start + (uint32_t)i;
            if (idx < VO_MAX_BUFFERS) vo_addr[idx] = ad;
            if (idx + 1 > vo_addr_count) vo_addr_count = idx + 1;
        }
        if (gok(attr, 32)) {   /* pixelFormat, tilingMode, aspectRatio, width, height, pitchInPixel, option */
            const uint32_t *t = gp32(attr);
            for (int i = 0; i < 8; i++) me1_log("     attr dw=", t[i]);
            me1_log("     pixelFormat=", t[0]); me1_log("     tiling=", t[1]);
            me1_log("     width=", t[3]); me1_log("     height=", t[4]); me1_log("     pitch=", t[5]);
#if !defined(__SWITCH__)
            if (t[4] && t[5]) vo_fb_bytes = (uint64_t)t[5] * t[4] * 4ull;
#endif
            if (captured < CAPTURE_MAX) cap_write("out/gnm/videoout_attr.bin", t, 32);
        }
    } else if (seq(n, "SubmitFlip")) {
        gnm_flush_vc_inval_tls();
        vo_flips++;
        uint32_t idx = (uint32_t)a[4];
        uint64_t addr = idx < vo_addr_count ? vo_addr[idx] : 0;
        uint32_t hash = 0;
        if (addr && gok(addr, VO_HASH_BYTES))
            hash = fnv1a32((const uint8_t *)(const void *)(guest + addr), VO_HASH_BYTES);
        uint32_t changed = 0;
        if (idx < VO_MAX_BUFFERS) {
            changed = hash != vo_last_hash[idx];
            vo_last_hash[idx] = hash;
        }
        me1_log("[vo] SubmitFlip n=", vo_flips);
        me1_log("     buf=", idx);
        me1_log("     addr=", addr);
        me1_log("     hash=", hash);
        me1_log("     changed=", changed);
        {   /* guest-time stamp (ms) so flip-to-flip pauses can be read from the log */
            uint64_t c, fq;
#ifdef LIFT_PROFILE_ME2
            __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));
#else
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c));
#endif
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(fq));
            me1_log("     t_ms=", fq ? c / (fq / 1000u ? fq / 1000u : 1u) : 0);
        }
#if !defined(__SWITCH__)
        /* Live host feed: [1-byte sequence][1920*1080*4 RGBA bytes].  Keep
         * this on the existing semihost channel so the bare runtime needs no
         * new filesystem syscall; me1_replay --live polls the same path. */
        if (addr && gok(addr, 1920ull * 1080ull * 4ull)) {
            const char *live_path = "out/gnm/me1_fb.raw";
            uint64_t path_len = 0;
            while (live_path[path_len]) path_len++;
            uint64_t ob[3] = {(uint64_t)(uintptr_t)live_path, 5, path_len};
            int64_t fd = sh(0x01, ob);
            if (fd >= 0) {
                uint8_t sequence = (uint8_t)vo_flips;
                uint64_t wb[3] = {(uint64_t)fd, (uint64_t)(uintptr_t)&sequence, 1};
                sh(0x05, wb);
                wb[1] = (uint64_t)(uintptr_t)(guest + addr);
                wb[2] = 1920ull * 1080ull * 4ull;
                sh(0x05, wb);
                uint64_t cb[1] = {(uint64_t)fd};
                sh(0x02, cb);
            }
        }
        vram_dump_once();       /* first flipped frame: raw VRAM snapshot */
#endif
        live_flush();           /* publish this frame's PM4 ring and reset it */
        /* P-D44: wake queues waiting on this handle's flip event (libc_shims.c) */
        gnm_leave();lift_sync_assert_unlocked();
        me1_equeue_signal_flip((int32_t)a[5], a[2]);
        gnm_enter();
    }
    return 0;
}

static int me1_videoout_observe(const char *n,const uint64_t *a){
    /* Other VideoOut names route to their own EQ domain or no-op fallback. */
    if(!seq(n,"SetBufferAttribute") && !seq(n,"RegisterBuffers") && !seq(n,"SubmitFlip"))return 0;
    gnm_enter();int result=me1_videoout_observe_locked(n,a);gnm_leave();return result;
}

/* Returns 1 if `name` is a GnmDriver import handled here (*ret = RAX). a[] as in hle_dispatch. */
int me1_gnm_dispatch(const char *name, const uint64_t *a, uint64_t *ret) {
    if (name[0] == 's' && name[1] == 'c' && name[2] == 'e' && name[3] == 'V' && name[4] == 'i' &&
        name[5] == 'd' && name[6] == 'e' && name[7] == 'o' && name[8] == 'O' && name[9] == 'u' && name[10] == 't')
        return me1_videoout_observe(name + 11, a);
    if (name[0] != 's' || name[1] != 'c' || name[2] != 'e' || name[3] != 'G' || name[4] != 'n' || name[5] != 'm')
        return 0;
    const char *n = name + 6;
#define IS(s) seq(n, s)
    uint64_t rdi = a[5], rsi = a[4], rdx = a[3], rcx = a[2], r8 = a[10], r9 = a[11];
    uint64_t sp = a[7];
    uint32_t *c = gok(rdi, 4) ? gp32(rdi) : 0;
    uint32_t size = (uint32_t)rsi;
    int64_t r = 0;
    const uint32_t *regs = gok(rdx, 64) ? gp32(rdx) : 0;

    if (IS("DrawIndexAuto")) {
        if (c && size == 7 && (rcx & 0x1ffffffe) == 0) {
            c[0] = hdr(IT_DRAW_INDEX_AUTO, 1, 0, 0); c[1] = (uint32_t)rdx; c[2] = 2;
            nop(c + 3, 3);
        } else r = -1;
    } else if (IS("DrawIndex")) {
        if (c && size == 10 && rcx && !(rcx & 1) && (r8 & 0x1ffffffe) == 0) {
            c[0] = hdr(IT_DRAW_INDEX_2, 4, 0, 0);
            c[1] = (uint32_t)rdx; c[2] = (uint32_t)rcx; c[3] = (uint32_t)(rcx >> 32); c[4] = (uint32_t)rdx; c[5] = 0;
            nop(c + 6, 3);
        } else r = -1;
    } else if (IS("DrawIndexOffset")) {
        if (c && size == 9) {
            c[0] = hdr(IT_DRAW_INDEX_OFFSET_2, 3, 0, r8 & 1);
            c[1] = (uint32_t)rcx; c[2] = (uint32_t)rdx; c[3] = (uint32_t)rcx; c[4] = 0;
            nop(c + 5, 3);
        } else r = -1;
    } else if (IS("DrawIndirect") || IS("DrawIndexIndirect")) {
        static const uint32_t sgpr_off[7] = {0, 0, 0x4c, 0, 0xcc, 0, 0x14c};
        uint64_t flags = gok(sp + 8, 8) ? *(uint64_t *)(void *)(guest + sp + 8) : 0;  /* 7th arg */
        if (c && size == 9 && rcx < 7 && r8 < 16 && r9 < 16) {
            int idx = IS("DrawIndexIndirect");
            c[0] = hdr(idx ? IT_DRAW_INDEX_INDIRECT : IT_DRAW_INDIRECT, 3, 0, flags & 1);
            c[1] = (uint32_t)rdx;
            c[2] = r8 ? ((uint32_t)r8 & 0xffff) + sgpr_off[rcx] : 0;
            c[3] = r9 ? ((uint32_t)r9 & 0xffff) + sgpr_off[rcx] : 0;
            c[4] = idx ? 0 : 2;
            nop(c + 5, 3);
        } else r = -1;
    } else if (IS("SetVsShader") || IS("UpdateVsShader")) {
        uint32_t mod = (uint32_t)rcx;
        if (!c || size <= 0x1c || !regs || (mod & 0xfcfffc3f) || regs[1]) r = -1;
        else {
            uint32_t var = mod == 0 ? regs[2] : (regs[2] & 0xfcfffc3f) | mod;
            c = SH2(c, 0x48, regs[0], 0);
            c = SH2(c, 0x4a, var, regs[3]);
            if (IS("SetVsShader")) {
                c = CTX1(c, 0x207, regs[6]); c = CTX1(c, 0x1b1, regs[4]); c = CTX1(c, 0x1c3, regs[5]);
            } else {
                c = nop_upd(c, 0xc01e0207u, &regs[6], 1); c = nop_upd(c, 0xc01e01b1u, &regs[4], 1);
                c = nop_upd(c, 0xc01e01c3u, &regs[5], 1);
            }
            nop(c, 11);
        }
    } else if (IS("SetPsShader350") || IS("UpdatePsShader350")) {
        int upd = IS("UpdatePsShader350");
        if (!c || size <= 0x27) r = -1;
        else if (!rdx) {
            c = SH2(c, 8, 0, 0);
            c = upd ? nop_upd(c, 0xc01e0203u, (uint32_t[]){0}, 1) : CTX1(c, 0x203, 0);
            c = CTX1(c, 0x8f, 0xf);
            nop(c, 0x1d);
        } else if (!regs || regs[1]) r = -1;
        else {
            c = SH2(c, 8, regs[0], 0);
            c = SH2(c, 10, regs[2], regs[3]);
            if (!upd) {
                c = CTX2(c, 0x1c4, regs[4], regs[5]); c = CTX2(c, 0x1b3, regs[6], regs[7]);
                c = CTX1(c, 0x1b6, regs[8]); c = CTX1(c, 0x1b8, regs[9]);
                c = CTX1(c, 0x203, regs[10]); c = CTX1(c, 0x8f, regs[11]);
            } else {
                c = nop_upd(c, 0xc01e01c4u, &regs[4], 2); c = nop_upd(c, 0xc01e01b3u, &regs[6], 2);
                c = nop_upd(c, 0xc01e01b6u, &regs[8], 1); c = nop_upd(c, 0xc01e01b8u, &regs[9], 1);
                c = nop_upd(c, 0xc01e0203u, &regs[10], 1); c = nop_upd(c, 0xc01e008fu, &regs[11], 1);
            }
            nop(c, 11);
        }
    } else if (IS("SetCsShaderWithModifier")) {
        uint32_t mod = (uint32_t)rcx;
        if (!c || size <= 0x18 || !regs || (mod & 0xfffffc3fu) || regs[1]) r = -1;
        else {
            c = SH2(c, 0x20c, regs[0], 0);
            c = SH2(c, 0x212, mod == 0 ? regs[2] : (regs[2] & 0xfffffc3fu) | mod, regs[3]);
            c = SH3(c, 0x207, regs[4], regs[5], regs[6]);
            nop(c, 11);
        }
    } else if (IS("DispatchDirect")) {
        if (c && size == 9 && (int32_t)((uint32_t)rdx | (uint32_t)rcx | (uint32_t)r8) > -1) {
            c[0] = hdr(IT_DISPATCH_DIRECT, 3, 1, r9 & 1);
            c[1] = (uint32_t)rdx; c[2] = (uint32_t)rcx; c[3] = (uint32_t)r8; c[4] = ((uint32_t)r9 & 0x18) + 1;
            nop(c + 5, 3);
        } else r = -1;
    } else if (IS("DispatchIndirect")) {
        if (c && size == 7) {
            c[0] = hdr(IT_DISPATCH_INDIRECT, 1, 1, rcx & 1);
            c[1] = (uint32_t)rdx; c[2] = ((uint32_t)rcx & 0x18) + 1;
            nop(c + 3, 3);
        } else r = -1;
    } else if (IS("DrawInitDefaultHardwareState350")) {
        if (!c || size < HW_INIT_PACKET_SIZE) r = 0;
        else {
            static const uint32_t clear_seq[12] = {0xc0012800u, 0x80000000u, 0x80000000u, 0xc0001200u, 0u, 0xc0055800u,
                                                   0x2ec47fc0u, 0xffffffffu, 0u, 0u, 0u, 10u};
            uint32_t *e = c + HW_INIT_PACKET_SIZE;
            for (int i = 0; i < 12; i++) *c++ = clear_seq[i];
            for (unsigned i = 2; i < sizeof(InitSequence350) / 4; i++) *c++ = InitSequence350[i];
            nop(c, (uint32_t)(e - c - 1));
            r = HW_INIT_PACKET_SIZE;
        }
    } else if (IS("DrawInitToDefaultContextState400")) {
        if (!c || size != 0x100) r = 0;
        else {
            for (unsigned i = 0; i < sizeof(CtxInitSequence400) / 4; i++) c[i] = CtxInitSequence400[i];
            r = 0x100;
        }
    } else if (IS("DispatchInitDefaultHardwareState")) {
        if (!c || size < HW_INIT_PACKET_SIZE) r = 0;
        else {
            c = CSH1(c, 0x216, 0xffffffffu); c = CSH1(c, 0x217, 0xffffffffu); c = CSH1(c, 0x215, 0x170u);
            c[0] = hdr(IT_ACQUIRE_MEM, 5, 0, 0);
            c[1] = 0x28000000u; c[2] = 0; c[3] = 0; c[4] = 0; c[5] = 0; c[6] = 0xa;
            c += 7;
            c[0] = hdr(IT_NOP, 0xef - 1, 0, 0); c[1] = 0;
            r = HW_INIT_PACKET_SIZE;
        }
    } else if (IS("SetVgtControl")) {
        if (!c || size != 3 || rdx >= 0x100 || (r8 | rcx) >= 2) r = -1;
        else CTX1(c, 0x2aa, (((uint32_t)rcx & 1) << 16) | ((uint32_t)rdx & 0xffff));
    } else if (IS("ResetVgtControl")) {
        if (!c || size != 3) r = -1; else CTX1(c, 0x2aa, 0xff);
    } else if (IS("InsertWaitFlipDone")) {
        /* sceVideoOut buffer labels are not modelled yet: wait on a label that is always 0 */
        static uint64_t zero_label_guest;
        if (size != 7 || !c) r = -1;
        else {
            c[0] = hdr(IT_WAIT_REG_MEM, 5, 0, 0); c[1] = 0x13;
            c[2] = (uint32_t)zero_label_guest; c[3] = (uint32_t)(zero_label_guest >> 32);
            c[4] = 0; c[5] = 0xffffffffu; c[6] = 10;
        }
    } else if (IS("InsertPushMarker")) {
        r = marker(c, size, rdx, MARKER_PUSH);
    } else if (IS("InsertSetMarker")) {
        r = marker(c, size, rdx, MARKER_SET);
    } else if (IS("InsertPopMarker")) {
        if (c && size == 6) { c[0] = hdr(IT_NOP, 4, 0, 0); c[1] = MARKER_POP; c[2] = c[3] = c[4] = c[5] = 0; }
        else r = -1;
    } else if (IS("SubmitCommandBuffers") || IS("SubmitCommandBuffersForWorkload")) {
        TRACE_GNM(0);
        int wl = IS("SubmitCommandBuffersForWorkload");   /* (workload, count, dcb, dcbsz, ccb, ccbsz) */
        gnm_flush_vc_inval_tls();
        if (wl) submit((uint32_t)rsi, rdx, rcx, r8, r9);
        else submit((uint32_t)rdi, rsi, rdx, rcx, r8);
    } else if (IS("SubmitAndFlipCommandBuffers") || IS("SubmitAndFlipCommandBuffersForWorkload")) {
        TRACE_GNM(1);
        int wl = IS("SubmitAndFlipCommandBuffersForWorkload");
        gnm_flush_vc_inval_tls();
        if (wl) submit((uint32_t)rsi, rdx, rcx, r8, r9);
        else submit((uint32_t)rdi, rsi, rdx, rcx, r8);
        gnm_enter();
        me1_gnm_flips++;
        gnm_leave();
    } else if (IS("SubmitDone") || IS("AreSubmitsAllowed")) {
        TRACE_GNM(IS("SubmitDone") ? 2 : 3);
        r = IS("AreSubmitsAllowed") ? 1 : 0;
    } else if (IS("GetGpuCoreClockFrequency")) {
        r = 800000000;
    } else {
        return 0;   /* not handled here: falls back to the generic path */
    }
#undef IS
    *ret = (uint64_t)r;
    return 1;
}
