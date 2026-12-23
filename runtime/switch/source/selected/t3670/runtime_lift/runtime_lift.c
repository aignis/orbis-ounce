#include "partial-mode.h"
#include "lift_terminal_runtime.h"
#include "lift_session.h"
#include "capture.h"
#include "lift_overlay.h"
/* runtime-lift.nro entry: boots the lifted ME1 corpus (PIE/RELR, linked into this NRO) on the
 * real runtime/bare HLE, with the Switch-side platform layer in lift_*.c / lift_nro_io.c.
 *
 * Decision #13: no consoleInit anywhere (it retains the GSV root and zeroes
 * vkEnumeratePhysicalDevices on Switch 2).  Log = sdmc:/<name>.log (flushed every second, works with no
 * PC) + nxlink stdio (TCP 28771) when launched through nxlink.  EVERY mark of main is also appended,
 * open+close, to sdmc:/<name>.partial and sent to svcOutputDebugString, so a crash loses nothing.
 *
 * Bisect family: `make -f Makefile.runtime-lift STOP=n` builds runtime-lift-sN.nro, which runs the
 * steps up to N and then exits cleanly (own <name>.log / .partial):
 *   STOP=1 after the guest arena      STOP=2 after reading guest_image.bin
 *   STOP=3 after init_state+patch_imports
 *   STOP=4 after creating and starting the runtime thread, WITHOUT jumping to the guest
 *   (no STOP) the full run: jump to _fn_0x80.
 *
 * Run: SD card needs  /me1/guest_image.bin  (out/lift/guest_image.bin) and the dump's ME1
 * folder copied to  /me1/ME1/  (BIOGame/..., Binaries/...).  See PROGRESS.md. */
#include <switch.h>
#include "lift_capture_context.h"
#include "lift_capture_exit.h"
extern int lift_off_bench_active(void) __attribute__((weak));
extern void lift_off_bench_finish(uint64_t now_ms) __attribute__((weak));
extern void lift_capture_sequence_abort(uint64_t now_ms, const char *reason) __attribute__((weak));
extern void lift_capture_sequence_poll(uint64_t now_ms) __attribute__((weak));
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <setjmp.h>
#include "lift_thread_state.h"
#include "lift_guest_arena.h"
#include "lift_hle_io.h"
#include "lift_rumble.h"
#include "lift_exit_chord.h"
#include "lift_exit_shutdown.h"
#include "lift_diag.h"
#include "lift_session.h"
#include "lift_diag_main_cpu.h"
#include "lift_pc_sampler.h"
#include "lift_pc_sampler.c"
#ifdef ME1_TUNE_MENU
#include <sys/stat.h>
#include "../../../../../tune_menu/tune_menu_bridge.h"
#endif

extern int lift_scene_loaded_world_package(char *out, size_t cap) __attribute__((weak));

