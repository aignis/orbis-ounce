// Hito #3: esqueleto del runtime nativo sobre la plataforma Switch 2.
// La implementación Vulkan se reutiliza desde present.c; el corpus liftado
// queda fuera de este NRO hasta cerrar su enlace como PIE/RELR.
#include <switch.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define RUNTIME_EMBEDDED 1
#include "present.c"

static bool g_console_ready;

static void runtime_mark(const char *mark)
{
    if (g_log) {
        fprintf(g_log, "%s\n", mark);
        fflush(g_log);
        fsync(fileno(g_log));
    }
    if (g_console_ready) {
        printf("%s\n", mark);
        consoleUpdate(NULL);
    }
}

void userAppInit(void)
{
    runtime_mark("APPINIT_OK");
}

static uint32_t runtime_native_init(uint32_t seed)
{
    static const uint32_t hle_seed = 0x4d453100u;
    return (seed ^ hle_seed) + 1u;
}

static int runtime_dispatch_native(void)
{
    typedef uint32_t (*NativeEntry)(uint32_t);
    static const NativeEntry entries[] = {runtime_native_init};
    uint32_t value = entries[0](0x1234u);
    runtime_mark("RUNTIME_NATIVE_OK");
    char line[64];
    snprintf(line, sizeof(line), "RUNTIME_DISPATCH value=%u", (unsigned)value);
    runtime_mark(line);
    return value != 0;
}

int main(void)
{
    PadState pad;
    Renderer renderer = {0};
    uint32_t frame;

    runtime_mark("MAIN");
    smInitialize();
    runtime_mark("RUNTIME_SM_OK");
    Result nx_rc = nxlinkStdio();
    if (R_FAILED(nx_rc)) {
        runtime_mark("RUNTIME_NXLINK_FAIL");
    }
    else
        runtime_mark("RUNTIME_NXLINK_OK");
    consoleInit(NULL);
    g_console_ready = true;
    runtime_mark("RUNTIME_CONSOLE_OK");
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad);
    runtime_mark("RUNTIME_PAD_OK");
    Result fs_rc = fsdevMountSdmc();
    if (R_FAILED(fs_rc)) {
        runtime_mark("RUNTIME_FS_FAIL");
    } else {
        open_log("sdmc:/runtime.log");
        runtime_mark("RUNTIME_FS_OK");
    }

    if (!runtime_dispatch_native()) {
        runtime_mark("RUNTIME_NATIVE_FAIL");
        return 1;
    }
    runtime_mark("RUNTIME_NATIVE_DONE");

    create_instance(&renderer);
    runtime_mark("RUNTIME_VK_INSTANCE_OK");
    create_device(&renderer);
    runtime_mark("RUNTIME_VK_DEVICE_OK");
    create_swapchain(&renderer);
    runtime_mark("RUNTIME_VK_SWAPCHAIN_OK");
    create_frame_objects(&renderer);
    runtime_mark("RUNTIME_READY");

    for (frame = 0; frame < FRAME_LIMIT && appletMainLoop(); ++frame) {
        padUpdate(&pad);
        draw_frame(&renderer, frame);
        if (frame == 0)
            runtime_mark("RUNTIME_FRAME_OK");
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
            break;
        svcSleepThread(16666666ULL);
    }
    destroy(&renderer);
    runtime_mark("RUNTIME_DONE");
    if (g_log) {
        fclose(g_log);
        g_log = NULL;
    }
    fsdevUnmountDevice("sdmc");
    consoleExit(NULL);
    return 0;
}
