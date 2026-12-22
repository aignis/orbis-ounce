/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Input / audio-out / user-service HLE as silent state machines.
 *
 * Semantics (OrbisPadData layout, button bits, error codes, controller information, the
 * AudioOut port life cycle) follow shadPS4 (https://github.com/shadps4-emu/shadPS4,
 * GPL-2.0-or-later): src/core/libraries/pad/pad.h, pad.cpp, audio/audioout.cpp and
 * system/userservice.cpp.  They were transcribed from that project's public API from
 * memory, not diffed line by line: treat the constants as "to be re-verified" against the
 * checked-out sources.  The Switch side (HidNpad -> Orbis buttons) is ours.
 *
 * Nothing here blocks, sleeps or touches a device.  It is a pure function of (guest memory,
 * call arguments, a pad sampler), so it runs under qemu-aarch64-static without the guest.
 * Hooked into the host bench by runtime/host/host_io_patch.sed (IO_HLE=1); runtime/bare is
 * not edited.
 */
#ifndef ME1_LIFT_HLE_IO_H
#define ME1_LIFT_HLE_IO_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- errors (shadPS4 / PS4 SDK values) ---- */
#define ME1_PAD_ERROR_INVALID_ARG        0x80920001u
#define ME1_PAD_ERROR_INVALID_PORT       0x80920002u
#define ME1_PAD_ERROR_INVALID_HANDLE     0x80920003u
#define ME1_PAD_ERROR_ALREADY_OPENED     0x80920004u
#define ME1_PAD_ERROR_NOT_INITIALIZED    0x80920005u
#define ME1_PAD_ERROR_DEVICE_NOT_CONNECTED 0x80920007u

#define ME1_AUDIO_ERROR_NOT_OPENED       0x80260001u
#define ME1_AUDIO_ERROR_INVALID_PORT     0x80260003u
#define ME1_AUDIO_ERROR_INVALID_POINTER  0x80260004u
#define ME1_AUDIO_ERROR_PORT_FULL        0x80260005u
#define ME1_AUDIO_ERROR_INVALID_SIZE     0x80260006u
#define ME1_AUDIO_ERROR_INVALID_FORMAT   0x80260007u
#define ME1_AUDIO_ERROR_INVALID_SAMPLE_FREQ 0x80260008u
#define ME1_AUDIO_ERROR_INVALID_PORT_TYPE 0x8026000au
#define ME1_AUDIO_ERROR_NOT_INIT         0x8026000fu

#define ME1_USER_ERROR_NOT_INITIALIZED   0x80960002u
#define ME1_USER_ERROR_ALREADY_INITIALIZED 0x80960003u
#define ME1_USER_ERROR_INVALID_ARGUMENT  0x80960005u
#define ME1_USER_ERROR_NO_EVENT          0x80960007u

/* ---- Orbis pad buttons (ScePadButtonDataOffset) ---- */
#define ME1_PAD_L3       0x00000002u
#define ME1_PAD_R3       0x00000004u
#define ME1_PAD_OPTIONS  0x00000008u
#define ME1_PAD_UP       0x00000010u
#define ME1_PAD_RIGHT    0x00000020u
#define ME1_PAD_DOWN     0x00000040u
#define ME1_PAD_LEFT     0x00000080u
#define ME1_PAD_L2       0x00000100u
#define ME1_PAD_R2       0x00000200u
#define ME1_PAD_L1       0x00000400u
#define ME1_PAD_R1       0x00000800u
#define ME1_PAD_TRIANGLE 0x00001000u
#define ME1_PAD_CIRCLE   0x00002000u
#define ME1_PAD_CROSS    0x00004000u
#define ME1_PAD_SQUARE   0x00008000u
#define ME1_PAD_TOUCH_PAD 0x00100000u

/* ---- libnx HidNpadButton bits (same values as <switch/services/hid.h>) ---- */
#define ME1_HID_A       (1ull << 0)
#define ME1_HID_B       (1ull << 1)
#define ME1_HID_X       (1ull << 2)
#define ME1_HID_Y       (1ull << 3)
#define ME1_HID_STICK_L (1ull << 4)
#define ME1_HID_STICK_R (1ull << 5)
#define ME1_HID_L       (1ull << 6)
#define ME1_HID_R       (1ull << 7)
#define ME1_HID_ZL      (1ull << 8)
#define ME1_HID_ZR      (1ull << 9)
#define ME1_HID_PLUS    (1ull << 10)
#define ME1_HID_MINUS   (1ull << 11)
#define ME1_HID_LEFT    (1ull << 12)
#define ME1_HID_UP      (1ull << 13)
#define ME1_HID_RIGHT   (1ull << 14)
#define ME1_HID_DOWN    (1ull << 15)

/* One neutral-by-default controller sample (Orbis units). */
typedef struct {
    uint32_t buttons;               /* ME1_PAD_* */
    uint8_t lx, ly, rx, ry;         /* 0x80 = centre; y grows downwards like the DualShock */
    uint8_t l2, r2;                 /* analog triggers */
    float orientation[4];           /* x y z w */
    float acceleration[3];
    float angular_velocity[3];
    uint8_t touch_num;
    struct { uint16_t x, y; uint8_t id; } touch[2];
    uint8_t connected;
} Me1PadSample;

/* Fills `out`; returns non-zero when a controller is present. */
typedef int (*Me1PadSampler)(Me1PadSample *out);

void me1_pad_neutral(Me1PadSample *s);
/* HidNpad -> Orbis. Sticks are libnx s16 (-32767..32767, y up). */
uint32_t me1_pad_buttons_from_hid(uint64_t hid_buttons);
void me1_pad_sample_from_hid(Me1PadSample *s, uint64_t hid_buttons, int32_t lx, int32_t ly,
                             int32_t rx, int32_t ry);

void me1_io_set_pad_sampler(Me1PadSampler f);   /* default: the bare mailbox (me1_pad_get_buttons) */
void me1_io_set_time_us(uint64_t (*f)(void));   /* default: CLOCK_MONOTONIC */
/* strict = return the SDK error codes for calls before Init / bad formats / bad pointers.
 * Default is lenient (accept, as the engine-facing HLE always did) so enabling this module
 * cannot turn a working boot into an error path. */
void me1_io_set_strict(int strict);
void me1_io_reset(void);

/* Optional platform keyboard. Poll fills text only on acceptance. */
enum { ME1_SWKBD_FAILED = -1, ME1_SWKBD_RUNNING, ME1_SWKBD_ACCEPTED, ME1_SWKBD_CANCELLED };
int me1_swkbd_open(const uint16_t *text, uint32_t max_units);
int me1_swkbd_poll(uint16_t *text, uint32_t max_units);
uint32_t me1_swkbd_close(void);  /* platform Result, zero on success */
uint32_t me1_ime_note_flip(uint64_t flip);  /* dialog ID when this flip was recorded */
int me1_ime_active(void);
int me1_lift_exit_update(int plus_held, int plus_pressed, int connected); /* host pad sampler only */
int me1_lift_exit_requested(void);  /* shared with the renderer */

/* Returns 1 and sets *ret when `name` is a scePad, sceAudioOut or sceUserService import.
 * a[] uses the shim argument order: a[5]=RDI a[4]=RSI a[3]=RDX a[2]=RCX a[10]=R8 a[11]=R9. */
int me1_io_hle(const char *name, const uint64_t *a, uint8_t *guest, uint64_t guest_size,
               uint64_t *ret);

#ifdef __cplusplus
}
#endif
#endif