static int tanda_pkg_is_entrymenu(const char *pkg) {
    if (!pkg || !pkg[0]) return 0;
    const char *ref = "entrymenu";
    for (size_t i = 0; ref[i]; i++) {
        unsigned char c = (unsigned char)pkg[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        if ((char)c != ref[i]) return 0;
    }
    return pkg[9] == '\0';
}

/* AppletDisplay launch order follows switchbrew/switch-examples,
 * applet/libapplets/software-keyboard. libounce supplies the same API. */
static SwkbdInline g_name_keyboard;
enum { NAME_KEYBOARD_CAP = sizeof g_name_keyboard.calcArg.inputText / sizeof(uint16_t) - 1 };
static uint16_t g_name_edit[NAME_KEYBOARD_CAP + 1];
static uint32_t g_name_limit;
static int g_name_reply, g_name_shown;
static uint64_t g_name_started, g_name_update;

static void name_keyboard_accept(const char *text, SwkbdDecidedEnterArg *arg) {
    (void)arg;
    ssize_t units = utf8_to_utf16(g_name_edit, (const uint8_t *)text, g_name_limit);
    if (units < 0 || (size_t)units > g_name_limit) g_name_reply = ME1_SWKBD_FAILED;
    else {
        g_name_edit[units] = 0;
        g_name_reply = ME1_SWKBD_ACCEPTED;
    }
}

static void name_keyboard_cancel(void) { g_name_reply = ME1_SWKBD_CANCELLED; }

int me1_swkbd_open(const uint16_t *text, uint32_t max_units) {
    uint8_t initial[NAME_KEYBOARD_CAP * 3 + 1];
    g_name_limit = max_units < NAME_KEYBOARD_CAP ? max_units : NAME_KEYBOARD_CAP;
    uint32_t length = 0;
    while (length <= g_name_limit && text[length]) ++length;
    if (length > g_name_limit) return 0;
    ssize_t bytes = utf16_to_utf8(initial, text, sizeof initial - 1);
    if (bytes < 0 || (size_t)bytes >= sizeof initial) return 0;
    initial[bytes] = 0;

    Result rc = swkbdInlineCreate(&g_name_keyboard);
    if (R_FAILED(rc)) {
        fprintf(stderr, "IME_NAME swkbd create rc=0x%x\n", (unsigned)rc);
        return 0;
    }
    rc = swkbdInlineLaunchForLibraryApplet(&g_name_keyboard, SwkbdInlineMode_AppletDisplay, 0);
    if (R_FAILED(rc)) {
        fprintf(stderr, "IME_NAME swkbd launch rc=0x%x\n", (unsigned)rc);
        swkbdInlineClose(&g_name_keyboard);
        return 0;
    }
    g_name_reply = ME1_SWKBD_RUNNING;
    g_name_shown = 0;
    g_name_started = armGetSystemTick();
    g_name_update = 0;
    swkbdInlineSetDecidedEnterCallback(&g_name_keyboard, name_keyboard_accept);
    swkbdInlineSetDecidedCancelCallback(&g_name_keyboard, name_keyboard_cancel);
    swkbdInlineSetInputText(&g_name_keyboard, (const char *)initial);
    swkbdInlineSetCursorPos(&g_name_keyboard, (s32)length);
    SwkbdAppearArg appear;
    swkbdInlineMakeAppearArg(&appear, SwkbdType_Normal);
    swkbdInlineAppearArgSetStringLenMax(&appear, (s32)g_name_limit);
    swkbdInlineAppearArgSetOkButtonText(&appear, "Done");
    swkbdInlineAppear(&g_name_keyboard, &appear);
    return 1;
}

int me1_swkbd_poll(uint16_t *text, uint32_t max_units) {
    uint64_t tick = armGetSystemTick();
    if (g_name_update && armTicksToNs(tick - g_name_update) < 8000000) return ME1_SWKBD_RUNNING;
    g_name_update = tick;
    SwkbdState state = SwkbdState_Inactive;
    Result rc = swkbdInlineUpdate(&g_name_keyboard, &state);
    if (R_FAILED(rc)) {
        fprintf(stderr, "IME_NAME swkbd update rc=0x%x\n", (unsigned)rc);
        return ME1_SWKBD_FAILED;
    }
    if (!g_name_shown && state == SwkbdState_Shown) {
        g_name_shown = 1;
        LIFT_DIAG_PUTS("IME_NAME swkbd shown");
    }
    if (g_name_reply == ME1_SWKBD_ACCEPTED) {
        size_t length = 0;
        while (g_name_edit[length]) ++length;
        if (length > max_units) return ME1_SWKBD_FAILED;
        memcpy(text, g_name_edit, (length + 1) * sizeof *text);
    }
    if (g_name_reply != ME1_SWKBD_RUNNING) return g_name_reply;
    if (!appletHolderActive(&g_name_keyboard.holder) ||
        (g_name_shown && state == SwkbdState_Initialized) ||
        (!g_name_shown && armTicksToNs(tick - g_name_started) > 8000000000ull)) return ME1_SWKBD_FAILED;
    return ME1_SWKBD_RUNNING;
}

uint32_t me1_swkbd_close(void) {
    Result rc = swkbdInlineClose(&g_name_keyboard);
    if (R_FAILED(rc)) fprintf(stderr, "IME_NAME swkbd close rc=0x%x\n", (unsigned)rc);
    return rc;
}

/* Real controller -> guest. The host main thread (idle loop below) samples libnx every ~8 ms into this snapshot; the guest
 * thread reads it from scePadReadState/scePadRead (lift_hle_io.c sample_pad -> sampler). Buttons use Nintendo semantics
 * for confirm/back (Switch A = Cross = accept, B = Circle = back, X = Triangle, Y = Square); everything else is positional
 * (me1_pad_buttons_from_hid). '+' also reaches the guest as OPTIONS but still closes the NRO. */
static volatile uint64_t g_hid_buttons;
static volatile int32_t g_hid_lx, g_hid_ly, g_hid_rx, g_hid_ry;
static int nro_pad_sampler(Me1PadSample *s) {
    uint64_t h = g_hid_buttons;
    uint64_t swapped = h & ~(ME1_HID_A | ME1_HID_B);
    if (h & ME1_HID_A) swapped |= ME1_HID_B;       /* A -> Cross */
    if (h & ME1_HID_B) swapped |= ME1_HID_A;       /* B -> Circle */
    me1_pad_sample_from_hid(s, swapped, g_hid_lx, g_hid_ly, g_hid_rx, g_hid_ry);
    return 1;
}

#ifndef LIFT_NAME
#define LIFT_NAME runtime-lift
#endif
#ifndef LIFT_STOP
#define LIFT_STOP 0
#endif
#define LIFT_STR2(x) #x
#define LIFT_STR(x) LIFT_STR2(x)
#define LIFT_BUILD_HASH "8594597"
#if LIFT_TRACE_RING
#define LIFT_TRACE_MODE "trace_ring"
#else
#define LIFT_TRACE_MODE "no_ring"
#endif

extern void _fn_0x80(void);
#ifdef LIFT_PROFILE_ME2
/* libc.prx's first preloaded initializer runs __libc_init/_malloc_init.  ME2's
 * static process parameter points at the game's malloc replacement, but this
 * NRO entry path jumps straight to the game ELF entry and otherwise never
 * runs the PRX init array.  Without this, libc's malloc state stays zero and
 * the first allocation made through the guest libc allocator returns NULL. */
extern void _fn_0x2900780(void);
#endif
extern int lift_patch_imports(void);
extern uint64_t call_guest_prologue(void *fn, uint64_t base, uint64_t sp, uint64_t fs, uint64_t rdi, uint64_t rsi);
#ifdef LIFT_PROFILE_ME2
extern void *recomp_lookup_guest(uint64_t rip);
#endif
extern _Thread_local unsigned lift_hle_calls;
extern unsigned lift_thread_switches;
extern _Thread_local const char *lift_last_shim;
extern _Thread_local uint64_t lift_last_site;

#ifdef LIFT_PROFILE_ME2
static Mutex me2_rlog_mtx;
void me2_rlog_line(const char *s) {
    if (!s) return;
    mutexLock(&me2_rlog_mtx);
    int fd = open("sdmc:/me2/me2-render.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        size_t n = strlen(s);
        if (n) (void)write(fd, s, n);
        (void)write(fd, "\n", 1);
        fsync(fd);
        close(fd);
    }
    mutexUnlock(&me2_rlog_mtx);
}

static __attribute__((noinline)) void me2_exit_report(const char *kind, int code,
                                                       uintptr_t lr) {
    uintptr_t fp = (uintptr_t)__builtin_frame_address(1);
    uintptr_t fp_lr = fp ? *(const uintptr_t *)(fp - sizeof(uintptr_t)) : 0;
    char buf[384];
    snprintf(buf, sizeof buf,
             "[ME2_EXIT] kind=%s code=%d lr=0x%llx fp_lr=0x%llx last_site=0x%llx last_shim=%s",
             kind ? kind : "unknown", code, (unsigned long long)lr,
             (unsigned long long)fp_lr, (unsigned long long)lift_last_site,
             lift_last_shim ? lift_last_shim : "-");
    fprintf(stderr, "%s\n", buf);
    fflush(stderr);
    me2_rlog_line(buf);
}

/* Catch libc termination calls from guest HLE callbacks and runtime paths. */
__attribute__((noreturn)) void _exit(int code) {
    me2_exit_report("_exit", code, (uintptr_t)__builtin_return_address(0));
    svcExitProcess();
}

__attribute__((noreturn)) void exit(int code) {
    me2_exit_report("exit", code, (uintptr_t)__builtin_return_address(0));
    svcExitProcess();
}

__attribute__((noreturn)) void abort(void) {
    me2_exit_report("abort", 134, (uintptr_t)__builtin_return_address(0));
    svcExitProcess();
}

__attribute__((noreturn)) void lift_me2_svc_exit_process(const char *kind) {
    me2_exit_report(kind, 0, (uintptr_t)__builtin_return_address(0));
    svcExitProcess();
    for (;;) {}
}

extern void __real_svcExitProcess(void) __attribute__((noreturn));
__attribute__((noreturn, noinline)) void __wrap_svcExitProcess(void) {
    static volatile int in_wrap = 0;
    if (!__atomic_exchange_n(&in_wrap, 1, __ATOMIC_ACQ_REL)) {
        me2_exit_report("__wrap_svcExitProcess", 0, (uintptr_t)__builtin_return_address(0));
    }
    __real_svcExitProcess();
    for (;;) {}
}
#endif
extern void lift_log_early(const char *s);
extern int lift_early_mark(const char *tag);
extern void lift_log_open_sd(const char *path);
extern int lift_log_attach_nxlink(void);
extern void lift_log_flush(void);
#ifdef LIFT_GFX
extern void lift_gfx_install(const uint8_t *guest, uint64_t guest_size, uint32_t present_frames);
#ifndef LIFT_GFX_PRESENT_FRAMES
#define LIFT_GFX_PRESENT_FRAMES 3u /* perf2: the swapchain is persistent now, the last presented image stays on screen; 120 frames blocked the guest 2 s per job */
#endif
#endif
extern int lift_sampler_start(void);
extern void lift_fios_selfcheck(void);
extern void lift_sampler_stop(void);
extern void lift_trace_open(void);
extern void lift_trace(const char *kind, const char *name, uint64_t a, uint64_t b);
extern void lift_trace_tail_flush(void);
#ifndef LIFT_FAULT
#define LIFT_FAULT 0
#endif

#define RUNTIME_STACK (32u * 1024u * 1024u)
static volatile int g_entry_done, g_thread_ran;
static uint64_t g_entry_rax;

static int g_tanda_auto;
static int g_tanda_walk;
static int g_tanda_eden_pan;
static char g_tanda_return_path[512];
static volatile int g_watchdog_cancel;
static volatile int g_stall_watchdog_cancel;
static unsigned g_bench_started;
static unsigned g_scene_ready;
#if LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
static unsigned g_normandy_bench_ready;

int lift_tanda_is_normandy_bench_ready(void) {
    return (int)__atomic_load_n(&g_normandy_bench_ready, __ATOMIC_ACQUIRE);
}
#endif
static uint64_t g_tanda_tramo_ms;
enum { TANDA_TEST_NONE = 0, TANDA_TEST_ABORT = 1, TANDA_TEST_SEGV = 2, TANDA_TEST_HANG = 3 };
static int g_tanda_test_mode;
static Thread g_runtime_thread;
static Result g_runtime_tr = 1;
static Thread g_stall_wd_thread;
static int g_stall_wd_started;
static Thread g_wd_thread;
static Result g_wd_tr = 1;
static u64 g_main_tid;
static u64 g_runtime_tid;
static u64 g_stall_wd_tid;
static u64 g_wd_tid;
static int g_tanda_main_exited;

extern uint64_t lift_render_flips(void) __attribute__((weak));
extern uint64_t lift_async_present_admitted(void) __attribute__((weak));
extern uint64_t lift_vc_img_creates(void) __attribute__((weak));
extern unsigned lift_overlay_shader_count(void) __attribute__((weak));
extern void lift_savedata_activity(uint64_t *search_seq, uint64_t *mount_seq, uint64_t *read_seq) __attribute__((weak));
extern void lift_capture_state_snapshot(const char *tag) __attribute__((weak));
extern void lift_session_log_line(const char *line) __attribute__((weak));
extern void lift_vc_present_mark(void) __attribute__((weak));
extern void lift_profile_mark(uint64_t tick) __attribute__((weak));
extern void lift_audio_cleanup(void) __attribute__((weak));
extern void lift_trace_capture_shutdown(void) __attribute__((weak));
extern void lift_vc_bridge_stop(void) __attribute__((weak));
extern void lift_tanda_set_return_path(const char *launcher_path) __attribute__((weak));
extern void ue3_bp_shadow_set_dyn_mask(uint32_t mask) __attribute__((weak));
extern uint32_t ue3_bp_shadow_set_cb_blob_mb(uint32_t mb) __attribute__((weak));
extern int lift_tanda_is_return_active(void) __attribute__((weak));
extern void lift_tanda_fatal_exit(const char *kind, const char *motivo) __attribute__((weak));
extern void lift_tanda_set_hang_test(int active) __attribute__((weak));
extern void lift_tanda_hang_park(void) __attribute__((weak));
extern int lift_tanda_stop_requested(void) __attribute__((weak));
extern int lift_tanda_is_exit_owner(void) __attribute__((weak));

static u64 tanda_cur_tid(void) {
    u64 tid = 0;
    (void)svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    return tid;
}

void lift_tanda_runtime_signal_stop(void) {
    __atomic_store_n(&g_stall_watchdog_cancel, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_watchdog_cancel, 1, __ATOMIC_RELEASE);
}

void lift_tanda_runtime_quiesce(void) {
    lift_tanda_runtime_signal_stop();
    u64 self_tid = tanda_cur_tid();
    u64 main_tid = __atomic_load_n(&g_main_tid, __ATOMIC_ACQUIRE);
    if (main_tid && self_tid != main_tid) {
        for (int i = 0; i < 40 && !__atomic_load_n(&g_tanda_main_exited, __ATOMIC_ACQUIRE); i++) {
            svcSleepThread(10000000ll);
        }
    }
    if (__atomic_load_n(&g_stall_wd_started, __ATOMIC_ACQUIRE) &&
        self_tid != __atomic_load_n(&g_stall_wd_tid, __ATOMIC_ACQUIRE)) {
        (void)threadWaitForExit(&g_stall_wd_thread);
        (void)threadClose(&g_stall_wd_thread);
        __atomic_store_n(&g_stall_wd_started, 0, __ATOMIC_RELEASE);
    }
    Result wd_tr = __atomic_load_n(&g_wd_tr, __ATOMIC_ACQUIRE);
    if (R_SUCCEEDED(wd_tr) && self_tid != __atomic_load_n(&g_wd_tid, __ATOMIC_ACQUIRE)) {
        (void)threadWaitForExit(&g_wd_thread);
        (void)threadClose(&g_wd_thread);
        __atomic_store_n(&g_wd_tr, 1, __ATOMIC_RELEASE);
    }
    Result rt_tr = __atomic_load_n(&g_runtime_tr, __ATOMIC_ACQUIRE);
    if (R_SUCCEEDED(rt_tr) && self_tid != __atomic_load_n(&g_runtime_tid, __ATOMIC_ACQUIRE)) {
        for (int i = 0; i < 50 && !__atomic_load_n(&g_entry_done, __ATOMIC_ACQUIRE); i++) {
            svcSleepThread(10000000ll);
        }
        if (__atomic_load_n(&g_entry_done, __ATOMIC_ACQUIRE)) {
            (void)threadWaitForExit(&g_runtime_thread);
            (void)threadClose(&g_runtime_thread);
            __atomic_store_n(&g_runtime_tr, 1, __ATOMIC_RELEASE);
        }
    }
}

static void tanda_log_line(const char *line) {
    if (!line) return;
    lift_early_mark(line);
    if (lift_session_log_line) lift_session_log_line(line);
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
    lift_log_flush();
}

static void tanda_note_state(const char *tag, uint64_t now_ms, const char *detail) {
    char msg[320];
    snprintf(msg, sizeof msg, "TANDA_FSM state=%s t_ms=%llu %s",
             tag, (unsigned long long)now_ms, detail ? detail : "");
    tanda_log_line(msg);
    if (lift_capture_state_snapshot) lift_capture_state_snapshot(tag);
}

typedef struct {
    uint32_t end_ms;
    int32_t lx;
    int32_t ly;
    int32_t rx;
    int32_t ry;
    const char *name;
} TandaWalkSeg;

static int tanda_walk_sample(int walk_enabled, uint64_t elapsed_ms,
                             int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry,
                             const char **seg_name) {
    static const TandaWalkSeg segs[] = {
        {  3000u,     0,      0,      0, 0, "settle" },
        { 12000u,     0,  26000,      0, 0, "bridge_fwd" },
        { 17000u,     0,      0,  16000, 0, "pan_right" },
        { 25000u,     0,  26000, -14000, 0, "walk_sweep_left" },
        { 31000u,     0,      0, -18000, 0, "pan_left" },
        { 41000u,     0, -26000,      0, 0, "bridge_return" },
        { 47000u,     0,      0,  20000, 0, "pan_right_2" },
        { 55000u,     0,  26000,  14000, 0, "cic_loop" },
        { 60000u,     0,      0,      0, 0, "end_hold" }
    };
    if (!walk_enabled) {
        if (lx) *lx = 0;
        if (ly) *ly = 0;
        if (rx) *rx = 0;
        if (ry) *ry = 0;
        if (seg_name) *seg_name = "off";
        return -1;
    }
    for (int i = 0; i < (int)(sizeof(segs) / sizeof(segs[0])); i++) {
        if (elapsed_ms < (uint64_t)segs[i].end_ms) {
            if (lx) *lx = segs[i].lx;
            if (ly) *ly = segs[i].ly;
            if (rx) *rx = segs[i].rx;
            if (ry) *ry = segs[i].ry;
            if (seg_name) *seg_name = segs[i].name;
            return i;
        }
    }
    if (lx) *lx = 0;
    if (ly) *ly = 0;
    if (rx) *rx = 0;
    if (ry) *ry = 0;
    if (seg_name) *seg_name = "done";
    return (int)(sizeof(segs) / sizeof(segs[0]));
}

static uint64_t tanda_pub_count(void) {
    uint64_t flips = lift_render_flips ? lift_render_flips() : 0ull;
    uint64_t admitted = lift_async_present_admitted ? lift_async_present_admitted() : 0ull;
    return admitted > flips ? admitted : flips;
}

static int tanda_eden_pan_sample(int enabled, uint64_t elapsed_ms,
                                 int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry,
                                 uint64_t *buttons, const char **seg_name) {
    if (lx) *lx = 0;
    if (ly) *ly = 0;
    if (rx) *rx = 0;
    if (ry) *ry = 0;
    if (buttons) *buttons = 0;
    if (!enabled) {
        if (seg_name) *seg_name = "off";
        return -1;
    }
    if (elapsed_ms < 4000ull) {
        if (seg_name) *seg_name = "eden_static";
        return 0;
    }
    if (elapsed_ms < 8000ull) {
        if (rx) *rx = 16000;
        if (seg_name) *seg_name = "eden_pan_right";
        return 1;
    }
    if (elapsed_ms < 10000ull) {
        if (ry) *ry = 14000;
        if (seg_name) *seg_name = "eden_look_sky";
        return 2;
    }
    if (elapsed_ms < 12000ull) {
        if (rx) *rx = -10000;
        if (seg_name) *seg_name = "eden_sky_pan";
        return 3;
    }
    if (elapsed_ms < 14000ull) {
        if (ry) *ry = -14000;
        if (seg_name) *seg_name = "eden_level";
        return 4;
    }
    if (elapsed_ms < 16000ull) {
        uint64_t rel_ms = elapsed_ms - 14000ull;
        if (buttons && (rel_ms % 333ull) < 100ull) *buttons = HidNpadButton_ZR;
        if (seg_name) *seg_name = "eden_shoot";
        return 5;
    }
    if (elapsed_ms < 20000ull) {
        if (rx && elapsed_ms < 18000ull) *rx = -6000;
        if (seg_name) *seg_name = "eden_return";
        return 6;
    }
    if (seg_name) *seg_name = "done";
    return 7;
}

static void tanda_start_bench_mark(uint64_t now_ns, const char *source) {
    if (__atomic_exchange_n(&g_bench_started, 1u, __ATOMIC_ACQ_REL)) return;
    if (lift_off_bench_active && lift_off_bench_active()) return;
    uint64_t now_ms = now_ns / 1000000ull;
    if (!lift_capture_mark_prepare(1u, now_ns)) {
        tanda_log_line("TANDA_MARK_PREPARE_FAILED");
        return;
    }
    if (lift_vc_present_mark) lift_vc_present_mark();
    if (lift_profile_mark) lift_profile_mark(now_ms);
    lift_pc_sampler_start();
    lift_capture_mark_commit();
    __atomic_store_n(&g_tanda_tramo_ms, now_ms ? now_ms : 1ull, __ATOMIC_RELEASE);
    char msg[160];
    snprintf(msg, sizeof msg, "TANDA_BENCH_MARK source=%s t_ms=%llu", source ? source : "-", (unsigned long long)now_ms);
    tanda_log_line(msg);
}

static uint64_t tanda_monotonic_ms(void) {
    struct timespec ts = {0, 0};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
    }
    return armTicksToNs(armGetSystemTick()) / 1000000ull;
}

