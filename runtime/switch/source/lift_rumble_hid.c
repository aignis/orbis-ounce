#include "lift_rumble.h"
#include <switch.h>

static unsigned long long seen_epoch;
static HidVibrationDeviceHandle handles[2];
static uint32_t types[2];
static bool mounted[2], sent_valid[2], stop_pending[2];
static unsigned sent[2];
static uint32_t target_id, target_style;
static int count;
static bool have_target, initialized;

static Result send_motor(int i, unsigned payload) {
    /* Same default frequencies/zero stop as libnx examples/switch/hid/vibration;
     * handles initialized as in probe/nro/source/blocks.c, but use device info
     * and mounted state rather than assuming every pad has two LRA motors. */
    if (types[i] == HidVibrationDeviceType_GcErm)
        return hidSendVibrationGcErmCommand(handles[i], payload ?
                HidVibrationGcErmCommand_Start : HidVibrationGcErmCommand_StopHard);
    HidVibrationValue value = {
        .amp_low = (float)((payload >> 8) & 255) / 255.0f,
        .freq_low = 160.0f,
        .amp_high = (float)(payload & 255) / 255.0f,
        .freq_high = 320.0f,
    };
    return hidSendVibrationValue(handles[i], &value);
}

static bool supported(uint32_t type) {
    return type == HidVibrationDeviceType_LinearResonantActuator ||
           type == HidVibrationDeviceType_GcErm;
}

static void stop_devices(void) {
    for (int i = 0; i < count; ++i) {
        if (supported(types[i])) {
            Result rc = send_motor(i, 0);
            sent_valid[i] = R_SUCCEEDED(rc);
            stop_pending[i] = R_FAILED(rc);
            sent[i] = 0;
        }
    }
}

static uint32_t select_style(uint32_t styles) {
    static const uint32_t choices[] = {
        HidNpadStyleTag_NpadHandheld, HidNpadStyleTag_NpadFullKey,
        HidNpadStyleTag_NpadJoyDual, HidNpadStyleTag_NpadJoyLeft,
        HidNpadStyleTag_NpadJoyRight, HidNpadStyleTag_NpadGc,
    };
    for (unsigned i = 0; i < sizeof choices / sizeof choices[0]; ++i)
        if (styles & choices[i]) return choices[i];
    return 0;
}

void lift_rumble_shutdown(void) {
    lift_rumble_stop();
    stop_devices();
    count = 0;
    have_target = initialized = false;
}

void lift_rumble_tick(uint32_t id, uint32_t styles, bool connected) {
    uint32_t style = connected ? select_style(styles) : 0;
    if (!style) {
        if (have_target) lift_rumble_shutdown();
        else lift_rumble_stop(); /* discard commands while disconnected */
        return;
    }
    if (!have_target || id != target_id || style != target_style) {
        lift_rumble_shutdown();
        target_id = id;
        target_style = style;
        have_target = true;
    }
    if (!initialized) {
        count = (style == HidNpadStyleTag_NpadFullKey ||
                 style == HidNpadStyleTag_NpadHandheld ||
                 style == HidNpadStyleTag_NpadJoyDual) ? 2 : 1;
        for (int i = 0; i < count; ++i) {
            types[i] = 0;
            mounted[i] = sent_valid[i] = stop_pending[i] = false;
        }
        if (R_FAILED(hidInitializeVibrationDevices(handles, count, id, style))) {
            count = 0;
            return;
        }
        initialized = true;
    }

    bool mount_changed = false;
    for (int i = 0; i < count; ++i) {
        HidVibrationDeviceInfo info = {0};
        bool active = false;
        if (R_SUCCEEDED(hidGetVibrationDeviceInfo(handles[i], &info)) && supported(info.type)) {
            if (R_FAILED(hidIsVibrationDeviceMounted(handles[i], &active))) active = false;
        }
        if (mounted[i] != active || types[i] != info.type) {
            /* Stop using the previous type before replacing it (including an
             * info error), so ERM never receives an LRA command. */
            if (supported(types[i])) (void)send_motor(i, 0);
            mount_changed = true;
            sent_valid[i] = false;
        }
        types[i] = info.type;
        mounted[i] = active;
    }
    if (mount_changed) {
        lift_rumble_stop();
        stop_devices();
    }
    unsigned long long state = lift_rumble_snapshot();
    unsigned long long epoch = state >> 16;
    if (epoch != seen_epoch) {
        stop_devices();
        seen_epoch = epoch;
    }
    unsigned payload = state & 0xffff;
    for (int i = 0; i < count; ++i) {
        if (!mounted[i] || !supported(types[i])) continue;
        /* A failed close/transition zero must be retried before a later
         * nonzero command, otherwise a send failure could erase the barrier. */
        if (stop_pending[i]) {
            Result rc = send_motor(i, 0);
            if (R_FAILED(rc)) continue;
            stop_pending[i] = false;
            sent_valid[i] = true;
            sent[i] = 0;
        }
        if (sent_valid[i] && sent[i] == payload) continue;
        Result rc = send_motor(i, payload);
        sent_valid[i] = R_SUCCEEDED(rc);
        if (sent_valid[i]) sent[i] = payload;
    }
}
