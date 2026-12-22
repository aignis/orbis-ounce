// SPDX-License-Identifier: GPL-2.0-or-later
// me1_tanda_ctl.nso - kaiHEN resident plugin for autonomous Switch 2 testing.

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <kaihen.h>
#include <kaihen/plugin.h>
#include <switch.h>
#include <switch/services/capssc.h>

u32 __nx_applet_type = AppletType_None;
size_t __nx_heap_size = 0x200000;
void __appInit(void) {}
void __appExit(void) {}

#define CMD_PATH "sdmc:/switch/tanda/plugin_cmd.txt"
#define TMP_PATH "sdmc:/switch/tanda/plugin_out.tmp"
#define OUT_PATH "sdmc:/switch/tanda/plugin_out.txt"
#define POLL_NS  200000000ULL

static atomic_int g_running = 1;
static u8 g_hdls_buf[0x1000] __attribute__((aligned(0x1000)));

static void write_reply(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof(buf)) n = sizeof(buf) - 1;

    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/tanda", 0777);

    FILE* f = fopen(TMP_PATH, "wb");
    if (!f) return;
    fwrite(buf, 1, (size_t)n, f);
    fflush(f);
    fclose(f);

    remove(OUT_PATH);
    rename(TMP_PATH, OUT_PATH);
}

