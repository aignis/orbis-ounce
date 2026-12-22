#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Orbis scePadSetVibration payload: large byte first, then small byte (shadPS4 pad.h).
 * HLE must validate the handle and guest range before copying these two bytes. */
typedef struct LiftRumbleParams {
    uint8_t large_motor;
    uint8_t small_motor;
} LiftRumbleParams;

/* Producers (guest/HLE): publish both motors together; never call HID here.
 * LRA: large/255 -> low amplitude, 160 Hz; small/255 -> high, 320 Hz.
 * GC ERM: binary Start if either motor is nonzero, otherwise StopHard. */
void lift_rumble_set(LiftRumbleParams params);
/* Close/reset: publish zero and a stop barrier, even if followed by set(). */
void lift_rumble_stop(void);

/* HID consumer snapshot: paired payload in low 16 bits, stop epoch above. */
uint64_t lift_rumble_snapshot(void);

/* HID thread only, after padUpdate: pass the active input source's id, a
 * style from hidGetNpadStyleSet(id), and its connection state. Never pass an
 * aggregate style from multiple pads. Changing destination/disconnecting
 * drops queued amplitudes; a new set() is required after reconnection.
 * Init, device-info, mount and send errors are nonfatal and retried. */
void lift_rumble_tick(uint32_t npad_id, uint32_t style_set, bool connected);
/* HID thread only, before hidExit. Stops every initialized supported actuator. */
void lift_rumble_shutdown(void);
#ifdef __cplusplus
}
#endif
