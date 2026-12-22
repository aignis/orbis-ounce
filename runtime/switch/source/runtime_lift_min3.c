/* Bisect build #3 of runtime-lift.nro: same link as min2 (stock libnx heap), main only leaves
 * traces of itself on every channel at once and returns a distinct code per failure.
 *
 *  (1) sdmc:/runtime-lift-min3.log   (open first; fsdevMountSdmc only if the open fails: libounce already
 *                                      mounts sdmc: before main, as the probe's userAppInit relies on)
 *  (2) nxlink stdio (TCP 28771) through lift_log_attach_nxlink
 *  (3) sdmc:/switch/runtime-lift-min3.log   (in case the SD root is the problem)
 *  (4) svcOutputDebugString
 *  (5) return code: 0 = a file was written; else 0x10 | 1 root open failed | 2 /switch open failed |
 *      4 nxlink failed | 8 fsdevMountSdmc failed.
 * Also appends to sdmc:/runtime-lift-min3.partial from userAppInit (open+close per mark, like probe_mark). */
#include <switch.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <stdarg.h>

extern int lift_early_mark(const char *tag);
extern int lift_log_attach_nxlink(void);

static volatile int g_appinit;
static char g_notes[1024];
static size_t g_notes_len;

static void note(const char *fmt, ...) {
    char line[200];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    svcOutputDebugString(line, (u64)strlen(line));
    if (g_notes_len + (size_t)n + 1 < sizeof g_notes) { memcpy(g_notes + g_notes_len, line, (size_t)n); g_notes_len += (size_t)n; g_notes[g_notes_len++] = '\n'; }
    printf("%s\n", line);
}

static void early(const char *tag) {
    svcOutputDebugString(tag, (u64)strlen(tag));
    FILE *f = fopen("sdmc:/runtime-lift-min3.partial", "a");
    if (!f) return;
    fprintf(f, "%s\n", tag);
    fflush(f);
    fclose(f);
}

void userAppInit(void) { g_appinit = 1; early("MIN3_APPINIT"); }

static int write_file(const char *path, const char *tag) {
    FILE *f = fopen(path, "wb");
    if (!f) return errno ? errno : -1;
    fprintf(f, "LIFT_MAIN (%s)\nLIFT_APPINIT %s\n%s", tag, g_appinit ? "OK" : "NOT_RUN", g_notes);
    fflush(f);
    fclose(f);
    return 0;
}

int main(void) {
    early("MIN3_MAIN");                                   /* first line of main */
    int ret = 0;
    int nx = lift_log_attach_nxlink();                    /* (2) */
    note("LIFT_MAIN nxlink=%s", nx ? "OK" : "FAIL");
    note("LIFT_HEAP_OVERRIDE addr=%p size=0x%llx", envGetHeapOverrideAddr(), (unsigned long long)envGetHeapOverrideSize());
    void *p = malloc(1u << 20);
    note("LIFT_MALLOC_1MB %s", p ? "OK" : "FAIL");
    int e1 = write_file("sdmc:/runtime-lift-min3.log", "root");          /* (1) */
    Result mrc = 0;
    if (e1) {
        mrc = fsdevMountSdmc();
        note("LIFT_ROOT_OPEN_FAIL errno=%d fsdevMountSdmc=0x%x", e1, (unsigned)mrc);
        e1 = write_file("sdmc:/runtime-lift-min3.log", "root after mount");
        if (e1) note("LIFT_ROOT_OPEN_FAIL2 errno=%d", e1);
    }
    int e2 = write_file("sdmc:/switch/runtime-lift-min3.log", "switch");  /* (3) */
    if (e2) note("LIFT_SWITCH_OPEN_FAIL errno=%d", e2);
    note("LIFT_MIN3_DONE root=%s switch=%s", e1 ? "FAIL" : "OK", e2 ? "FAIL" : "OK");
    fflush(stdout);
    if (e1 && e2) {
        ret = 0x10 | (e1 ? 1 : 0) | (e2 ? 2 : 0) | (nx ? 0 : 4) | (R_FAILED(mrc) ? 8 : 0);
    }
    return ret;
}
