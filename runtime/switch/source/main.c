#include <switch.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "me1_guest_files.h"

#define PROBE_PATH "sdmc:/probe.ini"
#define DEFAULT_FILE "switch/runtime-io.bin"
#define PROBE_MAX 512
#define PATH_MAX_LOCAL 4096
#define DATA_OFFSET PATH_MAX_LOCAL
#define READ_MAX (64u * 1024u)
#define MEMORY_SIZE (DATA_OFFSET + READ_MAX)

static FILE *g_log;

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

static int read_probe(char *path, size_t capacity)
{
    FILE *probe = fopen(PROBE_PATH, "rb");
    char contents[PROBE_MAX];
    size_t n, i, begin, end;

    if (!probe) return 0;
    n = fread(contents, 1, sizeof contents - 1, probe);
    fclose(probe);
    contents[n] = 0;
    for (i = 0; i < n;) {
        begin = i;
        while (i < n && contents[i] != '\n') ++i;
        end = i;
        if (end > begin && contents[end - 1] == '\r') --end;
        if (end - begin >= 5 && !memcmp(contents + begin, "file=", 5)) {
            begin += 5;
            while (begin < end && (contents[begin] == ' ' || contents[begin] == '\t')) ++begin;
            while (end > begin && (contents[end - 1] == ' ' || contents[end - 1] == '\t')) --end;
            if (end == begin || end - begin >= capacity) return -1;
            memcpy(path, contents + begin, end - begin);
            path[end - begin] = 0;
            return 1;
        }
        if (i < n) ++i;
    }
    return -1;
}

static const char *relative_path(const char *path)
{
    if (!strncmp(path, "sdmc:/", 6)) return path + 6;
    if (!strncmp(path, "sdmc:", 5)) return path + 5;
    while (*path == '/') ++path;
    return path;
}

static int file_size(FILE *stream, uint64_t *size)
{
    long end;
    if (fseek(stream, 0, SEEK_END)) return -1;
    end = ftell(stream);
    if (end < 0 || fseek(stream, 0, SEEK_SET)) return -1;
    *size = (uint64_t)(unsigned long)end;
    return 0;
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static uint8_t memory[MEMORY_SIZE];
    static char selected[PATH_MAX_LOCAL];
    static char key[PATH_MAX_LOCAL];
    static Me1VfsEntry entry;
    static Me1Vfs vfs;
    static Me1GuestFiles files;
    FILE *direct = NULL;
    const char *relative;
    uint64_t handle = 0, size = 0, got = 0;
    uint64_t started, elapsed_ns;
    int probe_rc, rc;
    unsigned i;
    PadState pad;

    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    (void)nxlinkStdio();

    g_log = fopen("sdmc:/rtio.log", "wb");
    report("runtime-io: start");
    if (R_FAILED(fsdevMountSdmc())) {
        report("ERROR: fsdevMountSdmc failed");
        goto wait_exit;
    }
    report("runtime-io: sdmc mounted");

    strcpy(selected, DEFAULT_FILE);
    probe_rc = read_probe(selected, sizeof selected);
    if (probe_rc < 0) {
        report("ERROR: probe.ini has no valid file=<ruta>");
        goto wait_exit;
    }
    if (probe_rc > 0) report("runtime-io: probe.ini file=%s", selected);
    else report("runtime-io: default file=%s", selected);

    relative = relative_path(selected);
    if (!relative[0] || strlen(relative) >= sizeof selected || me1_vfs_normalize(relative, key, sizeof key)) {
        report("ERROR: invalid path: %s", selected);
        goto wait_exit;
    }
    {
        char full_path[PATH_MAX_LOCAL + 7];
        snprintf(full_path, sizeof full_path, "sdmc:/%s", relative);
        direct = fopen(full_path, "rb");
    }
    if (!direct || file_size(direct, &size)) {
        report("ERROR: cannot open %s", selected);
        if (direct) fclose(direct);
        goto wait_exit;
    }
    fclose(direct);
    entry.key = key;
    entry.path = relative;
    entry.size = size;
    rc = me1_vfs_init(&vfs, "sdmc:", &entry, 1);
    if (rc || me1_guest_files_init(&files, &vfs, memory, sizeof memory)) {
        report("ERROR: VFS init failed (%d)", rc);
        goto wait_exit;
    }
    memcpy(memory, relative, strlen(relative) + 1);
    rc = me1_guest_file_open(&files, 0, &handle);
    if (rc) {
        report("ERROR: guest open failed (%d)", rc);
        goto wait_exit;
    }
    started = svcGetSystemTick();
    rc = me1_guest_file_read(&files, handle, DATA_OFFSET, READ_MAX, &got);
    elapsed_ns = (svcGetSystemTick() - started) * 1000000000ull / armGetSystemTickFreq();
    if (rc) report("ERROR: guest read failed (%d), got=%llu", rc, (unsigned long long)got);
    else {
        char hex[READ_MAX > 16 ? 49 : 1];
        for (i = 0; i < 16; ++i) sprintf(hex + i * 3, "%02x%s", memory[DATA_OFFSET + i], i == 15 ? "" : " ");
        report("runtime-io: size=%llu bytes read=%llu bytes time=%llu ms", (unsigned long long)size,
               (unsigned long long)got, (unsigned long long)(elapsed_ns / 1000000ull));
        report("runtime-io: first16=%s", hex);
    }
    me1_guest_file_close(&files, handle);

wait_exit:
    report("pulsa + para salir");
    for (i = 0; i < 60 * 60; ++i) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
        svcSleepThread(1000000000ll / 60);
    }
    if (g_log) { fclose(g_log); g_log = NULL; }
    consoleExit(NULL);
    return 0;
}