static void tanda_poll_world_pkg(uint64_t *last_poll_ms, char *pkg, size_t cap, uint64_t now_ms) {
    if (!last_poll_ms || !pkg || cap == 0) return;
    if (*last_poll_ms && (now_ms - *last_poll_ms) < 500ull) return;
    *last_poll_ms = now_ms;
    if (lift_scene_loaded_world_package) {
        char pkg_buf[96];
        pkg_buf[0] = '\0';
        if (lift_scene_loaded_world_package(pkg_buf, sizeof pkg_buf)) {
            snprintf(pkg, cap, "%s", pkg_buf);
        } else {
            pkg[0] = '\0';
        }
    }
}

int lift_tanda_is_scene_ready(void) {
    return (int)__atomic_load_n(&g_scene_ready, __ATOMIC_ACQUIRE);
}

static void tanda_scene_ready(const char *source) {
    if (__atomic_exchange_n(&g_scene_ready, 1u, __ATOMIC_ACQ_REL)) return;
    uint64_t flips = lift_render_flips ? lift_render_flips() : 0;
    uint64_t now_ms = tanda_monotonic_ms();
    const char *src = (source && source[0]) ? source : "unknown";
    char msg[160];
    snprintf(msg, sizeof msg, "SCENE_READY frame=%llu t_ms=%llu source=%s",
             (unsigned long long)flips, (unsigned long long)now_ms, src);
    tanda_log_line(msg);
    char path[1024];
    if (lift_session_path(path, sizeof path, "scene-ready.json")) {
        FILE *f = fopen(path, "w");
        if (f) {
            fprintf(f, "{\"frame\":%llu,\"t_ms\":%llu,\"source\":\"%s\"}\n",
                    (unsigned long long)flips, (unsigned long long)now_ms, src);
            fflush(f);
            (void)fsync(fileno(f));
            fclose(f);
        }
    }
}

/* Watchdog for orderly relaunch/exit (T4229, adapted from
 * cpypwn/bloodborne-ounce@5e5806cd (GPLv2) y shadPS4, runner/bootrun/source/main.c). */
static void tanda_watchdog_thread(void *arg) {
    (void)arg;
    __atomic_store_n(&g_wd_tid, tanda_cur_tid(), __ATOMIC_RELEASE);
    for (int i = 0; i < 600; i++) {
        if (__atomic_load_n(&g_watchdog_cancel, __ATOMIC_ACQUIRE)) return;
        svcSleepThread(100000000ll);
    }
    lift_pc_sampler_dump_all_threads("shutdown_timeout_60s");
    if (lift_tanda_is_return_active && lift_tanda_is_return_active() && lift_tanda_fatal_exit) {
        lift_tanda_fatal_exit("CUELGUE", "shutdown_timeout_60s");
    }
#ifdef LIFT_PROFILE_ME2
    lift_me2_svc_exit_process("svcExitProcess:shutdown_timeout");
#else
    svcExitProcess();
#endif
}

static void tanda_stall_watchdog_thread(void *arg) {
    (void)arg;
    __atomic_store_n(&g_stall_wd_tid, tanda_cur_tid(), __ATOMIC_RELEASE);
    uint64_t last_flips = lift_render_flips ? lift_render_flips() : 0;
    uint64_t last_admitted = lift_async_present_admitted ? lift_async_present_admitted() : 0;
    uint64_t boot_ms = armTicksToNs(armGetSystemTick()) / 1000000ull;
    uint64_t last_progress_ms = boot_ms;
    int armed = (last_flips > 0 || last_admitted > 0 || !lift_async_present_admitted);
    int dumped_boot_90s = 0;
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
    int dumped_10s = 0;
#endif
    while (!__atomic_load_n(&g_stall_watchdog_cancel, __ATOMIC_ACQUIRE)) {
        svcSleepThread(100000000ll);
        if (__atomic_load_n(&g_stall_watchdog_cancel, __ATOMIC_ACQUIRE)) return;
        uint64_t flips = lift_render_flips ? lift_render_flips() : 0;
        uint64_t admitted = lift_async_present_admitted ? lift_async_present_admitted() : 0;
        uint64_t now_ms = armTicksToNs(armGetSystemTick()) / 1000000ull;
#ifdef LIFT_PROFILE_ME2
        {
            static int me2_dumped_10s;
            static int me2_dumped_20s;
            uint64_t age = (now_ms >= boot_ms) ? (now_ms - boot_ms) : 0;
            if ((!me2_dumped_10s && age >= 10000ull) || (!me2_dumped_20s && age >= 20000ull)) {
                if (!me2_dumped_10s && age >= 10000ull) me2_dumped_10s = 1;
                else me2_dumped_20s = 1;
                extern size_t lift_threads_snapshot_os_handles(uint32_t *main_handle, uint32_t *slot_handles, size_t cap) __attribute__((weak));
                if (lift_threads_snapshot_os_handles && flips <= 1u) {
                    uint32_t main_h = 0, slots[64];
                    memset(slots, 0, sizeof slots);
                    size_t n = lift_threads_snapshot_os_handles(&main_h, slots, 64);
                    MemoryInfo mi; u32 pi;
                    u64 tbase = 0, tend = 0;
                    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)&me2_rlog_line))) {
                        tbase = mi.addr; tend = mi.addr + mi.size;
                    }
                    int sfd = open("sdmc:/me2/me2-stall.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
                    if (sfd >= 0) {
                        char buf[256];
                        int m = snprintf(buf, sizeof buf, "ME2_STALL t_ms=%llu flips=%llu admitted=%llu text=0x%llx-0x%llx main_h=0x%x slots=%zu\n",
                                         (unsigned long long)age, (unsigned long long)flips, (unsigned long long)admitted,
                                         (unsigned long long)tbase, (unsigned long long)tend, (unsigned)main_h, n);
                        if (m > 0) (void)write(sfd, buf, (size_t)m);
                        for (int k = -1; k < (int)n && k < 64; k++) {
                            uint32_t h = (k < 0) ? main_h : slots[k];
                            if (!h) continue;
                            ThreadContext ctx;
                            memset(&ctx, 0, sizeof ctx);
                            Result r_p = svcSetThreadActivity((Handle)h, ThreadActivity_Paused);
                            Result r_c = R_SUCCEEDED(r_p) ? svcGetThreadContext3(&ctx, (Handle)h) : r_p;
                            if (R_SUCCEEDED(r_p)) (void)svcSetThreadActivity((Handle)h, ThreadActivity_Runnable);
                            u64 pc = ctx.pc.x, lr = ctx.lr;
                            u64 pc_off = (tbase && pc >= tbase && pc < tend) ? (pc - tbase) : pc;
                            u64 lr_off = (tbase && lr >= tbase && lr < tend) ? (lr - tbase) : lr;
                            m = snprintf(buf, sizeof buf, "  slot=%d h=0x%x rc=0x%x pc=0x%llx(+0x%llx) lr=0x%llx(+0x%llx) x19=0x%llx x24=0x%llx x26=0x%llx\n",
                                         k, (unsigned)h, (unsigned)r_c,
                                         (unsigned long long)pc, (unsigned long long)pc_off,
                                         (unsigned long long)lr, (unsigned long long)lr_off,
                                         (unsigned long long)ctx.cpu_gprs[19].x,
                                         (unsigned long long)ctx.cpu_gprs[24].x,
                                         (unsigned long long)ctx.cpu_gprs[26].x);
                            if (m > 0) (void)write(sfd, buf, (size_t)m);
                        }
                        fsync(sfd);
                        close(sfd);
                    }
                }
            }
        }
#endif
        if (!dumped_boot_90s &&
            !__atomic_load_n(&g_tanda_tramo_ms, __ATOMIC_ACQUIRE) &&
            !lift_tanda_is_scene_ready() &&
            now_ms >= boot_ms && (now_ms - boot_ms) >= 90000ull) {
            dumped_boot_90s = 1;
            lift_pc_sampler_dump_all_threads("boot_no_scene_ready_90s");
            tanda_log_line("CUELGUE boot_no_scene_ready_90s");
            if (lift_tanda_fatal_exit) lift_tanda_fatal_exit("CUELGUE", "boot_no_scene_ready_90s");
#ifdef LIFT_PROFILE_ME2
            lift_me2_svc_exit_process("svcExitProcess:boot_no_scene_ready");
#else
            svcExitProcess();
#endif
            return;
        }
        if (flips != last_flips || (!armed && admitted > 0)) {
            last_flips = flips;
            last_admitted = admitted;
            last_progress_ms = now_ms;
            armed = 1;
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
            dumped_10s = 0;
#endif
        } else {
#if defined(LIFT_PRESENT_TRACE) && LIFT_PRESENT_TRACE
            if (!dumped_10s && armed && now_ms >= last_progress_ms && (now_ms - last_progress_ms) >= 10000ull) {
                dumped_10s = 1;
                lift_pc_sampler_dump_all_threads("no_present_10s");
            }
#endif
            uint64_t limit_ms = (flips == 0) ? 180000ull : 60000ull;
            if (now_ms >= last_progress_ms && (now_ms - last_progress_ms) >= limit_ms) {
                if (lift_tanda_fatal_exit) lift_tanda_fatal_exit("CUELGUE", "no_present_60s");
#ifdef LIFT_PROFILE_ME2
                lift_me2_svc_exit_process("svcExitProcess:no_present");
#else
                svcExitProcess();
#endif
                return;
            }
        }
    }
}

/* Every mark: SD .partial (open+append+close), debug string, stdout (ring -> .log / nxlink). */
static void mark(const char *s) {
    if (!lift_diag_enabled()) {
        if (strstr(s, "FAIL") || strstr(s, "ERROR")) fprintf(stderr, "%s\n", s);
        return;
    }
    lift_early_mark(s);
    printf("%s\n", s);
    fflush(stdout);
    lift_log_flush();
}
/* fmt takes up to two %ld */
static void markf(const char *fmt, long a, long b) {
    if (!lift_diag_enabled()) return;
    char m[160];
    snprintf(m, sizeof m, fmt, a, b);
    mark(m);
}

void userAppInit(void) { lift_log_early("LIFT_APPINIT_OK"); }

/* The lifted code recurses on the host stack: run it on its own big thread (the cooperative
 * guest threads are fibers on this OS thread, switched by lift_threads.c). */
