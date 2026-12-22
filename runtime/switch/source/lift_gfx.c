/* SPDX-License-Identifier: MIT
 *
 * GFX variant glue (runtime-lift-*-gfx.nro, Makefile.runtime-lift-gfx, GFX=1): the lifted runtime already has its
 * own pad handling, so this only gives the replay renderer (renderer/replay/me1_replay.cpp, __SWITCH__ + LIFT_GFX)
 * the "+ pressed" query its presentation loop polls. The render-job sink is installed from runtime_lift.c with
 * lift_gfx_install() once the guest arena exists.
 */
#include <switch.h>
#include <errno.h>
#include <stddef.h>
#include <sys/types.h>
#include "lift_hle_io.h"

static PadState g_gfx_pad;
static int g_gfx_pad_ok;
static int g_overlay_on;

int replay_plus_pressed(void) {
    if (!g_gfx_pad_ok) {
        padInitializeAny(&g_gfx_pad);
        g_gfx_pad_ok = 1;
    }
    padUpdate(&g_gfx_pad);
    if (padGetButtonsDown(&g_gfx_pad) & HidNpadButton_Minus) g_overlay_on ^= 1;
    return me1_lift_exit_requested();
}
/* The log overlay is off by default (a one-row status line only); Minus toggles it. Latched in replay_plus_pressed(), which
 * every present loop frame and every render job already polls. */
int replay_overlay_visible(void) { return g_overlay_on; }

/* Link stubs. The corpus link needs -Wl,--no-gc-sections, so unlike replay.nro (which gc-sections) the Rust half of
 * libouncevk (std::fs/process/random, the NIR "compiler_rs" externs) is no longer dropped as dead code and its
 * references to libc/NIR symbols that newlib or the library itself never define stay unresolved. None of it is
 * reachable at run time (the shader compiler lives in the OS driver). Weak, so a real definition wins; the NIR
 * ones trap if they are ever called. */
#define GFX_WEAK __attribute__((weak))
GFX_WEAK ssize_t pread(int fd, void *buf, size_t n, off_t off) { (void)fd; (void)buf; (void)n; (void)off; errno = ENOSYS; return -1; }
GFX_WEAK ssize_t pwrite(int fd, const void *buf, size_t n, off_t off) { (void)fd; (void)buf; (void)n; (void)off; errno = ENOSYS; return -1; }
GFX_WEAK int mkfifo(const char *p, mode_t m) { (void)p; (void)m; errno = ENOSYS; return -1; }
GFX_WEAK int chown(const char *p, uid_t u, gid_t g) { (void)p; (void)u; (void)g; errno = ENOSYS; return -1; }
GFX_WEAK int lchown(const char *p, uid_t u, gid_t g) { (void)p; (void)u; (void)g; errno = ENOSYS; return -1; }
GFX_WEAK int fchown(int fd, uid_t u, gid_t g) { (void)fd; (void)u; (void)g; errno = ENOSYS; return -1; }
GFX_WEAK int chroot(const char *p) { (void)p; errno = ENOSYS; return -1; }
GFX_WEAK ssize_t getrandom(void *buf, size_t n, unsigned flags) { (void)buf; (void)n; (void)flags; errno = ENOSYS; return -1; }
GFX_WEAK pid_t getppid(void) { return 1; }
GFX_WEAK int pipe(int fds[2]) { (void)fds; errno = ENOSYS; return -1; }
#define GFX_TRAP(name) GFX_WEAK void name(void) { __builtin_trap(); }
GFX_TRAP(_mesa_half_to_float_compiler_rs_extern)
GFX_TRAP(_mesa_float_to_float16_rtne_compiler_rs_extern)
GFX_TRAP(_mesa_double_to_float16_rtne_compiler_rs_extern)
GFX_TRAP(nir_start_block_compiler_rs_extern)
GFX_TRAP(nir_shader_get_entrypoint_compiler_rs_extern)
GFX_TRAP(nir_impl_last_block_compiler_rs_extern)
