#include "lift_terminal_runtime.h"
/* Crash report for runtime-lift.nro: when any thread takes a CPU exception, libnx runs
 * __libnx_exception_handler on its own stack.  We write a plain-text report straight to the SD log fd
 * (write(2), no printf/malloc/stdio: the faulting thread may hold their locks) and terminate with
 * svcExitProcess.  NEVER svcReturnFromException (bad SVC, freezes the console).
 *
 * Pattern adapted from OpenBLOPS-NX src/nx/nx_main.cpp:406-533 (GPL-3.0; repo is GPL-3.0, decision #21).
 *
 * Output (sdmc:/<name>.log, via lift_log_fd): LIFT_CRASH header, error_desc name, pc/lr as elf+0x..., far,
 * esr, pstate, sp and 29 GPRs. No stack scan. elf+0x is relative to the start
 * of the memory block that holds this handler (the NRO text), so it matches `nm`/the linker map of the ELF. */
#include <switch.h>
#include "lift_session.h"
#include "lift_abort_context.h"
#include "lift_cpu_fault.h"
#include <stdalign.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int lift_log_fd(void);
#ifdef LIFT_PROFILE_ME2
extern void lift_me2_svc_exit_process(const char *kind) __attribute__((noreturn));
#endif

/* Leave ample room for the formatter and the libnx exception entry itself. */
alignas(16) u8 __nx_exception_stack[0x20000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
u32 __nx_exception_ignoredebug = 1;

static ThreadExceptionDump g_dump;
static volatile int g_in_handler;
static char g_line[512];
static u64 g_text_base, g_text_end;

static int g_fd = -1;
static int g_crash_fd = -1;
static volatile int g_clean_exit;

#define TANDA_ESTADO_PATH "/switch/tanda/estado.txt"
#define TANDA_RESUMEN_PATH "/switch/tanda/resumen.txt"
static char g_tanda_launcher[512];
static int g_tanda_return_active;
static int g_tanda_exit_entered;
static int g_tanda_exit_done;
static _Thread_local int tls_tanda_exit_owner;
static int g_tanda_reason_claimed;
static char g_tanda_crash_reason[128];
static int g_tanda_test_hang_active;
static int g_tanda_stop_requested;

void lift_tanda_set_return_path(const char *launcher_path) {
    if (!launcher_path || !launcher_path[0]) return;
    size_t len = strlen(launcher_path);
    if (len >= sizeof g_tanda_launcher) return;
    memcpy(g_tanda_launcher, launcher_path, len + 1);
    __atomic_store_n(&g_tanda_return_active, 1, __ATOMIC_RELEASE);
}

int lift_tanda_is_return_active(void) {
    return __atomic_load_n(&g_tanda_return_active, __ATOMIC_ACQUIRE) && g_tanda_launcher[0] != '\0';
}

void lift_tanda_note_crash_reason(const char *reason) {
    if (!reason || !reason[0]) return;
    if (__atomic_exchange_n(&g_tanda_reason_claimed, 1, __ATOMIC_ACQ_REL)) return;
    size_t i = 0;
    for (; i + 1 < sizeof g_tanda_crash_reason && reason[i]; i++) {
        char c = reason[i];
        g_tanda_crash_reason[i] = (c == '\n' || c == '\r') ? ' ' : c;
    }
    g_tanda_crash_reason[i] = '\0';
}

void lift_tanda_set_hang_test(int active) {
    __atomic_store_n(&g_tanda_test_hang_active, active ? 1 : 0, __ATOMIC_RELEASE);
}

int lift_tanda_hang_test_active(void) {
    return __atomic_load_n(&g_tanda_test_hang_active, __ATOMIC_ACQUIRE);
}

int lift_tanda_stop_requested(void) {
    return __atomic_load_n(&g_tanda_stop_requested, __ATOMIC_ACQUIRE);
}

int lift_tanda_is_exit_owner(void) {
    return tls_tanda_exit_owner != 0;
}

void lift_tanda_hang_park(void) {
    while (!__atomic_load_n(&g_tanda_stop_requested, __ATOMIC_ACQUIRE)) {
        svcSleepThread(50000000ll);
    }
}

static size_t tanda_append(char *dst, size_t pos, size_t cap, const char *s) {
    if (!s) return pos;
    while (*s && pos + 1 < cap) dst[pos++] = *s++;
    return pos;
}

static size_t tanda_append_sanitized(char *dst, size_t pos, size_t cap, const char *s) {
    if (!s) return pos;
    while (*s && pos + 1 < cap) {
        char c = *s++;
        if (c == '\n' || c == '\r') c = ' ';
        dst[pos++] = c;
    }
    return pos;
}

static void tanda_write_all(int fd, const char *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, buf + off, n - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

static void tanda_copy_line(char *dst, size_t cap, const char *src, size_t len) {
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

extern int lift_threads_leave_game(uint32_t drain_ms, uint32_t force_ms) __attribute__((weak));
extern void lift_leave_request_lockfree(int level) __attribute__((weak));
extern void lift_tanda_runtime_signal_stop(void) __attribute__((weak));
extern void lift_tanda_runtime_quiesce(void) __attribute__((weak));
extern void lift_audio_cleanup(void) __attribute__((weak));
extern void lift_audio_request_stop(void) __attribute__((weak));
extern void lift_rumble_shutdown(void) __attribute__((weak));
extern void lift_terminal_stop_heartbeat(void) __attribute__((weak));
extern void lift_terminal_request_stop_heartbeat(void) __attribute__((weak));
extern void lift_trace_capture_shutdown(void) __attribute__((weak));
extern void lift_capture_exit_finalize(void) __attribute__((weak));
extern int lift_vc_bridge_try_stop(void) __attribute__((weak));
extern void lift_vc_bridge_request_stop(void) __attribute__((weak));
extern void lift_async_present_request_stop(void) __attribute__((weak));
extern void lift_pc_sampler_dump_all_threads(const char *reason) __attribute__((weak));

/* Reentrant-safe terminal return to tanda_launcher on crash/hang (--tanda-return only). */
void lift_tanda_fatal_exit_ex(const char *kind, const char *motivo, int in_exception) {
    if (!lift_tanda_is_return_active()) return;
    if (__atomic_exchange_n(&g_tanda_exit_entered, 1, __ATOMIC_ACQ_REL)) {
        if (!tls_tanda_exit_owner) {
            for (int i = 0; i < 200; i++) {
                if (__atomic_load_n(&g_tanda_exit_done, __ATOMIC_ACQUIRE)) break;
                svcSleepThread(10000000ll);
            }
            svcExitThread();
        }
        _exit(0);
    }
    tls_tanda_exit_owner = 1;

    const char *k = (kind && kind[0]) ? kind : "CRASH";
    const char *m = (motivo && motivo[0]) ? motivo
                  : (g_tanda_crash_reason[0] ? g_tanda_crash_reason : "abort");

    char idx_line[64] = {0};
    char cur_line[576] = {0};
    int rfd = open(TANDA_ESTADO_PATH, O_RDONLY);
    if (rfd >= 0) {
        char rbuf[1024];
        ssize_t rn = read(rfd, rbuf, sizeof(rbuf) - 1);
        close(rfd);
        if (rn > 0) {
            rbuf[rn] = '\0';
            size_t start = 0;
            for (size_t i = 0; i <= (size_t)rn; i++) {
                if (i == (size_t)rn || rbuf[i] == '\n') {
                    size_t len = i - start;
                    while (len > 0 && rbuf[start + len - 1] == '\r') len--;
                    if (len >= 6 && memcmp(rbuf + start, "INDEX=", 6) == 0) {
                        tanda_copy_line(idx_line, sizeof idx_line, rbuf + start, len);
                    } else if (len >= 8 && memcmp(rbuf + start, "CURRENT=", 8) == 0) {
                        tanda_copy_line(cur_line, sizeof cur_line, rbuf + start, len);
                    }
                    start = i + 1;
                }
            }
        }
    }

    char out[1024];
    size_t pos = 0;
    if (idx_line[0]) {
        pos = tanda_append(out, pos, sizeof out, idx_line);
        pos = tanda_append(out, pos, sizeof out, "\n");
    }
    if (cur_line[0]) {
        pos = tanda_append(out, pos, sizeof out, cur_line);
        pos = tanda_append(out, pos, sizeof out, "\n");
    }
    pos = tanda_append(out, pos, sizeof out, "STATUS=");
    pos = tanda_append_sanitized(out, pos, sizeof out, k);
    pos = tanda_append(out, pos, sizeof out, " ");
    pos = tanda_append_sanitized(out, pos, sizeof out, m);
    if (pos < sizeof out) out[pos++] = '\n';

    int renamed = 0;
    int efd = open(TANDA_ESTADO_PATH ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (efd >= 0) {
        tanda_write_all(efd, out, pos);
        fsync(efd);
        close(efd);
        if (rename(TANDA_ESTADO_PATH ".tmp", TANDA_ESTADO_PATH) == 0) {
            renamed = 1;
        } else {
            unlink(TANDA_ESTADO_PATH ".tmp");
        }
    }
    if (!renamed) {
        efd = open(TANDA_ESTADO_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (efd >= 0) {
            tanda_write_all(efd, out, pos);
            fsync(efd);
            close(efd);
        }
    }

    char rline[256];
    size_t rpos = 0;
    rpos = tanda_append_sanitized(rline, rpos, sizeof rline, k);
    rpos = tanda_append(rline, rpos, sizeof rline, " ");
    rpos = tanda_append_sanitized(rline, rpos, sizeof rline, m);
    if (rpos < sizeof rline) rline[rpos++] = '\n';

    int afd = open(TANDA_RESUMEN_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (afd >= 0) {
        tanda_write_all(afd, rline, rpos);
        fsync(afd);
        close(afd);
    }

    char next_argv[640];
    size_t npos = 0;
    npos = tanda_append(next_argv, npos, sizeof next_argv, "\"");
    npos = tanda_append(next_argv, npos, sizeof next_argv, g_tanda_launcher);
    npos = tanda_append(next_argv, npos, sizeof next_argv, "\" --next");
    next_argv[npos] = '\0';
    (void)envSetNextLoad(g_tanda_launcher, next_argv);

    __atomic_store_n(&g_tanda_stop_requested, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_tanda_test_hang_active, 0, __ATOMIC_RELEASE);
    if (lift_tanda_runtime_signal_stop) lift_tanda_runtime_signal_stop();
    if (lift_audio_request_stop) lift_audio_request_stop();
    if (lift_vc_bridge_request_stop) lift_vc_bridge_request_stop();
    if (lift_async_present_request_stop) lift_async_present_request_stop();

    if (in_exception) {
        if (lift_leave_request_lockfree) lift_leave_request_lockfree(2);
        if (lift_terminal_request_stop_heartbeat) lift_terminal_request_stop_heartbeat();
        svcSleepThread(200000000ll);
    } else {
        if (lift_pc_sampler_dump_all_threads) lift_pc_sampler_dump_all_threads(motivo ? motivo : "fatal");
        if (lift_threads_leave_game) (void)lift_threads_leave_game(500u, 1500u);
        if (lift_tanda_runtime_quiesce) lift_tanda_runtime_quiesce();
        if (lift_audio_cleanup) lift_audio_cleanup();
        if (lift_rumble_shutdown) lift_rumble_shutdown();
        if (lift_terminal_stop_heartbeat) lift_terminal_stop_heartbeat();
        if (lift_trace_capture_shutdown) lift_trace_capture_shutdown();
        if (lift_capture_exit_finalize) lift_capture_exit_finalize();
        if (lift_vc_bridge_try_stop) (void)lift_vc_bridge_try_stop();
    }

    __atomic_store_n(&g_tanda_exit_done, 1, __ATOMIC_RELEASE);
    _exit(0);
}

void lift_tanda_fatal_exit(const char *kind, const char *motivo) {
    lift_tanda_fatal_exit_ex(kind, motivo, 0);
}

static void resolve_crash_report_path(char *path, size_t cap) {
    if (!lift_session_path(path, cap, "crash_report.log")) {
        static const char fallback[] = "/me1/crash_report.log";
        size_t n = sizeof(fallback);
        if (n > cap) n = cap;
        memcpy(path, fallback, n);
        if (cap) path[cap - 1] = '\0';
    }
}

static void write_all_fsync(int fd, const char *s, size_t n) {
    if (fd < 0 || !s || !n) return;
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, s + off, n - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        off += (size_t)w;
    }
    fsync(fd);
}

static void open_crash_report_fd(void) {
    if (g_crash_fd >= 0) return;
    char path[512];
    resolve_crash_report_path(path, sizeof path);
    g_crash_fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
}

static void close_crash_report_fd(void) {
    if (g_crash_fd >= 0) {
        fsync(g_crash_fd);
        close(g_crash_fd);
        g_crash_fd = -1;
    }
}

static void out_raw(const char *s, size_t n) {
    write_all_fsync(g_fd, s, n);
    write_all_fsync(g_crash_fd, s, n);
    svcOutputDebugString(s, n);
}

static size_t raw_put_s(char *buf, size_t pos, size_t cap, const char *s) {
    if (!s) s = "unknown";
    while (*s && pos + 1 < cap) {
        char c = *s++;
        buf[pos++] = (c == '\n' || c == '\r') ? ' ' : c;
    }
    return pos;
}

static size_t raw_put_hex(char *buf, size_t pos, size_t cap, uint64_t v) {
    static const char d[] = "0123456789abcdef";
    char t[16];
    int n = 0;
    do { t[n++] = d[v & 15]; v >>= 4; } while (v);
    pos = raw_put_s(buf, pos, cap, "0x");
    while (n && pos + 1 < cap) buf[pos++] = t[--n];
    return pos;
}

/* Stack-only raw writer (no malloc, no locks, no g_in_handler/g_line):
 * safe before std::abort() or from SIGABRT without suppressing LIFT_ABORT. */
void lift_crash_write_raw_event(const char *tag, const char *detail, uint64_t pc) {
    char buf[384];
    size_t pos = 0;
    u64 tid = 0;
    (void)svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    pos = raw_put_s(buf, pos, sizeof buf, "LIFT_RAW_FATAL tag=");
    pos = raw_put_s(buf, pos, sizeof buf, tag);
    pos = raw_put_s(buf, pos, sizeof buf, " detail=");
    pos = raw_put_s(buf, pos, sizeof buf, detail);
    pos = raw_put_s(buf, pos, sizeof buf, " pc=");
    pos = raw_put_hex(buf, pos, sizeof buf, pc);
    pos = raw_put_s(buf, pos, sizeof buf, " tid=");
    pos = raw_put_hex(buf, pos, sizeof buf, tid);
    pos = raw_put_s(buf, pos, sizeof buf, " core=");
    pos = raw_put_hex(buf, pos, sizeof buf, (u64)svcGetCurrentProcessorNumber());
    pos = raw_put_s(buf, pos, sizeof buf, " build=");
    pos = raw_put_s(buf, pos, sizeof buf, lift_session_build());
    pos = raw_put_s(buf, pos, sizeof buf, " run=");
    pos = raw_put_s(buf, pos, sizeof buf, lift_session_run());
    if (pos < sizeof buf) buf[pos++] = '\n';

    int em_fd = lift_session_emergency_fd();
    write_all_fsync(em_fd, buf, pos);
    svcOutputDebugString(buf, pos);
#ifdef LIFT_PROFILE_ME2
    {
        int mfd = open("sdmc:/me2/me2-crash.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (mfd >= 0) { write_all_fsync(mfd, buf, pos); close(mfd); }
    }
#endif

    char path[512];
    resolve_crash_report_path(path, sizeof path);
    int cr_fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (cr_fd >= 0) {
        write_all_fsync(cr_fd, buf, pos);
        close(cr_fd);
    }
}

/* tiny formatter: appends to g_line */
static size_t g_len;
static void put_s(const char *s) { while (*s && g_len < sizeof g_line - 1) g_line[g_len++] = *s++; }
static void put_hex(u64 v) {
    static const char d[] = "0123456789abcdef";
    char t[16];
    int n = 0;
    do { t[n++] = d[v & 15]; v >>= 4; } while (v);
    put_s("0x");
    while (n) { if (g_len < sizeof g_line - 1) g_line[g_len++] = t[--n]; }
}
static void put_elf(u64 a) {
    if (a >= g_text_base && a < g_text_end) { put_s("elf+"); put_hex(a - g_text_base); }
    else put_hex(a);
}
static void flush_line(void) { put_s("\n"); out_raw(g_line, g_len); g_len = 0; }

static const char *desc_name(u32 d) {
    switch (d) {
    case 0x100: return "InstructionAbort";
    case 0x101: return "Other(data abort etc.)";
    case 0x102: return "MisalignedPC";
    case 0x103: return "MisalignedSP";
    case 0x104: return "Trap/Uncategorized";
    case 0x106: return "SError";
    case 0x301: return "BadSVC";
    default: return "Unknown";
    }
}

#ifdef LIFT_PROFILE_ME2
static FsFileSystem me2_exc_fs;
static FsFile me2_exc_file;
static int me2_exc_ready;
static s64 me2_exc_off;
static u64 me2_exc_text_base;

static void me2_exc_preopen(void) {
    if (me2_exc_ready) return;
    MemoryInfo mi;
    u32 pi = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)&me2_exc_preopen)))
        me2_exc_text_base = mi.addr;
    if (R_FAILED(fsOpenSdCardFileSystem(&me2_exc_fs))) return;
    (void)fsFsCreateFile(&me2_exc_fs, "/me2/me2-exc.txt", 0, 0);
    if (R_SUCCEEDED(fsFsOpenFile(&me2_exc_fs, "/me2/me2-exc.txt", FsOpenMode_Write | FsOpenMode_Append, &me2_exc_file))) {
        s64 sz = 0;
        if (R_SUCCEEDED(fsFileGetSize(&me2_exc_file, &sz))) me2_exc_off = sz;
        me2_exc_ready = 1;
    }
}

void me2_exc_write_raw(const char *s, size_t n) {
    if (!me2_exc_ready || !s || !n) return;
    s64 off = __atomic_fetch_add(&me2_exc_off, (s64)n, __ATOMIC_RELAXED);
    (void)fsFileWrite(&me2_exc_file, off, s, n, FsWriteOption_Flush);
    (void)fsFileFlush(&me2_exc_file);
}

void me2_probe_7dbfa0_c(uint64_t id, uint64_t r12, uint64_t grsp, uint64_t gbase, uint64_t hlr) {
    extern volatile unsigned me2_post_wwise;
    if (!__atomic_load_n(&me2_post_wwise, __ATOMIC_ACQUIRE)) return;
    static unsigned fired[4];
    if (id >= 4u) return;
    if (__atomic_exchange_n(&fired[id], 1u, __ATOMIC_ACQ_REL)) return;
    uint64_t g_ret = (gbase && grsp && grsp <= 0xE0000000ull - 8u) ? *(const uint64_t *)(uintptr_t)(gbase + grsp) : 0;
    uint64_t hlr_off = (me2_exc_text_base && hlr >= me2_exc_text_base) ? (hlr - me2_exc_text_base) : hlr;
    char pbuf[192];
    size_t pp = 0;
    pp = raw_put_s(pbuf, pp, sizeof pbuf, "PROBE_7DBFA0 id=");
    pp = raw_put_hex(pbuf, pp, sizeof pbuf, id);
    pp = raw_put_s(pbuf, pp, sizeof pbuf, " x12=");
    pp = raw_put_hex(pbuf, pp, sizeof pbuf, r12);
    pp = raw_put_s(pbuf, pp, sizeof pbuf, " grsp=");
    pp = raw_put_hex(pbuf, pp, sizeof pbuf, grsp);
    pp = raw_put_s(pbuf, pp, sizeof pbuf, " g_ret=");
    pp = raw_put_hex(pbuf, pp, sizeof pbuf, g_ret);
    pp = raw_put_s(pbuf, pp, sizeof pbuf, " hlr_off=");
    pp = raw_put_hex(pbuf, pp, sizeof pbuf, hlr_off);
    if (pp < sizeof pbuf) pbuf[pp++] = '\n';
    me2_exc_write_raw(pbuf, pp);
}
#endif

__attribute__((used,noinline)) void __libnx_exception_handler(ThreadExceptionDump *ctx) {
#ifdef LIFT_PROFILE_ME2
    if (me2_exc_ready) {
        char ebuf[320];
        size_t ep = 0;
        u64 pc = ctx ? ctx->pc.x : 0;
        u64 lr = ctx ? ctx->lr.x : 0;
        u64 far = ctx ? ctx->far.x : 0;
        u64 sp = ctx ? ctx->sp.x : 0;
        ep = raw_put_s(ebuf, ep, sizeof ebuf, "ME2_EXC desc=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, ctx ? ctx->error_desc : 0);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " pc=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, pc);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " pc_off=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, (me2_exc_text_base && pc >= me2_exc_text_base) ? (pc - me2_exc_text_base) : 0);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " lr=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, lr);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " lr_off=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, (me2_exc_text_base && lr >= me2_exc_text_base) ? (lr - me2_exc_text_base) : 0);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " far=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, far);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " esr=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, ctx ? ctx->esr : 0);
        ep = raw_put_s(ebuf, ep, sizeof ebuf, " sp=");
        ep = raw_put_hex(ebuf, ep, sizeof ebuf, sp);
        if (ep < sizeof ebuf) ebuf[ep++] = '\n';
        s64 off = __atomic_fetch_add(&me2_exc_off, (s64)ep, __ATOMIC_RELAXED);
        (void)fsFileWrite(&me2_exc_file, off, ebuf, ep, FsWriteOption_Flush);
        (void)fsFileFlush(&me2_exc_file);
    }
#endif
    if (__atomic_exchange_n(&g_in_handler, 1, __ATOMIC_ACQ_REL)) {   /* re-entry: a fault inside the handler */
        lift_terminal_fault(ctx->pc.x,ctx->lr.x,ctx->far.x,ctx->esr);
        svcSleepThread(3000000000ll);
        lift_tanda_fatal_exit_ex("CRASH", "cpu_exception_reentry", 1);
#ifdef LIFT_PROFILE_ME2
        lift_me2_svc_exit_process("svcExitProcess:exception_reentry");
#else
        svcExitProcess();
#endif
        for (;;) {}
    }
    lift_terminal_fault(ctx->pc.x,ctx->lr.x,ctx->far.x,ctx->esr);
    memcpy(&g_dump, ctx, sizeof g_dump);
    g_fd = lift_session_emergency_fd();
    open_crash_report_fd();
    (void)lift_session_failure("cpu_exception","__libnx_exception_handler",g_dump.error_desc,0,-1,0);

    /* Emit the identifying line before querying memory or scanning the faulting stack.  Those
     * operations are useful diagnostics but must not prevent the basic report from surviving a
     * damaged address space or a too-small exception stack. */
    put_s("LIFT_CRASH desc="); put_hex(g_dump.error_desc); put_s(" "); put_s(desc_name(g_dump.error_desc)); flush_line();
    {
        u64 tid = 0;
        Result trc = svcGetThreadId(&tid, CUR_THREAD_HANDLE);
        Thread *self = threadGetSelf();
        put_s("LIFT_CRASH thread_id="); put_hex(tid);
        put_s(" tid_rc="); put_hex(trc);
        put_s(" handle="); put_hex(self ? (u64)self->handle : 0);
        put_s(" core="); put_hex((u64)svcGetCurrentProcessorNumber());
        flush_line();
    }

    MemoryInfo mi; u32 pi;
    g_text_base = g_text_end = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)&me2_exc_preopen))) {
        g_text_base = mi.addr;
        g_text_end = mi.addr + mi.size;
    }

    put_s("LIFT_CRASH text="); put_hex(g_text_base); put_s("-"); put_hex(g_text_end); flush_line();
    put_s("LIFT_CRASH pc="); put_elf(g_dump.pc.x); put_s(" lr="); put_elf(g_dump.lr.x);
    put_s(" far="); put_hex(g_dump.far.x); put_s(" esr="); put_hex(g_dump.esr);
    put_s(" pstate="); put_hex(g_dump.pstate); put_s(" sp="); put_hex(g_dump.sp.x);
    put_s(" fp="); put_elf(g_dump.fp.x); flush_line();
    for (int i = 0; i < 29; i += 4) {
        put_s("LIFT_CRASH x"); put_hex((u64)i); put_s(":");
        for (int j = i; j < i + 4 && j < 29; j++) { put_s(" "); put_hex(g_dump.cpu_gprs[j].x); }
        flush_line();
    }

    /* Do not walk an arbitrary faulting stack here: on Switch 2 that can re-fault the handler
     * before the report is closed.  The register dump above is sufficient to identify the PC. */
    put_s("LIFT_CRASH stack_scan=skipped"); flush_line();
    if (g_fd >= 0) fsync(g_fd);
    close_crash_report_fd();
    g_len = 0;
    put_s("cpu_exception desc="); put_hex(g_dump.error_desc);
    put_s(" pc="); put_elf(g_dump.pc.x);
    put_s(" lr="); put_elf(g_dump.lr.x);
    put_s(" far="); put_hex(g_dump.far.x);
    put_s(" esr="); put_hex(g_dump.esr);
    g_line[g_len] = '\0';