extern void me1_threads_activate_main(void);
static void runtime_thread(void *arg) {
    __atomic_store_n(&g_runtime_tid, tanda_cur_tid(), __ATOMIC_RELEASE);
    me1_threads_activate_main();
    (void)arg;
    g_thread_ran = 1;
    mark("LIFT_RUNTIME_THREAD_RUNNING");
#if LIFT_STOP == 4
    g_entry_done = 1;
    return;
#else
#if LIFT_FAULT == 1
    mark("LIFT_FAULT_TEST runtime thread: writing to address 0 now");
    *(volatile int *)0 = 1;
    mark("LIFT_FAULT_TEST NOT REACHED");
    g_entry_done = 1;
    return;
#endif
    {
        mark("LIFT_REGS_BEGIN");
        char m[240];
        uint64_t sp_now; __asm__ volatile("mov %0, sp" : "=r"(sp_now));
        snprintf(m, sizeof m, "LIFT_REGS x28(base)=%p x26(guest sp off)=0x%llx x27(FS off)=0x%llx rdi=0x%llx rsi=0x%llx host_sp=0x%llx tpidr_el0=%p fn=%p",
                 (void *)guest, (unsigned long long)LIFT_STACK_OFF, (unsigned long long)LIFT_TLS_OFF,
                 (unsigned long long)LIFT_ARGS_OFF, (unsigned long long)(LIFT_ARGS_OFF + 0x40), (unsigned long long)sp_now,
                 armGetTls(), (void *)&_fn_0x80);
        mark(m);
        mark("LIFT_REGS_END");
    }
    mark("LIFT_TRACE_JUMP_BEGIN");
    lift_trace("JUMP", "_fn_0x80", (uint64_t)(uintptr_t)&_fn_0x80, (uint64_t)(uintptr_t)guest);
    mark("LIFT_TRACE_JUMP_END");
    mark("LIFT_JUMP_FN80 (call_guest_prologue)");
#ifdef LIFT_PROFILE_ME2
    printf("LIFT_GUEST_ENTRY fn_0x80\n");
    fflush(stdout);
#endif
    { extern int me1_native_main_start(void);
      if(me1_native_main_start()){mark("LIFT_NATIVE_MAIN_FAILED");g_entry_done=1;return;} }
#ifdef LIFT_PROFILE_ME2
    static const uint64_t me2_libc_inits[] = {
        0x2900780ULL, 0x2967df0ULL, 0x2964e00ULL, 0x299f3d0ULL,
        0x299ecb0ULL, 0x299e080ULL, 0x299a5e0ULL, 0x2998450ULL,
        0x2992b20ULL, 0x2992280ULL, 0x2990900ULL, 0x298e2b0ULL,
        0x298dfb0ULL, 0x298db80ULL, 0x298d870ULL, 0x298cd40ULL,
        0x298c560ULL, 0x2989230ULL, 0x2987040ULL, 0x2981b90ULL,
        0x29813f0ULL, 0x297fad0ULL, 0x297d6f0ULL, 0x297d3f0ULL,
        0x297cfc0ULL, 0x297ccb0ULL, 0x297c1f0ULL, 0x297bf10ULL,
        0x296c090ULL, 0x29687e0ULL, 0x2968780ULL, 0x2968720ULL,
        0x2968040ULL, 0x2967e30ULL, 0x2964e50ULL, 0x2963e00ULL
    };
    fprintf(stderr, "[ME2_STAGE] libc_start\n");
    fflush(stderr);
    for (size_t i = 0; i < sizeof me2_libc_inits / sizeof me2_libc_inits[0]; ++i) {
        fprintf(stderr, "[ME2_INIT] begin index=%zu target=0x%llx\n", i,
                (unsigned long long)me2_libc_inits[i]);
        fflush(stderr);
        void *init_fn = recomp_lookup_guest(me2_libc_inits[i]);
        uint64_t init_rc = call_guest_prologue(init_fn, (uint64_t)(uintptr_t)guest,
                                               LIFT_STACK_OFF, LIFT_TLS_OFF, 0, 0);
        fprintf(stderr, "[ME2_INIT] done index=%zu target=0x%llx rc=0x%llx\n", i,
                (unsigned long long)me2_libc_inits[i], (unsigned long long)init_rc);
        fflush(stderr);
    }
    fprintf(stderr, "[ME2_INIT] libc.prx executed=%zu total=36\n",
            sizeof me2_libc_inits / sizeof me2_libc_inits[0]);
    fprintf(stderr, "[ME2_STAGE] libc_done\n");
    fprintf(stderr, "[ME2_STAGE] entry_fn_0x80\n");
    fflush(stderr);
#endif
    mark("LIFT_CALL_PROLOGUE_BEGIN");
    pf_switch_principal();
    pf_event(PF_ROOT,0,0);
    lift_terminal_record("guest_main_enter",NULL,0);
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
    if(!lift_partial_enter())lift_partial_park();
#endif
    {
        jmp_buf leave_env;
        int unwound = 0;
        if (setjmp(leave_env) == 0) {
            lift_leave_set_unwind_target(&leave_env);
            g_entry_rax = call_guest_prologue((void *)&_fn_0x80, (uint64_t)(uintptr_t)guest, LIFT_STACK_OFF, LIFT_TLS_OFF,
                                              LIFT_ARGS_OFF, LIFT_ARGS_OFF + 0x40);
            lift_leave_set_unwind_target(NULL);
        } else {
            lift_leave_set_unwind_target(NULL);
            unwound = 1;
        }
        lift_partial_leave();
        if (!unwound) pf_event(PF_END,0,0);
    }
    lift_terminal_values("guest_main_return",g_entry_rax,(uintptr_t)__builtin_return_address(0),0,0);
#ifdef LIFT_PROFILE_ME2
    fprintf(stderr, "[ME2_STAGE] main_returned rc=0x%llx host_ra=0x%llx guest_sp=0x%llx\n",
            (unsigned long long)g_entry_rax,
            (unsigned long long)(uintptr_t)__builtin_return_address(0),
            (unsigned long long)LIFT_STACK_OFF);
    fflush(stderr);
#endif
    __atomic_store_n(&g_entry_done, 1, __ATOMIC_RELEASE);
#endif
}

#if defined(LIFT_CEILING_SINK) || defined(ME1_PC_NULL_RENDERER)
#include "lift_render_job.h"
#ifdef LIFT_CEILING_SINK
#include <fcntl.h>
#include <errno.h>
#include "lift_ceiling.h"
#endif
static void ceiling_noop_sink(const LiftRenderJob *job, void *user) {
#ifdef ME1_PC_NULL_RENDERER
    (void)user;
    const uint64_t flip = job->flip_id;
    if (flip && !(flip & (flip - 1)))
        lift_terminal_values("pc_null_flip", flip, 0, 0, 0);
#else
    (void)job; (void)user;
    lift_ceiling_record(armTicksToNs(armGetSystemTick()));
#endif
}
#endif

static int stop_here(int n) {
    if (LIFT_STOP != n) return 0;
#if !defined(LIFT_SAFE_PARTIAL_MODE) || !LIFT_SAFE_PARTIAL_MODE
    markf("LIFT_STOP_%ld clean exit (build s%ld)", n, n);
#endif
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
    (void)lift_partial_service();lift_partial_park();
#endif
    lift_rumble_shutdown();
    lift_diag_main_cpu_snapshot_cpu();
    lift_pc_sampler_stop();
    lift_sampler_stop();
#ifdef LIFT_VIDEOCORE
    { extern void lift_vc_bridge_stop(void); lift_vc_bridge_stop(); }
#endif
    { extern void lift_profile_final(void); lift_profile_final(); }
    lift_terminal_record("main_return",NULL,0);
    lift_terminal_stop_heartbeat();
    { extern void lift_session_end(void); lift_session_end(); }
    lift_trace_tail_flush();
    mark("LIFT_EXIT");
    lift_trace_tail_flush();
    lift_log_flush();
    return 1;
}

/* Run once while the render bridge is still alive. The normal epilogue below
 * remains idempotent; none of these closers reopens a failed SD destination. */
static unsigned capture_finalized;
void lift_capture_exit_finalize(void) {
    if(lift_capture_exit_active()&&!lift_capture_exit_closed())return;
    if(__atomic_exchange_n(&capture_finalized,1,__ATOMIC_ACQ_REL))return;
    lift_capture_ppm_finalize();
    lift_diag_main_cpu_snapshot_cpu();
    lift_pc_sampler_stop();
    lift_sampler_stop();
    { extern void lift_profile_final(void); lift_profile_final(); }
    { extern void lift_vc_emit_draw_pipe_summary(void) __attribute__((weak)); if(lift_vc_emit_draw_pipe_summary)lift_vc_emit_draw_pipe_summary(); }
    { extern void lift_pgo_dump(void) __attribute__((weak)); if(lift_pgo_dump)lift_pgo_dump(); }
    { extern void lift_session_end(void); lift_session_end(); }
    lift_log_flush();
    { extern void lift_overlay_shutdown(void) __attribute__((weak)); if(lift_overlay_shutdown)lift_overlay_shutdown(); }
    { extern void lift_log_close(void) __attribute__((weak)); if(lift_log_close)lift_log_close(); }
    { extern void lift_session_close_files(void) __attribute__((weak)); if(lift_session_close_files)lift_session_close_files(); }
}

#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
/* Fixed-core 6-core sched policy (cpypwn/bloodborne-ounce, bb_switch_sched.c, GPL-2.0-or-later). */
static Result fixed_cores_create_watchdog(Thread *t, ThreadFunc fn) {
    u64 pmask = 0;
    Result irc = svcGetInfo(&pmask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    int has_c5 = R_SUCCEEDED(irc) && ((pmask & 0x20u) != 0);
    Result rc = threadCreate(t, fn, NULL, NULL, 16u * 1024u, 0x30, has_c5 ? 5 : -2);
    if (R_SUCCEEDED(rc) && has_c5 && (pmask & 0x30u))
        (void)svcSetThreadCoreMask(t->handle, 5, pmask & 0x30u);
    return rc;
}
#endif

static int lift_exit_wait_main_thread(void);
static void lift_exit_dump_vc_and_pgo(void);
static void lift_exit_tanda_log_alive(int total_alive, int left_workers, int main_alive);
static void lift_exit_audio_cleanup(void);
static void lift_exit_trace_capture_shutdown(void);
static void lift_exit_vc_bridge_stop(void);
static void lift_exit_close_logs_and_session(void);
static void lift_exit_tanda_finish(int join_watchdog);
static void lift_exit_svc_process(void);

extern void lift_overlay_set_nro_name(const char *path) __attribute__((weak));
int main(int argc, char **argv) {
    __atomic_store_n(&g_main_tid, tanda_cur_tid(), __ATOMIC_RELEASE);
    if (lift_overlay_set_nro_name) {
        if (argc > 0 && argv && argv[0] && argv[0][0]) lift_overlay_set_nro_name(argv[0]);
        else lift_overlay_set_nro_name(LIFT_STR(LIFT_NAME));
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--tanda-return") == 0 && i + 1 < argc && argv[i + 1][0]) {
            snprintf(g_tanda_return_path, sizeof g_tanda_return_path, "%s", argv[i + 1]);
            g_tanda_auto = 1;
            i++;
        } else if (strcmp(argv[i], "--tanda-test=abort") == 0) {
            g_tanda_test_mode = TANDA_TEST_ABORT;
        } else if (strcmp(argv[i], "--tanda-test=segv") == 0) {
            g_tanda_test_mode = TANDA_TEST_SEGV;
        } else if (strcmp(argv[i], "--tanda-test=hang") == 0) {
            g_tanda_test_mode = TANDA_TEST_HANG;
        } else if (strcmp(argv[i], "--walk-bench") == 0) {
            g_tanda_walk = 1;
        }
    }
    if (g_tanda_return_path[0] && lift_tanda_set_return_path) {
        lift_tanda_set_return_path(g_tanda_return_path);
    }
    if (!g_tanda_auto && remove("/switch/tanda/auto.flag") == 0) {
        g_tanda_auto = 1;
    }
    if (!g_tanda_walk && access("sdmc:/switch/me1-walk.enable", F_OK) == 0) {
        g_tanda_walk = 1;
    }
    if (!g_tanda_walk && !g_tanda_eden_pan && access("sdmc:/switch/me1-eden-pan.enable", F_OK) == 0) {
        g_tanda_eden_pan = 1;
    }
    lift_session_boot_trace("main.enter",0,0,NULL);
    lift_log_open_sd("sdmc:/" LIFT_STR(LIFT_NAME) ".log");
    if (g_tanda_auto) {
        char msg[600];
        snprintf(msg, sizeof msg, "TANDA_AUTO active return=%s",
                 g_tanda_return_path[0] ? g_tanda_return_path : "(auto.flag)");
        tanda_log_line(msg);
    }
    if (g_tanda_walk) {
        tanda_log_line("TANDA_WALK active");
    }
    if (g_tanda_eden_pan) {
        tanda_log_line("TANDA_EDEN_PAN active");
    }
    { char terminal_path[512];
      if(lift_session_path(terminal_path,sizeof terminal_path,"terminal.log") && lift_terminal_init(terminal_path,lift_session_build(),lift_session_run())) (void)lift_terminal_start_heartbeat();
      else (void)lift_session_failure("terminal","open_failed",-1,0,-1,0); } /* reserve identity before any file mark */
    lift_session_boot_trace("main.session.ready",1,0,lift_session_directory());
    pf_switch_init();
    lift_early_mark("LIFT_MAIN");                         /* first line of main, straight to the SD */
    lift_log_early("LIFT_MAIN");
    {
        const char *mask_src = "default";
        uint32_t dyn_mask = 0x7u;
        FILE *mf = fopen("sdmc:/switch/me1-dyn-mask.cfg", "rb");
        if (!mf) {
            mf = fopen("/switch/me1-dyn-mask.cfg", "rb");
        }
        if (mf) {
            char mbuf[64];
            size_t mn = fread(mbuf, 1, sizeof(mbuf) - 1, mf);
            fclose(mf);
            mbuf[mn] = '\0';
            char *mend = NULL;
            unsigned long mval = strtoul(mbuf, &mend, 0);
            if (mend != mbuf) {
                dyn_mask = (uint32_t)(mval & 0x7UL);
                mask_src = "cfg";
            } else {
                mask_src = "cfg_parse_err";
            }
        }
        if (ue3_bp_shadow_set_dyn_mask) {
            ue3_bp_shadow_set_dyn_mask(dyn_mask);
        }
        char mmsg[128];
        snprintf(mmsg, sizeof(mmsg), "[UE3_BP_DYN_MASK] mask=0x%x source=%s",
                 (unsigned)dyn_mask, mask_src);
        lift_log_early(mmsg);
        mark(mmsg);
    }
    {
        const char *cb_src = "default";
        uint32_t cb_mb = 16u;
        FILE *cf = fopen("sdmc:/switch/me1-cb-blob-mb.cfg", "rb");
        if (!cf) {
            cf = fopen("/switch/me1-cb-blob-mb.cfg", "rb");
        }
        if (cf) {
            char cbuf[64];
            size_t cn = fread(cbuf, 1, sizeof(cbuf) - 1, cf);
            fclose(cf);
            cbuf[cn] = '\0';
            char *cend = NULL;
            unsigned long cval = strtoul(cbuf, &cend, 0);
            if (cend != cbuf && (cval == 4UL || cval == 8UL || cval == 16UL)) {
                cb_mb = (uint32_t)cval;
                cb_src = "cfg";
            } else {
                cb_src = "cfg_parse_err";
            }
        }
        if (ue3_bp_shadow_set_cb_blob_mb) {
            cb_mb = ue3_bp_shadow_set_cb_blob_mb(cb_mb);
        }
        char cmsg[128];
        snprintf(cmsg, sizeof(cmsg), "[UE3_BP_CB_BLOB_MB] mb=%u source=%s",
                 (unsigned)cb_mb, cb_src);
        lift_log_early(cmsg);
        mark(cmsg);
    }
    lift_trace_open();
    /* Session/log already reserved before LIFT_MAIN. */
    mark("LIFT_BUILD " LIFT_BUILD_HASH " " LIFT_TRACE_MODE " time_yield");
    {
        extern int me1_exp1_skip_usleep_yield_enabled(void);
        extern int me1_exp3_main_yield7_enabled(void);
        char exp_banner[128];
        snprintf(exp_banner, sizeof exp_banner, "ME1_PERF_SWITCHES exp1_skip_usleep_yield=%d exp3_main_yield7=%d",
                 me1_exp1_skip_usleep_yield_enabled(), me1_exp3_main_yield7_enabled());
        mark(exp_banner);
    }
    int nx = lift_log_attach_nxlink();
    mark(nx ? "LIFT_NXLINK_OK (stdio -> PC, TCP 28771)" : "LIFT_NXLINK_FAIL (SD log only)");
    mark("LIFT_NO_CONSOLEINIT");
    lift_fios_selfcheck();                                 /* directory rejection, see lift_fs_guard.c */
    PadState pad;
    mark("LIFT_PAD_BEGIN");
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad);
    mark("LIFT_PAD_OK");
    me1_io_set_pad_sampler(nro_pad_sampler);
    mark("LIFT_PAD_SAMPLER");
