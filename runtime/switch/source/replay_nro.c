/* replay.nro: repeats the captured GNM frame (sdmc:/me1/frame.me1cap) with Vulkan on the console screen.
 * Entry only: the renderer is renderer/replay/me1_replay.cpp (built with __SWITCH__), the GCN->SPIR-V
 * recompiler is libgcn_recompiler.a (Makefile.gcnlib).  Same logging as runtime-lift: every mark goes
 * instantly to sdmc:/replay.partial (+ svcOutputDebugString), the log to sdmc:/replay.log and nxlink
 * (TCP 28771), crashes are reported by crash_report.c.  No consoleInit (decision #13). */
#include <switch.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern int me1_replay_main(int argc, char **argv);
extern void lift_log_early(const char *s);
extern int lift_early_mark(const char *tag);
extern void lift_log_open_sd(const char *path);
extern int lift_log_attach_nxlink(void);
extern void lift_log_flush(void);

/* symbols lift_nro_io.c expects from the runtime-lift build (unused here) */
_Thread_local unsigned lift_hle_calls;
unsigned lift_thread_switches;
_Thread_local const char *lift_last_shim;
int me1_current_slot(void) { return -1; }

static PadState g_pad;
static int g_pad_ok;

int replay_plus_pressed(void) {
    if (!g_pad_ok) return 0;
    padUpdate(&g_pad);
    return (padGetButtonsDown(&g_pad) & HidNpadButton_Plus) != 0;
}

static void mark(const char *s) {
    lift_early_mark(s);
    printf("%s\n", s);
    fflush(stdout);
    lift_log_flush();
}

void userAppInit(void) { lift_log_early("REPLAY_APPINIT_OK"); }

int main(void) {
    lift_early_mark("REPLAY_MAIN");
    lift_log_early("REPLAY_MAIN");
    lift_log_open_sd("sdmc:/replay.log");
    int nx = lift_log_attach_nxlink();
    mark(nx ? "REPLAY_NXLINK_OK (stdio -> PC, TCP 28771)" : "REPLAY_NXLINK_FAIL (SD log only)");
    mark("REPLAY_NO_CONSOLEINIT");
    mark("OVERLAY TEST: Vulkan bitmap ASCII 0123456789");
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&g_pad);
    g_pad_ok = 1;
    mark("REPLAY_PAD_OK");
    char *argv[] = { "replay", "sdmc:/me1/frame.me1cap", NULL };
    mark("REPLAY_BEGIN sdmc:/me1/frame.me1cap");
    int rc = me1_replay_main(2, argv);
    char m[96];
    snprintf(m, sizeof m, "REPLAY_END rc=%d", rc);
    mark(m);
    mark("REPLAY_EXIT");
    lift_log_flush();
    return rc;
}