#ifdef LIFT_PROFILE_ME2
    {
        int cfd = open("sdmc:/me2/me2-crash.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (cfd >= 0) {
            (void)write(cfd, g_line, g_len);
            (void)write(cfd, "\n", 1);
            fsync(cfd);
            close(cfd);
        }
    }
#endif
    lift_tanda_fatal_exit_ex("CRASH", g_line, 1);
#ifdef LIFT_PROFILE_ME2
    lift_me2_svc_exit_process("svcExitProcess:cpu_exception");
#else
    svcExitProcess();
#endif
    for (;;) {}
}

/* T4052: CPU/JIT faults (unsupported recompiled instruction, incomplete runtime
 * helper) only reached the weak no-op sink in lift_cpu_fault.c, so the process
 * exited with the record still in RAM. Persist it through the terminal sink
 * before svcExitProcess, like every other terminal cause. */
__attribute__((used)) void lift_cpu_fault_notify(const LiftCpuFault *fault) {
    if (!fault) return;
    lift_terminal_values("cpu_fault", fault->kind, fault->site, fault->function, fault->host_return);
    char detail[sizeof fault->helper + sizeof fault->message + 3];
    size_t n = 0;
    for (const char *s = fault->helper; s && *s && n + 3 < sizeof detail; ++s) detail[n++] = *s;
    if (n + 3 < sizeof detail) { detail[n++] = ' '; detail[n++] = '|'; detail[n++] = ' '; }
    for (const char *s = fault->message; s && *s && n + 1 < sizeof detail; ++s) detail[n++] = *s;
    lift_terminal_record("cpu_fault_detail", detail, n);
}