#ifdef LIFT_SHEPARD_TRACE
    mark("SHEPARD_TRACE active");
#endif
#ifdef LIFT_VIDEOCORE
    { extern void lift_profile_integration_register(void); lift_profile_integration_register(); }
#endif
#ifdef LIFT_T73_SIX_CORE
    { extern void lift_2c0_bind(const char *,int); lift_2c0_bind("input",0); }
#endif
    int sr = lift_sampler_start();
    markf("LIFT_SAMPLER rc=%ld", sr, 0);

    /* ---- step 1: guest arena */
    mark("LIFT_ARENA_BEGIN");
    int arc = lift_arena_map();
    {
        char m[160];
        snprintf(m, sizeof m, "LIFT_ARENA %s rc=%d base=%p size=0x%llx", arc ? "FAIL" : "OK", arc, (void *)guest,
                 (unsigned long long)LIFT_GUEST_SIZE);
        mark(m);
    }
    if (arc) goto idle;
    /* Arena must be all zero (QEMU hands the guest zeroed RAM and the crt relies on it).  Done in 256 MiB steps with
     * a mark and a timestamp each, so a fault here (page not backed) is localised; also proves every page is mapped. */
    {
        const uint64_t t0 = armGetSystemTick();
        for (uint64_t off = 0; off < LIFT_GUEST_SIZE; off += 0x10000000ull) {
            uint64_t len = LIFT_GUEST_SIZE - off < 0x10000000ull ? LIFT_GUEST_SIZE - off : 0x10000000ull;
            memset(guest + off, 0, len);
            char m[120];
            snprintf(m, sizeof m, "LIFT_ARENA_ZERO off=0x%llx len=0x%llx t=%llu ms", (unsigned long long)off,
                     (unsigned long long)len, (unsigned long long)armTicksToNs(armGetSystemTick() - t0) / 1000000ull);
            mark(m);
        }
    }
    if (stop_here(1)) return 0;

    /* ---- step 2: guest image */
    mark("LIFT_IMAGE_BEGIN");
#ifdef LIFT_PROFILE_ME2
    long n = lift_arena_load_image("sdmc:/me2/guest_image.bin");
#else
    long n = lift_arena_load_image("sdmc:/me1/guest_image.bin");
#endif
#ifdef LIFT_PROFILE_ME2
    printf("LIFT_IMAGE bytes=%ld\n", n);
    fflush(stdout);
#endif
    markf("LIFT_IMAGE bytes=%ld", n, 0);                   /* bytes<0 = -errno */
    mark(n > 0 ? "LIFT_IMAGE OK" : "LIFT_IMAGE FAIL");
    if (n <= 0) goto idle;
    if (stop_here(2)) return 0;

    /* ---- step 3: init state + import patching */
    mark("LIFT_INIT_STATE_BEGIN");
    lift_arena_init_state();
#ifdef LIFT_PROFILE_ME2
    printf("LIFT_INIT_STATE_END\n");
    fflush(stdout);
#endif
    mark("LIFT_INIT_STATE_END");
    mark("LIFT_PATCH_IMPORTS_BEGIN");
    markf("LIFT_PATCH_IMPORTS rc=%ld", lift_patch_imports(), 0);
    if (stop_here(3)) return 0;
#ifdef LIFT_GFX
    /* GFX variant: every VideoOut flip becomes a render job replayed and shown by renderer/replay (opt-in, GFX=1) */
#if defined(LIFT_CEILING_SINK) || defined(ME1_PC_NULL_RENDERER)
    lift_render_set_guest(guest, LIFT_GUEST_SIZE);
    lift_render_set_sink(ceiling_noop_sink, NULL);
    mark("LIFT_CEILING_NOOP_SINK_ON");
#else
    lift_gfx_install(guest, LIFT_GUEST_SIZE, LIFT_GFX_PRESENT_FRAMES);
    mark("LIFT_GFX_SINK_ON");
#endif
#endif

#if LIFT_FAULT == 2
    mark("LIFT_FAULT_TEST main thread: writing to address 0 now");
    *(volatile int *)0 = 1;
    mark("LIFT_FAULT_TEST NOT REACHED");
