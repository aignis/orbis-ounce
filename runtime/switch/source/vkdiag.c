// SPDX-License-Identifier: MIT
// Diagnostic entry point layered on the MIT vulkan-clear adaptation in
// present.c.  Keep the Vulkan implementation in one translation unit.
#define VKDIAG 1
#include "present.c"

int main(void)
{
    smInitialize();
    Result nx_rc = nxlinkStdio();
    Result fs_rc = fsdevMountSdmc();
    if (R_SUCCEEDED(fs_rc))
        open_log("sdmc:/vkdiag.log");
    if (R_FAILED(fs_rc))
        put_text("VKDIAG_FS_FAIL\n", sizeof("VKDIAG_FS_FAIL\n") - 1);
    if (R_FAILED(nx_rc))
        put_text("VKDIAG_NXLINK_FAIL\n", sizeof("VKDIAG_NXLINK_FAIL\n") - 1);

    Renderer renderer = {0};
    create_instance(&renderer);
    create_device(&renderer);
    create_swapchain(&renderer);
    create_frame_objects(&renderer);
    for (uint32_t frame = 0; frame < 3; ++frame) {
        if (!appletMainLoop())
            fail("loop", VK_ERROR_INITIALIZATION_FAILED);
        draw_frame(&renderer, frame);
    }
    destroy(&renderer);
    diag_mark("VK_DONE");
    if (g_log) {
        fclose(g_log);
        g_log = NULL;
    }
    fsdevUnmountDevice("sdmc");
    return 0;
}