/* Abort is not a CPU exception: persist the entry snapshot explicitly before
 * libc terminates. Uses the existing formatter and preopened emergency fd.
 * Earlier cause records remain append-only, including upstream assert hooks. */
void lift_crash_report_abort(const LiftAbortContext *ctx) {
 lift_terminal_values("abort_context",ctx->pc,ctx->x[30],ctx->sp,0);
 if (__atomic_exchange_n(&g_in_handler,1,__ATOMIC_ACQ_REL)) return;
 g_fd=lift_session_emergency_fd();
 open_crash_report_fd();
 put_s("LIFT_ABORT schema=1 build=");put_s(lift_session_build());
 put_s(" run=");put_s(lift_session_run());
 put_s(" scope=abort_entry stack_scan=skipped gpr_valid=");put_hex(ctx->gpr_valid);flush_line();
 u64 tid=0;Result rc=svcGetThreadId(&tid,CUR_THREAD_HANDLE);
 Thread *self=threadGetSelf();
 put_s("LIFT_ABORT thread_id=");put_hex(tid);put_s(" tid_rc=");put_hex(rc);
 put_s(" handle=");put_hex(self?self->handle:0);
 put_s(" core=");put_hex((u64)svcGetCurrentProcessorNumber());flush_line();
 MemoryInfo mi;u32 pi;g_text_base=g_text_end=0;
 rc=svcQueryMemory(&mi,&pi,ctx->pc);
 if(R_SUCCEEDED(rc)){g_text_base=mi.addr;g_text_end=mi.addr+mi.size;}
 put_s("LIFT_ABORT anchor_pc=");put_hex(ctx->pc);put_s(" text_base=");put_hex(g_text_base);
 put_s(" text_end=");put_hex(g_text_end);put_s(" query_rc=");put_hex(rc);flush_line();
 put_s("LIFT_ABORT pc=");put_elf(ctx->pc);put_s(" caller_pc=");put_elf(ctx->x[30]);
 put_s(" caller_raw=");put_hex(ctx->x[30]);put_s(" sp=");put_hex(ctx->sp);
 put_s(" fp=");put_hex(ctx->x[29]);flush_line();
 if(ctx->gpr_valid) for(unsigned i=0;i<31;i+=4){
  put_s("LIFT_ABORT x");put_hex(i);put_s(":");
  for(unsigned j=i;j<i+4 && j<31;j++){put_s(" ");put_hex(ctx->x[j]);}flush_line();
 }
 put_s("LIFT_ABORT context_end=1\n");out_raw(g_line,g_len);g_len=0;
 close_crash_report_fd();
}