#endif
    lift_overlay_runtime_init();
    { extern void lift_perf_boost_start(void); lift_perf_boost_start(); }
    /* ---- step 4: runtime thread (32 MiB host stack), and in the full build the jump to the guest */
    {
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
        if(!lift_partial_start_linked())lift_partial_park();
#endif
        mark("LIFT_THREAD_CREATE_BEGIN");
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
        {
            u64 pmask = 0;
            Result irc = svcGetInfo(&pmask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
            int has_c0 = R_SUCCEEDED(irc) && ((pmask & 0x01u) != 0);
            g_runtime_tr = threadCreate(&g_runtime_thread, runtime_thread, NULL, NULL, RUNTIME_STACK, 0x2B, has_c0 ? 0 : -2);
            if (R_SUCCEEDED(g_runtime_tr) && has_c0)
                (void)svcSetThreadCoreMask(g_runtime_thread.handle, 0, 0x01u);
        }
#else
        g_runtime_tr = threadCreate(&g_runtime_thread, runtime_thread, NULL, NULL, RUNTIME_STACK, 0x2E, -2);
#endif
        markf("LIFT_THREAD_CREATE rc=0x%lx", (long)g_runtime_tr, 0);
        if (R_SUCCEEDED(g_runtime_tr)) {
            g_runtime_tr = threadStart(&g_runtime_thread);
            markf("LIFT_THREAD_START rc=0x%lx", (long)g_runtime_tr, 0);
        }
        if (LIFT_STOP == 4) {
            for (int i = 0; i < 100 && !g_entry_done; i++) svcSleepThread(50000000ll);
            markf("LIFT_THREAD_RAN=%ld done=%ld", g_thread_ran, g_entry_done);
            if (R_SUCCEEDED(g_runtime_tr)) { threadWaitForExit(&g_runtime_thread); threadClose(&g_runtime_thread); g_runtime_tr = 1; }
            mark("LIFT_THREAD_JOINED");
            if (stop_here(4)) return 0;
        }
    }

idle:
    mark("LIFT_READY (press + and - to exit)");
    if (g_tanda_return_path[0]) {
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
        Result swd_tr = fixed_cores_create_watchdog(&g_stall_wd_thread, tanda_stall_watchdog_thread);
#else
        Result swd_tr = threadCreate(&g_stall_wd_thread, tanda_stall_watchdog_thread, NULL, NULL, 16u * 1024u, 0x2C, -2);
#endif
        if (R_SUCCEEDED(swd_tr)) {
            swd_tr = threadStart(&g_stall_wd_thread);
            if (R_SUCCEEDED(swd_tr)) __atomic_store_n(&g_stall_wd_started, 1, __ATOMIC_RELEASE);
            else (void)threadClose(&g_stall_wd_thread);
        }
    }
    mark("LIFT_IDLE_LOOP_BEGIN");
    int reported = 0;
#ifdef LIFT_SHEPARD_TRACE
    uint64_t last_hid = 0;
#endif
    int l3r3_down = 0, l3r3_fired = 0;
    uint64_t l3r3_since_ms = 0;
    enum {
        TANDA_FSM_WAIT_MENU = 0,
        TANDA_FSM_PRESS_X,
        TANDA_FSM_HOLD_X,
        TANDA_FSM_VERIFY_X,
        TANDA_FSM_WAIT_RESUME_SETTLE,
        TANDA_FSM_WAIT_LOAD,
        TANDA_FSM_MARKED,
        TANDA_FSM_FAILED
    };
    int fsm_state = TANDA_FSM_WAIT_MENU, fsm_step = 0, fsm_attempts = 0, fsm_load_retries = 0;
    uint64_t fsm_boot_ms = armTicksToNs(armGetSystemTick()) / 1000000ull;
    uint64_t fsm_hold_until_ms = 0, fsm_verify_deadline_ms = 0;
    uint64_t fsm_resume_enter_ms = 0, fsm_load_enter_ms = 0, fsm_load_enter_flips = 0, fsm_last_pkg_poll_ms = 0, fsm_scene_ready_ms = 0;
    uint64_t fsm_mark_ms = 0;
    uint64_t fsm_mark_pub = 0;
    int walk_last_seg = -1;
    char fsm_last_pkg[96] = {0};
    uint64_t prev_flips = 0, last_flip_ms = fsm_boot_ms, stable_flips_since_ms = fsm_boot_ms, normandy_stable_since_ms = fsm_boot_ms, max_gap_since_press = 0;
    unsigned prev_shaders = 0;
    uint64_t last_shader_change_ms = 0;
    uint64_t base_search = 0, base_mount = 0, base_read = 0;
    uint64_t sr_prev_flips = 0, sr_last_flip_ms = fsm_boot_ms;
    uint64_t sr_stable_flips = 0, sr_img_stable_flips = 0, sr_last_img_creates = 0;
    uint64_t sr_arm_img_creates = 0;
    int sr_was_armed = 0;
    uint64_t sr_pkg_ready_since_ms = 0;
    uint64_t sr_last_pkg_poll_ms = 0;
    char sr_last_pkg[96] = {0};
    unsigned sr_prev_shaders = 0;
    uint64_t sr_last_shader_change_ms = 0;
    if (g_tanda_auto) tanda_note_state("boot_wait_menu", fsm_boot_ms, "min_wait_ms=30000");
#ifdef ME1_TUNE_MENU
    mkdir("sdmc:/switch", 0755);
    mkdir("sdmc:/switch/tanda", 0755);
    tune_menu_bridge_init("sdmc:/switch/tanda/tune_menu.cfg", "sdmc:/switch/tanda/manual.flag");
    tune_menu_bridge_tick_heartbeat((uint64_t)time(NULL),
                                    (double)armTicksToNs(armGetSystemTick()) / 1e9, true);
    uint64_t tm_last_pkg_poll_ms = 0;
    char tm_last_pkg[96] = {0};
#endif
    while (appletMainLoop()) {
        if (lift_tanda_stop_requested && lift_tanda_stop_requested() &&
            !(lift_tanda_is_exit_owner && lift_tanda_is_exit_owner())) {
            __atomic_store_n(&g_tanda_main_exited, 1, __ATOMIC_RELEASE);
            svcExitThread();
        }
        padUpdate(&pad);
        /* Select only an active source; never use PadState's aggregate style
         * when initializing actuators for a particular controller. */
        HidNpadIdType rumble_id = padIsHandheld(&pad) ? HidNpadIdType_Handheld : HidNpadIdType_No1;
        bool rumble_connected = padIsConnected(&pad) && padIsNpadActive(&pad, rumble_id);
        lift_rumble_tick(rumble_id, rumble_connected ? hidGetNpadStyleSet(rumble_id) : 0,
                         rumble_connected);
        uint64_t hid = padGetButtons(&pad);
        {
            const uint64_t masks[] = {HidNpadButton_ZL,HidNpadButton_ZR,HidNpadButton_Minus,HidNpadButton_Up,HidNpadButton_Down,HidNpadButton_Left,HidNpadButton_Right,HidNpadButton_A,HidNpadButton_B};
            uint32_t bits=0; for(unsigned i=0;i<9;i++) if(hid&masks[i]) bits|=1u<<i;
            /* Input witness for the loading request, not proof of guest readiness. */
            if(padGetButtonsDown(&pad)&HidNpadButton_A) {
                extern unsigned lift_overlay_is_open(void);
#ifdef ME1_TUNE_MENU
                if(!lift_overlay_is_open() && !tune_menu_bridge_captures_input())lift_capture_observe_phase(1,armTicksToNs(armGetSystemTick()));
#else
                if(!lift_overlay_is_open())lift_capture_observe_phase(1,armTicksToNs(armGetSystemTick()));
#endif
            }
            (void)lift_overlay_runtime_input(bits,armTicksToNs(armGetSystemTick()));
#ifdef ME1_TUNE_MENU
            {
                uint32_t tm_bits = 0;
                if (hid & HidNpadButton_L)     tm_bits |= TUNE_MENU_BTN_L;
                if (hid & HidNpadButton_R)     tm_bits |= TUNE_MENU_BTN_R;
                if (hid & HidNpadButton_Minus) tm_bits |= TUNE_MENU_BTN_MINUS;
                if (hid & HidNpadButton_Plus)  tm_bits |= TUNE_MENU_BTN_PLUS;
                if (hid & HidNpadButton_A)     tm_bits |= TUNE_MENU_BTN_A;
                if (hid & HidNpadButton_B)     tm_bits |= TUNE_MENU_BTN_B;
                if (hid & HidNpadButton_X)     tm_bits |= TUNE_MENU_BTN_X;
                if (hid & HidNpadButton_Y)     tm_bits |= TUNE_MENU_BTN_Y;
                if (hid & HidNpadButton_Up)    tm_bits |= TUNE_MENU_BTN_DPAD_UP;
                if (hid & HidNpadButton_Down)  tm_bits |= TUNE_MENU_BTN_DPAD_DOWN;
                if (hid & HidNpadButton_Left)   tm_bits |= TUNE_MENU_BTN_DPAD_LEFT;
                if (hid & HidNpadButton_Right)  tm_bits |= TUNE_MENU_BTN_DPAD_RIGHT;
                if (hid & HidNpadButton_StickL) tm_bits |= TUNE_MENU_BTN_STICK_L;
                if (hid & HidNpadButton_StickR) tm_bits |= TUNE_MENU_BTN_STICK_R;
                const uint64_t tm_now_ns = armTicksToNs(armGetSystemTick());
                const double tm_now_s = (double)tm_now_ns / 1e9;
                tune_menu_bridge_input(tm_bits, tm_now_s);
                tune_menu_bridge_tick_heartbeat((uint64_t)time(NULL), tm_now_s, false);
            }
#endif
            extern void lift_perf_overlay_tick(void); extern void lift_overlay_sample_system(void);
            lift_perf_overlay_tick(); lift_overlay_sample_system();
        }
        { extern void lift_off_bench_poll(uint64_t) __attribute__((weak)); if(lift_off_bench_poll)lift_off_bench_poll(armTicksToNs(armGetSystemTick())/1000000ull); }
        /* Joint capture opts in only after admission. The HUD must confirm an
         * actual final-result draw; all registered streams must be closed. */
        { extern int lift_capture_exit_poll(uint64_t) __attribute__((weak));
#ifdef ME1_TUNE_MENU
          extern int me1_tune_sweep_is_active(void) __attribute__((weak));
          extern int me1_tune_sweep_is_finished(void) __attribute__((weak));
          const uint64_t sweep_now_ms = armTicksToNs(armGetSystemTick())/1000000ull;
          if (me1_tune_sweep_is_active && me1_tune_sweep_is_active()) {
              if (sweep_now_ms >= fsm_boot_ms && (sweep_now_ms - fsm_boot_ms) >= 540000ull) break;
          } else if (me1_tune_sweep_is_finished && me1_tune_sweep_is_finished()) {
              break;
          } else if (lift_capture_exit_poll && lift_capture_exit_poll(sweep_now_ms)) break;
#else
          if (lift_capture_exit_poll && lift_capture_exit_poll(armTicksToNs(armGetSystemTick())/1000000ull)) break;
#endif
        }
        if (lift_exit_chord_update(hid, padGetButtonsDown(&pad),
                                   HidNpadButton_Plus, HidNpadButton_Minus,
                                   padIsConnected(&pad))) break;
        {
            uint64_t loop_now_ns = armTicksToNs(armGetSystemTick());
            uint64_t loop_now_ms = loop_now_ns / 1000000ull;
            HidAnalogStickState l = padGetStickPos(&pad, 0), r = padGetStickPos(&pad, 1);
            lift_overlay_runtime_filter_pad(&hid,&l.x,&l.y,&r.x,&r.y);
#ifdef ME1_TUNE_MENU
            if (tune_menu_bridge_captures_input()) {
                hid = 0;
                l.x = 0; l.y = 0;
                r.x = 0; r.y = 0;
            }
            if (tune_menu_bridge_is_visible() && lift_scene_loaded_world_package &&
                (loop_now_ms - tm_last_pkg_poll_ms) >= 1000ull) {
                tm_last_pkg_poll_ms = loop_now_ms;
                char pkg_buf[96] = {0};
                if (lift_scene_loaded_world_package(pkg_buf, sizeof pkg_buf) &&
                    pkg_buf[0] != '\0' && strcmp(pkg_buf, tm_last_pkg) != 0) {
                    snprintf(tm_last_pkg, sizeof tm_last_pkg, "%s", pkg_buf);
                    tune_menu_bridge_set_scene(tm_last_pkg);
                }
            }
#endif
            g_hid_lx = l.x; g_hid_ly = l.y; g_hid_rx = r.x; g_hid_ry = r.y;

#ifndef ME1_TUNE_MENU
            /* Manual shortcut L3+R3 (held >= 300 ms): start 60 s bench without overlay or diag. */
            const uint64_t bench_chord = HidNpadButton_StickL | HidNpadButton_StickR;
            if (!me1_ime_active() && (hid & bench_chord) == bench_chord) {
                if (!l3r3_down) { l3r3_down = 1; l3r3_since_ms = loop_now_ms; }
                else if (!l3r3_fired && (loop_now_ms - l3r3_since_ms) >= 300ull) {
                    l3r3_fired = 1;
                    tanda_start_bench_mark(loop_now_ns, "l3_r3");
                }
                hid &= ~bench_chord;
            } else {
                l3r3_down = 0;
                l3r3_fired = 0;
            }
#else
            (void)l3r3_down; (void)l3r3_fired; (void)l3r3_since_ms;
#endif

            uint64_t auto_hid = 0;
            uint64_t flips = 0;
            unsigned shaders = 0;
            int need_metrics = (g_tanda_auto && fsm_state < TANDA_FSM_MARKED) ||
                               !__atomic_load_n(&g_scene_ready, __ATOMIC_ACQUIRE);
            if (need_metrics) {
                flips = lift_render_flips ? lift_render_flips() : 0;
                shaders = lift_overlay_shader_count ? lift_overlay_shader_count() : 0;
            }
            if (!__atomic_load_n(&g_scene_ready, __ATOMIC_ACQUIRE)) {
                if (shaders != sr_prev_shaders) {
                    sr_prev_shaders = shaders;
                    sr_last_shader_change_ms = loop_now_ms;
                }
                int sr_shaders_done = (shaders == 0 && flips > 0) ||
                                      (sr_last_shader_change_ms != 0 &&
                                       (loop_now_ms - sr_last_shader_change_ms) >= 5000ull);
                int sr_armed = !g_tanda_auto ||
                               (fsm_state >= TANDA_FSM_WAIT_LOAD && fsm_state != TANDA_FSM_FAILED);
                if (sr_armed) {
                    tanda_poll_world_pkg(&sr_last_pkg_poll_ms, sr_last_pkg, sizeof sr_last_pkg, loop_now_ms);
                    int sr_pkg_ready = (sr_last_pkg[0] != '\0' && !tanda_pkg_is_entrymenu(sr_last_pkg));
                    if (sr_pkg_ready) {
                        if (!sr_pkg_ready_since_ms) sr_pkg_ready_since_ms = loop_now_ms ? loop_now_ms : 1ull;
                    } else {
                        sr_pkg_ready_since_ms = 0;
                    }
                    int sr_not_entrymenu = !tanda_pkg_is_entrymenu(sr_last_pkg);
                    uint64_t img_creates = lift_vc_img_creates ? lift_vc_img_creates() : 0;
                    if (!sr_was_armed) {
                        sr_was_armed = 1;
                        sr_arm_img_creates = img_creates;
                        sr_last_img_creates = img_creates;
                    }
                    uint64_t sr_img_delta =
                        (img_creates >= sr_arm_img_creates) ? (img_creates - sr_arm_img_creates) : 0ull;
                    if (flips > sr_prev_flips) {
                        uint64_t sr_delta = flips - sr_prev_flips;
                        uint64_t sr_gap = loop_now_ms - sr_last_flip_ms;
                        if (sr_prev_flips == 0 || sr_gap >= 2000ull || !sr_pkg_ready) {
                            sr_stable_flips = 0;
                        } else {
                            sr_stable_flips += sr_delta;
                        }
                        if (sr_prev_flips == 0 || sr_gap >= 2000ull ||
                            sr_img_delta < 100ull || img_creates != sr_last_img_creates || !sr_not_entrymenu) {
                            sr_last_img_creates = img_creates;
                            sr_img_stable_flips = 0;
                        } else {
                            sr_img_stable_flips += sr_delta;
                        }
                        sr_last_flip_ms = loop_now_ms;
                        sr_prev_flips = flips;
                    } else {
                        if ((loop_now_ms - sr_last_flip_ms) >= 2000ull || !sr_pkg_ready) {
                            sr_stable_flips = 0;
                        }
                        if ((loop_now_ms - sr_last_flip_ms) >= 2000ull ||
                            sr_img_delta < 100ull || img_creates != sr_last_img_creates || !sr_not_entrymenu) {
                            sr_last_img_creates = img_creates;
                            sr_img_stable_flips = 0;
                        }
                    }
                    if (sr_pkg_ready && sr_shaders_done && sr_stable_flips >= 60ull &&
                        sr_img_delta >= 100ull && sr_img_stable_flips >= 30ull) {
                        tanda_scene_ready("pkg_ready");
                    } else if (sr_not_entrymenu && sr_img_delta >= 100ull && sr_img_stable_flips >= 120ull) {
                        tanda_scene_ready("img_stable");
                    } else if (sr_pkg_ready && sr_pkg_ready_since_ms != 0 &&
                               (loop_now_ms - sr_pkg_ready_since_ms) >= 60000ull &&
                               sr_stable_flips >= 60ull) {
                        tanda_scene_ready("pkg_ready_timeout");
                    }
                } else {
                    sr_prev_flips = flips;
                    sr_last_flip_ms = loop_now_ms;
                    sr_stable_flips = 0;
                    sr_img_stable_flips = 0;
                    sr_pkg_ready_since_ms = 0;
                    sr_was_armed = 0;
                    sr_arm_img_creates = lift_vc_img_creates ? lift_vc_img_creates() : 0;
                    sr_last_img_creates = sr_arm_img_creates;
                }
            }
#if LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
            if (!g_tanda_auto && !__atomic_load_n(&g_normandy_bench_ready, __ATOMIC_ACQUIRE)) {
                static uint64_t manual_pkg_poll_ms;
                static char manual_last_pkg[96];
                static uint64_t manual_pkg_ready_ms;
                tanda_poll_world_pkg(&manual_pkg_poll_ms, manual_last_pkg, sizeof manual_last_pkg, loop_now_ms);
                int manual_pkg_ready = (manual_last_pkg[0] != '\0' && !tanda_pkg_is_entrymenu(manual_last_pkg));
                if (manual_pkg_ready && __atomic_load_n(&g_scene_ready, __ATOMIC_ACQUIRE)) {
                    if (!manual_pkg_ready_ms) manual_pkg_ready_ms = loop_now_ms ? loop_now_ms : 1ull;
                    if ((loop_now_ms - manual_pkg_ready_ms) >= 2000ull) {
                        __atomic_store_n(&g_normandy_bench_ready, 1u, __ATOMIC_RELEASE);
                        char mc2_msg[160];
                        snprintf(mc2_msg, sizeof mc2_msg, "[MANUAL_C2] normandy_bench_ready=1 pkg=%s", manual_last_pkg);
                        tanda_log_line(mc2_msg);
                    }
                } else {
                    manual_pkg_ready_ms = 0;
                }
            }
#endif
            if (g_tanda_auto && fsm_state < TANDA_FSM_MARKED) {
                uint64_t sd_search = 0, sd_mount = 0, sd_read = 0;
                if (lift_savedata_activity) lift_savedata_activity(&sd_search, &sd_mount, &sd_read);

                if (flips > prev_flips) {
                    uint64_t delta_flips = flips - prev_flips;
                    uint64_t gap = loop_now_ms - last_flip_ms;
                    if (gap > max_gap_since_press) max_gap_since_press = gap;
                    if (gap >= 2000ull || prev_flips == 0) stable_flips_since_ms = loop_now_ms;
                    if (prev_flips == 0 || delta_flips > 1ull || gap < 15ull || gap > 300ull) {
                        normandy_stable_since_ms = loop_now_ms;
                    }
                    last_flip_ms = loop_now_ms;
                    prev_flips = flips;
                } else {
                    uint64_t stalled = loop_now_ms - last_flip_ms;
                    if (stalled > max_gap_since_press) max_gap_since_press = stalled;
                    if (flips == 0 || stalled >= 2000ull) stable_flips_since_ms = loop_now_ms;
                    if (flips == 0 || stalled > 400ull) normandy_stable_since_ms = loop_now_ms;
                }

                if (shaders != prev_shaders) {
                    prev_shaders = shaders;
                    last_shader_change_ms = loop_now_ms;
                }
                int shaders_done = (shaders == 0 && flips > 0) ||
                                   (last_shader_change_ms != 0 && (loop_now_ms - last_shader_change_ms) >= 5000ull);

                if ((loop_now_ms - fsm_boot_ms) >= 300000ull) {
                    static const char *const names[] = {"WAIT_MENU","PRESS_X","HOLD_X","VERIFY_X","WAIT_RESUME_SETTLE","WAIT_LOAD","MARKED","FAILED"};
                    char err[256];
                    snprintf(err, sizeof err,
                             "CARGA FALLIDA timeout_300s state=%s step=%d attempts=%d flips=%llu shaders=%u sd=%llu/%llu/%llu",
                             names[fsm_state], fsm_step, fsm_attempts, (unsigned long long)flips, shaders,
                             (unsigned long long)sd_search, (unsigned long long)sd_mount, (unsigned long long)sd_read);
                    tanda_log_line(err);
                    if (lift_capture_state_snapshot) lift_capture_state_snapshot("carga_fallida");
                    fsm_state = TANDA_FSM_FAILED;
                } else if (fsm_state == TANDA_FSM_WAIT_MENU) {
                    if ((loop_now_ms - fsm_boot_ms) >= 30000ull &&
                        shaders_done &&
                        flips > 0 && (loop_now_ms - stable_flips_since_ms) >= 5000ull) {
                        lift_capture_observe_phase(0u, loop_now_ns);
                        tanda_note_state("menu_detected", loop_now_ms, "ready_to_press_x");
                        fsm_step = 0; fsm_attempts = 0;
                        fsm_state = TANDA_FSM_PRESS_X;
                    }
                } else if (fsm_state == TANDA_FSM_PRESS_X) {
                    base_search = sd_search; base_mount = sd_mount; base_read = sd_read;
                    max_gap_since_press = 0;
                    fsm_hold_until_ms = loop_now_ms + 250ull;
                    auto_hid |= HidNpadButton_A;
                    char det[96];
                    snprintf(det, sizeof det, "step=%d attempt=%d", fsm_step, fsm_attempts + 1);
                    tanda_note_state(fsm_step == 0 ? "press_x_menu" : "press_x_resume", loop_now_ms, det);
                    fsm_state = TANDA_FSM_HOLD_X;
                } else if (fsm_state == TANDA_FSM_HOLD_X) {
                    if (loop_now_ms < fsm_hold_until_ms) {
                        auto_hid |= HidNpadButton_A;
                    } else {
                        fsm_attempts++;
                        fsm_verify_deadline_ms = loop_now_ms + 20000ull;
                        fsm_state = TANDA_FSM_VERIFY_X;
                    }
                } else if (fsm_state == TANDA_FSM_VERIFY_X) {
                    int load_io = (sd_mount > base_mount) || (sd_read > base_read);
                    int any_sd = load_io || (sd_search > base_search);
                    if (fsm_step == 0) {
                        if (any_sd || max_gap_since_press >= 1000ull) {
                            tanda_note_state(any_sd ? "menu_savedata_signal" : "menu_pause_signal", loop_now_ms, "await_resume_settle");
                            fsm_resume_enter_ms = loop_now_ms;
                            stable_flips_since_ms = loop_now_ms;
                            fsm_state = TANDA_FSM_WAIT_RESUME_SETTLE;
                        } else if (loop_now_ms >= fsm_verify_deadline_ms) {
                            if (fsm_attempts < 4) {
                                tanda_note_state("retry_x_menu", loop_now_ms, "no_signal_20s");
                                fsm_state = TANDA_FSM_PRESS_X;
                            } else {
                                tanda_log_line("CARGA FALLIDA state=VERIFY_X_MENU max_retries=4");
                                if (lift_capture_state_snapshot) lift_capture_state_snapshot("carga_fallida");
                                fsm_state = TANDA_FSM_FAILED;
                            }
                        }
                    } else {
                        /* Step 1 (Resume -> Load Normandy): as soon as loading starts, stop pressing anything. */
                        if (load_io || max_gap_since_press >= 1200ull) {
                            lift_capture_observe_phase(1u, loop_now_ns);
                            tanda_note_state("normandy_loading", loop_now_ms, load_io ? "signal=savedata_io" : "signal=load_pause");
                            fsm_load_enter_ms = loop_now_ms;
                            fsm_scene_ready_ms = 0;
                            fsm_load_enter_flips = flips;
                            fsm_last_pkg_poll_ms = 0;
                            fsm_last_pkg[0] = '\0';
                            stable_flips_since_ms = loop_now_ms;
                            normandy_stable_since_ms = loop_now_ms;
                            fsm_state = TANDA_FSM_WAIT_LOAD;
                        } else if (loop_now_ms >= fsm_verify_deadline_ms) {
                            if (fsm_attempts < 4) {
                                tanda_note_state("retry_x_resume", loop_now_ms, "no_load_signal_20s");
                                fsm_state = TANDA_FSM_PRESS_X;
                            } else {
                                tanda_log_line("CARGA FALLIDA state=VERIFY_X_RESUME max_retries=4");
                                if (lift_capture_state_snapshot) lift_capture_state_snapshot("carga_fallida");
                                fsm_state = TANDA_FSM_FAILED;
                            }
                        }
                    }
                } else if (fsm_state == TANDA_FSM_WAIT_RESUME_SETTLE) {
                    if ((loop_now_ms - fsm_resume_enter_ms) >= 3000ull &&
                        shaders_done &&
                        flips > 0 && (loop_now_ms - stable_flips_since_ms) >= 2000ull) {
                        fsm_step = 1; fsm_attempts = 0;
                        fsm_state = TANDA_FSM_PRESS_X;
                    }
                } else if (fsm_state == TANDA_FSM_WAIT_LOAD) {
                    /* No button injection during Normandy load.
                     * Poll loaded_world_package and require leaving ""/"entrymenu",
                     * plus >=20 s after normandy_loading and >=5 s of consecutive 15..300 ms frames. */
                    tanda_poll_world_pkg(&fsm_last_pkg_poll_ms, fsm_last_pkg, sizeof fsm_last_pkg, loop_now_ms);
                    extern int lift_tanda_is_scene_ready(void) __attribute__((weak));
                    if (lift_tanda_is_scene_ready && lift_tanda_is_scene_ready()) {
                        if (fsm_scene_ready_ms == 0) {
                            fsm_scene_ready_ms = loop_now_ms;
                        }
                    }
                    int scene_ready_settled = (fsm_scene_ready_ms != 0 &&
                                               (loop_now_ms - fsm_scene_ready_ms) >= 2000ull);
                    int timeout_40s = ((loop_now_ms - fsm_load_enter_ms) >= 40000ull);
                    int pkg_ready = !lift_scene_loaded_world_package ||
                                    (fsm_last_pkg[0] != '\0' && !tanda_pkg_is_entrymenu(fsm_last_pkg));
                    if (!pkg_ready &&
                        lift_scene_loaded_world_package &&
                        tanda_pkg_is_entrymenu(fsm_last_pkg) &&
                        (loop_now_ms - fsm_load_enter_ms) >= 15000ull) {
                        if (fsm_load_retries < 3) {
                            char det[96];
                            fsm_load_retries++;
                            snprintf(det, sizeof det, "pkg=%s retry=%d", fsm_last_pkg, fsm_load_retries);
                            tanda_note_state("retry_x_resume", loop_now_ms, det);
                            fsm_step = 1;
                            fsm_attempts = 0;
                            fsm_state = TANDA_FSM_PRESS_X;
                        } else {
                            tanda_log_line("CARGA FALLIDA state=WAIT_LOAD stuck_entrymenu max_retries=3");
                            if (lift_capture_state_snapshot) lift_capture_state_snapshot("carga_fallida");
                            fsm_state = TANDA_FSM_FAILED;
                        }
                    } else if (scene_ready_settled || timeout_40s) {
                        const char *reason = scene_ready_settled ? "scene_ready" : "timeout_40s";
                        char mark_det[128];
                        snprintf(mark_det, sizeof mark_det, "start_60s reason=%s pkg=%s",
                                 reason, fsm_last_pkg[0] ? fsm_last_pkg : "n/a");
                        tanda_note_state("normandy_mark", loop_now_ms, mark_det);
                        tanda_start_bench_mark(loop_now_ns, "tanda_auto");
#if LIFT_EXPERIMENT_EARLY_FLIP_DEFERRED
                        if (scene_ready_settled && pkg_ready && fsm_last_pkg[0] != '\0') {
                            __atomic_store_n(&g_normandy_bench_ready, 1u, __ATOMIC_RELEASE);
                        }
#endif
                        fsm_mark_ms = loop_now_ms;
                        fsm_mark_pub = tanda_pub_count();
                        fsm_state = TANDA_FSM_MARKED;
                    }
                }
            }
            if (g_tanda_walk && fsm_state == TANDA_FSM_MARKED) {
                uint64_t walk_elapsed_ms = loop_now_ms >= fsm_mark_ms ? (loop_now_ms - fsm_mark_ms) : 0ull;
                int32_t wlx = 0, wly = 0, wrx = 0, wry = 0;
                const char *seg_name = NULL;
                int seg = tanda_walk_sample(g_tanda_walk, walk_elapsed_ms, &wlx, &wly, &wrx, &wry, &seg_name);
                g_hid_lx = wlx;
                g_hid_ly = wly;
                g_hid_rx = wrx;
                g_hid_ry = wry;
                if (seg != walk_last_seg) {
                    walk_last_seg = seg;
                    char walk_msg[160];
                    snprintf(walk_msg, sizeof walk_msg,
                             "WALK_SEG idx=%d name=%s elapsed_ms=%llu lx=%d ly=%d rx=%d ry=%d",
                             seg, seg_name ? seg_name : "-", (unsigned long long)walk_elapsed_ms,
                             (int)wlx, (int)wly, (int)wrx, (int)wry);
                    tanda_log_line(walk_msg);
                }
            } else if (g_tanda_eden_pan && fsm_state == TANDA_FSM_MARKED) {
                uint64_t cur_pub = tanda_pub_count();
                uint64_t pub_delta = cur_pub >= fsm_mark_pub ? (cur_pub - fsm_mark_pub) : 0ull;
                uint64_t eden_elapsed_ms = loop_now_ms >= fsm_mark_ms ? (loop_now_ms - fsm_mark_ms) : 0ull;
                int32_t wlx = 0, wly = 0, wrx = 0, wry = 0;
                uint64_t wbtn = 0;
                const char *seg_name = NULL;
                int seg = tanda_eden_pan_sample(g_tanda_eden_pan, eden_elapsed_ms, &wlx, &wly, &wrx, &wry, &wbtn, &seg_name);
                g_hid_lx = wlx;
                g_hid_ly = wly;
                g_hid_rx = wrx;
                g_hid_ry = wry;
                auto_hid |= wbtn;
                if (seg != walk_last_seg) {
                    walk_last_seg = seg;
                    char walk_msg[200];
                    snprintf(walk_msg, sizeof walk_msg,
                             "WALK_SEG idx=%d name=%s elapsed_ms=%llu lx=%d ly=%d rx=%d ry=%d pub_delta=%llu btn=0x%llx",
                             seg, seg_name ? seg_name : "-", (unsigned long long)eden_elapsed_ms,
                             (int)wlx, (int)wly, (int)wrx, (int)wry,
                             (unsigned long long)pub_delta, (unsigned long long)wbtn);
                    tanda_log_line(walk_msg);
                }
            }
            if (fsm_state == TANDA_FSM_FAILED) { g_hid_buttons = hid; break; }
            uint64_t guest_hid = hid | auto_hid;
#ifdef LIFT_SHEPARD_TRACE
            if (guest_hid != last_hid) {
                struct timespec ts;
                clock_gettime(CLOCK_MONOTONIC, &ts); /* same clock as OrbisPadData's timestamp */
                g_hid_buttons = guest_hid;
                LIFT_DIAG_PRINTF("SHEPARD_HID us=%llu from=0x%llx to=0x%llx\n",
                       (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)ts.tv_nsec / 1000u,
                       (unsigned long long)last_hid, (unsigned long long)guest_hid);
                last_hid = guest_hid;
            } else
#endif
            g_hid_buttons = guest_hid;
        }
        if (g_entry_done && !reported) {
            reported = 1;
            mark("LIFT_ENTRY_DONE_MARK_BEGIN");
            char m[200];
            unsigned hle = __atomic_load_n(&lift_hle_calls, __ATOMIC_RELAXED);
            unsigned switches = __atomic_load_n(&lift_thread_switches, __ATOMIC_RELAXED);
            const char *last_shim = __atomic_load_n(&lift_last_shim, __ATOMIC_RELAXED);
            snprintf(m, sizeof m, "LIFT_ENTRY_DONE rax=0x%llx thread_hle=%u switches=%u thread_last_shim=%s",
                     (unsigned long long)g_entry_rax, hle, switches, last_shim ? last_shim : "-");
            mark(m);
            mark("LIFT_ENTRY_DONE_MARK_END");
        }
        if (g_tanda_test_mode != TANDA_TEST_NONE) {
            uint64_t tramo_ms = __atomic_load_n(&g_tanda_tramo_ms, __ATOMIC_ACQUIRE);
            if (tramo_ms != 0) {
                uint64_t test_now_ms = armTicksToNs(armGetSystemTick()) / 1000000ull;
                if (test_now_ms >= tramo_ms && (test_now_ms - tramo_ms) >= 10000ull) {
                    int mode = g_tanda_test_mode;
                    g_tanda_test_mode = TANDA_TEST_NONE;
                    tanda_log_line(mode == TANDA_TEST_ABORT ? "TANDA_TEST_TRIGGER abort"
                                   : mode == TANDA_TEST_SEGV ? "TANDA_TEST_TRIGGER segv"
                                                             : "TANDA_TEST_TRIGGER hang");
                    if (mode == TANDA_TEST_ABORT) {
                        abort();
                    } else if (mode == TANDA_TEST_SEGV) {
                        *(volatile int *)0 = 1;
                    } else if (mode == TANDA_TEST_HANG) {
                        if (lift_tanda_set_hang_test) lift_tanda_set_hang_test(1);
                        if (lift_tanda_hang_park) lift_tanda_hang_park();
                        if (lift_tanda_stop_requested && lift_tanda_stop_requested() &&
                            !(lift_tanda_is_exit_owner && lift_tanda_is_exit_owner())) {
                            __atomic_store_n(&g_tanda_main_exited, 1, __ATOMIC_RELEASE);
                            svcExitThread();
                        }
                        break;
                    }
                }
            }
        }
        (void)lift_partial_service();
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
        if(lift_partial_stopped()){for(;;){(void)lift_partial_service();svcSleepThread(8000000ll);}}
#endif
        svcSleepThread(8000000ll);
    }
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
    (void)lift_partial_service();lift_partial_park();
#endif
    lift_rumble_shutdown();
#ifdef LIFT_CEILING_SINK
    {
        char result[256]; size_t n=lift_ceiling_format(result,sizeof result);
        for(unsigned run=0;run<10000;run++) {
            char path[80]; snprintf(path,sizeof path,"sdmc:/e2-t4-cpu-ceiling-%04u.txt",run);
            int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);
            if(fd>=0) { FILE *f=fdopen(fd,"w"); if(f) { if(n) fwrite(result,1,n,f); fflush(f); fclose(f); } else close(fd); break; }
            if(errno!=EEXIST) break;
        }
    }