static char* trim_ws(char* s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

typedef struct {
    const char* name;
    u64 bit;
} BtnMap;

static const BtnMap kBtnMap[] = {
    {"A",       HidNpadButton_A},
    {"B",       HidNpadButton_B},
    {"X",       HidNpadButton_X},
    {"Y",       HidNpadButton_Y},
    {"L",       HidNpadButton_L},
    {"R",       HidNpadButton_R},
    {"ZL",      HidNpadButton_ZL},
    {"ZR",      HidNpadButton_ZR},
    {"PLUS",    HidNpadButton_Plus},
    {"MINUS",   HidNpadButton_Minus},
    {"HOME",    HiddbgNpadButton_Home},
    {"CAPTURE", HiddbgNpadButton_Capture},
    {"UP",      HidNpadButton_Up},
    {"DOWN",    HidNpadButton_Down},
    {"LEFT",    HidNpadButton_Left},
    {"RIGHT",   HidNpadButton_Right},
    {"LSTICK",  HidNpadButton_StickL},
    {"RSTICK",  HidNpadButton_StickR},
};

static bool parse_buttons(const char* combo, u64* out_mask) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s", combo);
    u64 mask = 0;
    char* save = NULL;
    for (char* tok = strtok_r(tmp, "+", &save); tok; tok = strtok_r(NULL, "+", &save)) {
        char* t = trim_ws(tok);
        bool found = false;
        for (size_t i = 0; i < sizeof(kBtnMap) / sizeof(kBtnMap[0]); i++) {
            if (strcasecmp(t, kBtnMap[i].name) == 0) {
                mask |= kBtnMap[i].bit;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    *out_mask = mask;
    return mask != 0;
}

static u32 clamp_ms(long v, u32 def_ms) {
    if (v <= 0) return def_ms;
    if (v > 30000) return 30000;
    return (u32)v;
}

static Result hdls_open(HiddbgHdlsSessionId* sid, HiddbgHdlsHandle* h, const char** stage) {
    *stage = "hiddbgInitialize";
    Result rc = hiddbgInitialize();
    if (R_FAILED(rc)) return rc;

    *stage = "hiddbgAttachHdlsWorkBuffer";
    rc = hiddbgAttachHdlsWorkBuffer(sid, g_hdls_buf, sizeof(g_hdls_buf));
    if (R_FAILED(rc)) {
        hiddbgExit();
        return rc;
    }

    HiddbgHdlsDeviceInfo info = {0};
    info.deviceType = HidDeviceType_FullKey3;
    info.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
    info.singleColorBody = 0xFFFFFFFF;
    info.singleColorButtons = 0x000000FF;

    *stage = "hiddbgAttachHdlsVirtualDevice";
    rc = hiddbgAttachHdlsVirtualDevice(h, &info);
    if (R_FAILED(rc)) {
        hiddbgReleaseHdlsWorkBuffer(*sid);
        hiddbgExit();
        return rc;
    }
    return 0;
}

static void hdls_close(HiddbgHdlsSessionId sid, HiddbgHdlsHandle h) {
    hiddbgDetachHdlsVirtualDevice(h);
    hiddbgReleaseHdlsWorkBuffer(sid);
    hiddbgExit();
}

static Result hdls_press(HiddbgHdlsHandle h, u64 mask, u32 hold_ms) {
    HiddbgHdlsState st = {0};
    st.battery_level = 4;
    st.flags = 1;
    st.buttons = mask;

    Result rc = hiddbgSetHdlsState(h, &st);
    if (R_FAILED(rc)) return rc;
    svcSleepThread((u64)hold_ms * 1000000ULL);

    st.buttons = 0;
    rc = hiddbgSetHdlsState(h, &st);
    if (R_FAILED(rc)) return rc;
    svcSleepThread(50000000ULL);
    return 0;
}

static void cmd_ping(void) {
    u64 pid = 0;
    Result rc = svcGetProcessId(&pid, CUR_PROCESS_HANDLE);
    if (R_FAILED(rc)) {
        write_reply("ERR svcGetProcessId 0x%08x\n", rc);
        return;
    }
    write_reply("OK pong pid=%llu\n", (unsigned long long)pid);
}

static void cmd_status(void) {
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) {
        write_reply("ERR pmdmntInitialize 0x%08x\n", rc);
        return;
    }

    u64 pid = 0;
    u64 tid = 0;
    int app = 0;
    int ro_ok = 0;
    Result out_rc = pmdmntGetApplicationProcessId(&pid);

    if (R_SUCCEEDED(out_rc) && pid != 0) {
        app = 1;
        (void)pmdmntGetProgramId(&tid, pid);
        Service ro_srv;
        out_rc = kaihenOpenProcessMemoryService(&ro_srv);
        if (R_SUCCEEDED(out_rc)) {
            Handle h = INVALID_HANDLE;
            out_rc = kaihenGetApplicationProcess(&ro_srv, pid, &h);
            if (R_SUCCEEDED(out_rc)) {
                ro_ok = 1;
                if (h != INVALID_HANDLE) {
                    svcCloseHandle(h);
                }
            }
            serviceClose(&ro_srv);
        }
    }

    pmdmntExit();
    write_reply(
        "OK status app=%d pid=%llu tid=0x%016llx ro=%d rc=0x%08x\n",
        app,
        (unsigned long long)pid,
        (unsigned long long)tid,
        ro_ok,
        out_rc);
}

static void cmd_kill_app(void) {
    Result rc = pmdmntInitialize();
    if (R_FAILED(rc)) {
        write_reply("ERR pmdmntInitialize 0x%08x\n", rc);
        return;
    }
    rc = pmshellInitialize();
    if (R_FAILED(rc)) {
        pmdmntExit();
        write_reply("ERR pmshellInitialize 0x%08x\n", rc);
        return;
    }

    u64 pid = 0;
    rc = pmdmntGetApplicationProcessId(&pid);
    if (R_SUCCEEDED(rc) && pid != 0) {
        rc = pmshellTerminateProcess(pid);
        pmshellExit();
        pmdmntExit();
        if (R_FAILED(rc)) {
            write_reply("ERR pmshellTerminateProcess 0x%08x\n", rc);
        } else {
            write_reply("OK kill_app pid=%llu\n", (unsigned long long)pid);
        }
        return;
    }

    pmshellExit();
    pmdmntExit();
    if (rc == 0x20f) {
        write_reply("OK kill_app none\n");
    } else {
        write_reply("ERR pmdmntGetApplicationProcessId 0x%08x\n", rc);
    }
}

static void cmd_press(char* args) {
    char* save = NULL;
    char* combo = strtok_r(args, " \t", &save);
    char* hold_str = strtok_r(NULL, " \t", &save);
    if (!combo) {
        write_reply("ERR press_syntax\n");
        return;
    }

    u64 mask = 0;
    if (!parse_buttons(combo, &mask)) {
        write_reply("ERR unknown_button %s\n", combo);
        return;
    }
    u32 hold_ms = hold_str ? clamp_ms(strtol(hold_str, NULL, 10), 100) : 100;

    HiddbgHdlsSessionId sid = {0};
    HiddbgHdlsHandle h = {0};
    const char* stage = NULL;
    Result rc = hdls_open(&sid, &h, &stage);
    if (R_FAILED(rc)) {
        write_reply("ERR %s 0x%08x\n", stage, rc);
        return;
    }
    rc = hdls_press(h, mask, hold_ms);
    hdls_close(sid, h);
    if (R_FAILED(rc)) {
        write_reply("ERR hiddbgSetHdlsState 0x%08x\n", rc);
        return;
    }
    write_reply("OK press %s %u\n", combo, hold_ms);
}

static void cmd_seq(char* args) {
    if (!args || !*args) {
        write_reply("ERR seq_empty\n");
        return;
    }

    HiddbgHdlsSessionId sid = {0};
    HiddbgHdlsHandle h = {0};
    const char* stage = NULL;
    Result rc = hdls_open(&sid, &h, &stage);
    if (R_FAILED(rc)) {
        write_reply("ERR %s 0x%08x\n", stage, rc);
        return;
    }

    int steps = 0;
    char* save = NULL;
    for (char* tok = strtok_r(args, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
        char* step = trim_ws(tok);
        if (!*step) continue;

        if (strncasecmp(step, "wait:", 5) == 0) {
            u32 ms = clamp_ms(strtol(step + 5, NULL, 10), 100);
            svcSleepThread((u64)ms * 1000000ULL);
            steps++;
            continue;
        }

        u32 hold_ms = 100;
        char* colon = strchr(step, ':');
        if (colon) {
            *colon = '\0';
            hold_ms = clamp_ms(strtol(colon + 1, NULL, 10), 100);
        }

        u64 mask = 0;
        if (!parse_buttons(step, &mask)) {
            hdls_close(sid, h);
            write_reply("ERR unknown_button %s\n", step);
            return;
        }
        rc = hdls_press(h, mask, hold_ms);
        if (R_FAILED(rc)) {
            hdls_close(sid, h);
            write_reply("ERR hiddbgSetHdlsState 0x%08x\n", rc);
            return;
        }
        steps++;
    }

    hdls_close(sid, h);
    write_reply("OK seq %d\n", steps);
}

static void cmd_shot(void) {
    static u8 jpeg[CAPSSC_JPEG_BUFFER_SIZE] __attribute__((aligned(0x1000)));
    Result rc = capsscInitialize();
    if (R_FAILED(rc)) {
        write_reply("ERR SHOT init rc=0x%08x us=0 bytes=0 res=na\n", rc);
        return;
    }

    u64 bytes = 0;
    const u64 start = armGetSystemTick();
    rc = capsscCaptureJpegScreenShot(&bytes, jpeg, sizeof(jpeg),
                                    ViLayerStack_Default, 100000000ULL);
    const u64 us = armTicksToNs(armGetSystemTick() - start) / 1000;
    capsscExit();
    if (R_FAILED(rc) || !bytes || bytes > sizeof(jpeg)) {
        write_reply("ERR SHOT capture rc=0x%08x us=%lu bytes=%lu res=na\n", rc, us, bytes);
        return;
    }

    char path[96];
    snprintf(path, sizeof(path), "sdmc:/me1/shots/shot-%lu.jpg", start);
    if ((mkdir("sdmc:/me1", 0777) < 0 && errno != EEXIST) ||
        (mkdir("sdmc:/me1/shots", 0777) < 0 && errno != EEXIST)) goto io_error;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) goto io_error;
    ssize_t written = write(fd, jpeg, bytes);
    if (close(fd) < 0 || written != (ssize_t)bytes) {
        remove(path);
        goto io_error;
    }
    write_reply("OK SHOT rc=0x%08x us=%lu bytes=%lu res=na path=%s\n",
                rc, us, bytes, path + 5);
    return;
io_error:
    write_reply("ERR SHOT sd rc=0x%08x us=%lu bytes=%lu res=na\n", rc, us, bytes);
}

static void handle_command(char* line) {
    char* cmd = trim_ws(line);
    if (!*cmd) return;

    if (strcasecmp(cmd, "ping") == 0) {
        cmd_ping();
    } else if (strcasecmp(cmd, "shot") == 0) {
        cmd_shot();
    } else if (strcasecmp(cmd, "status") == 0) {
        cmd_status();
    } else if (strcasecmp(cmd, "kill_app") == 0) {
        cmd_kill_app();
    } else if (strncasecmp(cmd, "press ", 6) == 0) {
        cmd_press(trim_ws(cmd + 6));
    } else if (strncasecmp(cmd, "seq ", 4) == 0) {
        cmd_seq(trim_ws(cmd + 4));
    } else {
        write_reply("ERR unknown_cmd %s\n", cmd);
    }
}

static void poll_thread_fn(void* arg) {
    (void)arg;
    if (R_FAILED(fsInitialize())) return;
    fsdevMountSdmc();

    while (atomic_load(&g_running)) {
        FILE* f = fopen(CMD_PATH, "rb");
        if (f) {
            char buf[512];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            remove(CMD_PATH);
            buf[n] = '\0';
            handle_command(buf);
        }
        svcSleepThread(POLL_NS);
    }

    fsdevUnmountAll();
    fsExit();
}

static Result service_handler(u32 command_id, const void* input, size_t input_size,
                              void* output, size_t* output_size, void* context) {
    (void)input;
    (void)input_size;
    (void)output;
    (void)context;
    *output_size = 0;
    return (command_id == 0) ? 0 : KAIHEN_RESULT_UNKNOWN_COMMAND;
}

int main(void) {
    Handle ready = INVALID_HANDLE;
    Handle ctrl = INVALID_HANDLE;
    Result rc = pluginRuntimeInitializeWithService(&ready, &ctrl);
    if (R_FAILED(rc)) return rc;

    PluginService svc = {0};
    rc = pluginServiceStart(&svc, ctrl, service_handler, NULL);

    Thread poll_thread = {0};
    bool has_poll = R_SUCCEEDED(threadCreate(&poll_thread, poll_thread_fn, NULL, NULL, 0x8000, 0x2C, -2));
    if (has_poll) threadStart(&poll_thread);

    svcSignalEvent(ready);

    if (R_SUCCEEDED(rc)) {
        threadWaitForExit(&svc.control_thread);
    } else {
        while (atomic_load(&g_running)) svcSleepThread(POLL_NS);
    }

    atomic_store(&g_running, 0);
    if (has_poll) {
        threadWaitForExit(&poll_thread);
        threadClose(&poll_thread);
    }
    pluginServiceStop(&svc);
    pluginRuntimeExit();
    return 0;
}