void lift_crash_mark_clean_exit(void) {
    __atomic_store_n(&g_clean_exit, 1, __ATOMIC_RELEASE);
}

static void lift_crash_on_exit(int status, void *arg) {
    (void)arg;
    int clean = __atomic_load_n(&g_clean_exit, __ATOMIC_ACQUIRE);
    if (status == 0 && clean) return;
    if (__atomic_exchange_n(&g_in_handler, 1, __ATOMIC_ACQ_REL)) return;
    g_fd = lift_session_emergency_fd();
    open_crash_report_fd();
    g_len = 0;
    u64 tid = 0;
    Result trc = svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    Thread *self = threadGetSelf();
    put_s("LIFT_ATEXIT status=");
    if (status < 0) { put_s("-"); put_hex((u64)(-(int64_t)status)); }
    else put_hex((u64)status);
    put_s(" clean="); put_hex((u64)(clean ? 1 : 0));
    put_s(" thread_id="); put_hex(tid);
    put_s(" tid_rc="); put_hex(trc);
    put_s(" handle="); put_hex(self ? (u64)self->handle : 0);
    put_s(" core="); put_hex((u64)svcGetCurrentProcessorNumber());
    flush_line();
    close_crash_report_fd();
}

static void lift_crash_on_sigabrt(int sig) {
    (void)sig;
    if (__atomic_exchange_n(&g_in_handler, 1, __ATOMIC_ACQ_REL)) return;
    uint64_t caller = (uint64_t)(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0));
    lift_crash_write_raw_event("sigabrt", "SIGABRT", caller);
    (void)lift_session_failure("sigabrt", "SIGABRT", INT64_MIN, 0, -1, 0);
    lift_tanda_note_crash_reason("sigabrt");
    lift_tanda_fatal_exit_ex("CRASH", "sigabrt", 0);
    _exit(1);
}

__attribute__((constructor)) static void lift_crash_init_signals(void) {
    (void)signal(SIGABRT, lift_crash_on_sigabrt);
}

void lift_crash_install_atexit(void) {
    static int installed;
    if (__atomic_exchange_n(&installed, 1, __ATOMIC_ACQ_REL)) return;
#ifdef LIFT_PROFILE_ME2
    me2_exc_preopen();
#endif
    (void)on_exit(lift_crash_on_exit, NULL);
    (void)signal(SIGABRT, lift_crash_on_sigabrt);
}