#endif
#ifdef LIFT_GFX
    lift_incident_dump();
    lift_perf_dump();
#endif
    mark("LIFT_EXIT");
    mark("LIFT_TRACE_TAIL_BEGIN");
    lift_trace_tail_flush();
    mark("LIFT_TRACE_TAIL_END");
    if(lift_capture_exit_active()&&!lift_capture_exit_closed()){
        uint64_t begin=armTicksToNs(armGetSystemTick())/1000000ull;
        if(lift_off_bench_finish)lift_off_bench_finish(begin);if(lift_capture_sequence_abort)lift_capture_sequence_abort(begin,"premature_applet_exit");
        /* Bounded wait: never publish RUN_END while a registered writer lives. */
        while(!lift_capture_exit_closed()){
            uint64_t now=armTicksToNs(armGetSystemTick())/1000000ull;
            if(lift_capture_sequence_poll)lift_capture_sequence_poll(now);
            if(now<begin||now-begin>=10000)break;
            svcSleepThread(8000000ll);
        }
    }
    if (__atomic_load_n(&g_stall_wd_started, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_stall_watchdog_cancel, 1, __ATOMIC_RELEASE);
        (void)threadWaitForExit(&g_stall_wd_thread);
        (void)threadClose(&g_stall_wd_thread);
        __atomic_store_n(&g_stall_wd_started, 0, __ATOMIC_RELEASE);
    }
    if (g_tanda_auto) {
        /* 60 s watchdog + cooperative drain/force/envSetNextLoad (T4229,
         * adapted from cpypwn/bloodborne-ounce@5e5806cd (GPLv2) y shadPS4). */
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
        Result wd_tr = fixed_cores_create_watchdog(&g_wd_thread, tanda_watchdog_thread);
#else
        Result wd_tr = threadCreate(&g_wd_thread, tanda_watchdog_thread, NULL, NULL, 16u * 1024u, 0x2C, -2);
#endif
        if (R_SUCCEEDED(wd_tr)) {
            wd_tr = threadStart(&g_wd_thread);
            if (R_SUCCEEDED(wd_tr)) __atomic_store_n(&g_wd_tr, wd_tr, __ATOMIC_RELEASE);
            else (void)threadClose(&g_wd_thread);
        }
    }

    const LiftExitShutdownOps exit_ops = {
        .diag_main_cpu_snapshot = lift_diag_main_cpu_snapshot_cpu,
        .pc_sampler_stop = lift_pc_sampler_stop,
        .sampler_stop = lift_sampler_stop,
        .threads_leave_game = lift_threads_leave_game,
        .wait_main_thread = lift_exit_wait_main_thread,
        .terminal_values = lift_terminal_values,
        .dump_all_threads = lift_pc_sampler_dump_all_threads,
        .dump_vc_and_pgo = lift_exit_dump_vc_and_pgo,
        .tanda_log_alive = lift_exit_tanda_log_alive,
        .audio_cleanup = lift_exit_audio_cleanup,
        .rumble_shutdown = lift_rumble_shutdown,
        .terminal_stop_heartbeat = lift_terminal_stop_heartbeat,
        .trace_capture_shutdown = lift_exit_trace_capture_shutdown,
        .capture_exit_finalize = lift_capture_exit_finalize,
        .vc_bridge_stop = lift_exit_vc_bridge_stop,
        .close_logs_and_session = lift_exit_close_logs_and_session,
        .tanda_finish_exit = lift_exit_tanda_finish,
        .svc_exit_process = lift_exit_svc_process,
    };
    return lift_exit_shutdown(g_tanda_auto, &exit_ops);
}

