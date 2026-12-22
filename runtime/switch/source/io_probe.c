/* io_probe: on-console check that runtime/vfs/me1_io_switch.c reads a real
 * game asset from the microSD. Evidence is written line by line (with flush)
 * to sdmc:/io.log and mirrored to stdout when nxlinkStdio is available.
 *
 * The target path is read from sdmc:/me1_io_path.txt (one line, no CR); if the
 * file is missing the probe falls back to the default path and marks IO_NOPATH.
 * It then opens the asset with me1_io_open, reports me1_io_stat (size), reads
 * the first 64 KiB and logs the FNV-1a 64-bit hash (IO_HASH) for comparison
 * with the same calculation on the host. Every error has its own mark and none
 * of the paths crashes: IO_SD_FAIL (SD absent), IO_NOPATH (path file absent),
 * IO_OPEN_FAIL/IO_NOTFOUND (asset not found), IO_READ_SHORT (short read).
 */
#include <switch.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "me1_io.h"

#define PATH_FILE "sdmc:/me1_io_path.txt"
#define LOG_FILE "sdmc:/io.log"
#define DEFAULT_FILE "me1/BioGame/CookedOrbis/Coalesced_INT.bin"
#define READ_MAX (64u * 1024u)

#define FNV1A_OFFSET 0xcbf29ce484222325ull
#define FNV1A_PRIME 0x100000001b3ull

static FILE *g_log;
static uint8_t g_buf[READ_MAX];

static void report(const char *format, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, format);
    vsnprintf(line, sizeof line, format, ap);
    va_end(ap);
    printf("%s\n", line);
    if (g_log) {
        fputs(line, g_log);
        fputc('\n', g_log);
        fflush(g_log);
    }
    consoleUpdate(NULL);
}

static uint64_t fnv1a64(const uint8_t *p, size_t n)
{
    uint64_t h = FNV1A_OFFSET;
    while (n--) {
        h ^= (uint8_t)*p++;
        h *= FNV1A_PRIME;
    }
    return h;
}

static const char *relative_path(const char *path)
{
    if (!strncmp(path, "sdmc:/", 6)) return path + 6;
    if (!strncmp(path, "sdmc:", 5)) return path + 5;
    while (*path == '/') ++path;
    return path;
}

/* 0 = PATH_FILE absent, 1 = non-empty first line read (trimmed), -1 = empty. */
static int read_path_file(char *path, size_t cap)
{
    FILE *f = fopen(PATH_FILE, "rb");
    char *p, *end;
    size_t n;
    if (!f) return 0;
    n = fread(path, 1, cap - 1, f);
    fclose(f);
    path[n] = 0;
    end = path + strcspn(path, "\r\n");
    *end = 0;
    while (end > path && (end[-1] == ' ' || end[-1] == '\t')) --end;
    *end = 0;
    p = path;
    while (*p == ' ' || *p == '\t') ++p;
    if (p != path) memmove(path, p, strlen(p) + 1);
    return *path ? 1 : -1;
}

static void wait_exit(PadState *pad)
{
    unsigned i;
    report("pulsa + para salir");
    for (i = 0; i < 60 * 60; ++i) {
        padUpdate(pad);
        if (padGetButtonsDown(pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
        svcSleepThread(1000000000ll / 60);
    }
}

int main(void)
{
    static char path[ME1_IO_PATH_MAX];
    static Me1Io io;
    PadState pad;
    uint64_t size = 0, got = 0, expected = 0, hash;
    int rc, path_rc;
    Result mrc;
    const char *rel;

    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    (void)nxlinkStdio();

    mrc = fsdevMountSdmc();
    if (R_FAILED(mrc)) {
        report("IO_SD_FAIL 0x%08x", (unsigned)mrc);
        wait_exit(&pad);
        consoleExit(NULL);
        return 0;
    }
    g_log = fopen(LOG_FILE, "wb");
    report("IO_SD_OK");

    strcpy(path, DEFAULT_FILE);
    path_rc = read_path_file(path, sizeof path);
    if (path_rc <= 0) {
        strcpy(path, DEFAULT_FILE);
        report("IO_NOPATH %s", path);
    } else {
        report("IO_PATH %s", path);
    }
    rel = relative_path(path);
    if (rel != path) memmove(path, rel, strlen(rel) + 1);

    rc = me1_io_open(&io, path);
    if (rc != ME1_IO_OK) {
        report("IO_OPEN_FAIL %d %s", rc, path);
        if (rc == ME1_IO_NOT_FOUND) report("IO_NOTFOUND %s", path);
        goto done;
    }
    report("IO_OPEN_OK %s", path);

    if (me1_io_stat(&io, &size) != ME1_IO_OK) {
        report("IO_STAT_FAIL");
        me1_io_close(&io);
        goto done;
    }
    report("IO_STAT %llu", (unsigned long long)size);

    rc = me1_io_read(&io, g_buf, READ_MAX, &got);
    if (rc != ME1_IO_OK) {
        report("IO_READ_FAIL %d", rc);
        me1_io_close(&io);
        goto done;
    }
    expected = size < READ_MAX ? size : READ_MAX;
    if (got < expected) {
        report("IO_READ_SHORT %llu %llu",
               (unsigned long long)got, (unsigned long long)expected);
    } else {
        report("IO_READ_OK %llu", (unsigned long long)got);
    }

    hash = fnv1a64(g_buf, (size_t)got);
    report("IO_HASH %016llx", (unsigned long long)hash);
    me1_io_close(&io);
    report("IO_DONE");

done:
    wait_exit(&pad);
    if (g_log) { fclose(g_log); g_log = NULL; }
    consoleExit(NULL);
    return 0;
}
