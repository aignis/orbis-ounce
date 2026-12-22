// SPDX-License-Identifier: MIT
// Independent libnx input probe; deliberately does not initialize Vulkan.
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include <switch.h>

static FILE *g_log;

static void log_bytes(const char *text, size_t length)
{
    if (!g_log)
        return;
    (void)fwrite(text, 1, length, g_log);
    (void)fflush(g_log);
    (void)fsync(fileno(g_log));
}

static void put_bytes(const char *text, size_t length)
{
    const char *start = text;
    while (length != 0) {
        ssize_t written = write(1, text, length);
        if (written <= 0)
            break;
        text += written;
        length -= (size_t)written;
    }
    log_bytes(start, (size_t)(text - start));
}

static void put_text(const char *text)
{
    size_t length = __builtin_strlen(text);
    put_bytes(text, length);
}

static void put_hex32(uint32_t value)
{
    static const char digits[] = "0123456789abcdef";
    char text[8];
    for (unsigned i = 0; i < 8; ++i)
        text[i] = digits[(value >> (28 - 4 * i)) & 0xf];
    put_bytes(text, sizeof(text));
}

static void put_i32(int32_t value)
{
    char text[12];
    unsigned n = 0;
    uint32_t magnitude;
    if (value < 0) {
        put_text("-");
        magnitude = (uint32_t)(-(value + 1)) + 1;
    } else {
        magnitude = (uint32_t)value;
    }
    do {
        text[n++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    while (n != 0)
        put_bytes(&text[--n], 1);
}

static int fail(Result result)
{
    put_text("PAD_FAIL 0x");
    put_hex32((uint32_t)result);
    put_text("\n");
    return 1;
}

static void report_button(u64 down)
{
    static const struct {
        u64 mask;
        const char *name;
    } buttons[] = {
        {HidNpadButton_A, "A"},
        {HidNpadButton_B, "B"},
        {HidNpadButton_X, "X"},
        {HidNpadButton_Y, "Y"},
        {HidNpadButton_L, "L"},
        {HidNpadButton_R, "R"},
        {HidNpadButton_StickL, "L3"},
        {HidNpadButton_StickR, "R3"},
        {HidNpadButton_Plus, "PLUS"},
        {HidNpadButton_Minus, "MINUS"},
        {HidNpadButton_Up, "UP"},
        {HidNpadButton_Down, "DOWN"},
        {HidNpadButton_Left, "LEFT"},
        {HidNpadButton_Right, "RIGHT"},
    };
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i) {
        if (down & buttons[i].mask) {
            put_text("PAD_BTN ");
            put_text(buttons[i].name);
            put_text("\n");
        }
    }
}

int main(void)
{
    Result rc = nxlinkStdio();
    if (R_FAILED(rc)) {
        put_text("PAD_NXLINK_FAIL\n");
        (void)fail(rc);
    }

    rc = fsdevMountSdmc();
    if (R_FAILED(rc)) {
        put_text("PAD_FS_FAIL\n");
    } else {
        g_log = fopen("sdmc:/pad.log", "a");
        if (!g_log)
            put_text("PAD_LOG_FAIL\n");
    }

    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);

    bool reported_no_input = false;
    for (unsigned frame = 0; frame < 600 && appletMainLoop(); ++frame) {
        padUpdate(&pad);
        if (frame == 0) {
            put_text("PAD_INIT_OK style=0x");
            put_hex32(padGetStyleSet(&pad));
            put_text(" active=0x");
            put_hex32(pad.active_id_mask);
            put_text(" handheld=");
            put_i32(pad.active_handheld ? 1 : 0);
            put_text("\n");
            for (unsigned id = 0; id < 8; ++id) {
                u32 style = hidGetNpadStyleSet((HidNpadIdType)id);
                if (style != 0) {
                    put_text("PAD_STYLE id=");
                    put_i32((int32_t)id);
                    put_text(" style=0x");
                    put_hex32(style);
                    put_text("\n");
                }
            }
            {
                u32 style = hidGetNpadStyleSet(HidNpadIdType_Handheld);
                if (style != 0) {
                    put_text("PAD_STYLE id=handheld style=0x");
                    put_hex32(style);
                    put_text("\n");
                }
            }
        }
        if (!padIsConnected(&pad) && frame >= 180) {
            if (!reported_no_input) {
                put_text("PAD_NO_INPUT\n");
                reported_no_input = true;
            }
        } else {
            report_button(padGetButtonsDown(&pad));
        }
        if (frame % 30 == 0) {
            HidAnalogStickState left = padGetStickPos(&pad, 0);
            HidAnalogStickState right = padGetStickPos(&pad, 1);
            put_text("PAD_STICKS lx=");
            put_i32(left.x);
            put_text(" ly=");
            put_i32(left.y);
            put_text(" rx=");
            put_i32(right.x);
            put_text(" ry=");
            put_i32(right.y);
            put_text("\n");
        }
        svcSleepThread(16666666ULL);
    }
    put_text("PAD_DONE\n");
    return 0;
}