static int lift_exit_wait_main_thread(void) {
    for (int i = 0; i < 300 && R_SUCCEEDED(g_runtime_tr) && !__atomic_load_n(&g_entry_done, __ATOMIC_ACQUIRE); i++) {
        svcSleepThread(10000000ll);
    }
    if (R_SUCCEEDED(g_runtime_tr)) {
        if (__atomic_load_n(&g_entry_done, __ATOMIC_ACQUIRE)) {
            (void)threadWaitForExit(&g_runtime_thread);
            (void)threadClose(&g_runtime_thread);
            g_runtime_tr = 1;
            return 0;
        }
        return 1;
    }
    return 0;
}

static void lift_exit_dump_vc_and_pgo(void) {
    { extern void lift_vc_emit_draw_pipe_summary(void) __attribute__((weak)); if (lift_vc_emit_draw_pipe_summary) lift_vc_emit_draw_pipe_summary(); }
    { extern void lift_pgo_dump(void) __attribute__((weak)); if (lift_pgo_dump) lift_pgo_dump(); }
}

static void lift_exit_tanda_log_alive(int total_alive, int left_workers, int main_alive) {
    char msg[128];
    snprintf(msg, sizeof msg, "TANDA_EXIT alive_guest_threads=%d workers=%d main=%d -> _exit(0)",
             total_alive, left_workers, main_alive);
    tanda_log_line(msg);
}

static void lift_exit_audio_cleanup(void) {
    if (lift_audio_cleanup) lift_audio_cleanup();
}

static void lift_exit_trace_capture_shutdown(void) {
    if (lift_trace_capture_shutdown) lift_trace_capture_shutdown();
}

static void lift_exit_vc_bridge_stop(void) {
#ifdef LIFT_VIDEOCORE
    if (lift_vc_bridge_stop) lift_vc_bridge_stop();
#endif
}

static void lift_exit_close_logs_and_session(void) {
    { extern void lift_profile_final(void); lift_profile_final(); }
    { extern void lift_vc_emit_draw_pipe_summary(void) __attribute__((weak)); if (lift_vc_emit_draw_pipe_summary) lift_vc_emit_draw_pipe_summary(); }
    { extern void lift_session_end(void); lift_session_end(); }
    lift_log_flush();
    { extern void lift_overlay_shutdown(void) __attribute__((weak)); if (lift_overlay_shutdown) lift_overlay_shutdown(); }
    { extern void lift_log_close(void) __attribute__((weak)); if (lift_log_close) lift_log_close(); }
    { extern void lift_session_close_files(void) __attribute__((weak)); if (lift_session_close_files) lift_session_close_files(); }
}

static void lift_exit_tanda_finish(int join_watchdog) {
    if (g_tanda_return_path[0] && envHasNextLoad()) {
        char next_argv[640];
        snprintf(next_argv, sizeof next_argv, "\"%s\" --next", g_tanda_return_path);
        envSetNextLoad(g_tanda_return_path, next_argv);
    }
    __atomic_store_n(&g_watchdog_cancel, 1, __ATOMIC_RELEASE);
    if (join_watchdog && R_SUCCEEDED(__atomic_load_n(&g_wd_tr, __ATOMIC_ACQUIRE))) {
        (void)threadWaitForExit(&g_wd_thread);
        (void)threadClose(&g_wd_thread);
        __atomic_store_n(&g_wd_tr, 1, __ATOMIC_RELEASE);
    }
    _exit(0);
}

static void lift_exit_svc_process(void) {
#ifdef LIFT_PROFILE_ME2
    lift_me2_svc_exit_process("svcExitProcess:lift_exit_shutdown");
#else
    svcExitProcess();
#endif
}
