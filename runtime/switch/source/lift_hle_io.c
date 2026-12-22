/* SPDX-License-Identifier: GPL-2.0-or-later
 * See lift_hle_io.h for provenance (shadPS4 semantics) and the verification caveat. */
#include "lift_hle_io.h"
#include "lift_audio_timing.h"
#include "lift_audio_cadence.h"
#include "lift_rumble.h"
#include "lift_sync.h"
/* IO state can call the bridge (5); render releases its lock before IME notes. */
static LiftMutex io_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_IO);
#include "overlay.h"
#include "lift_diag.h"
#ifdef ME1_AUDIO
#include "lift_audio_sw2.h"
#include "lift_audio_diag.h"
#include "lift_audio_core.h"
#include "lift_audio3d.h"
#endif
#if defined(LIFT_OWNER_PROBE) && !defined(__SWITCH__)
extern uint64_t me1_owner_audio_begin(const char*,const uint64_t*);
extern void me1_owner_audio_end(const char*,const uint64_t*,uint64_t,uint64_t);
#endif
#if defined(ME1_HOST_AUDIO_PACED) && !defined(__SWITCH__)
#include "lift_audio_silent.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The bare shim keeps the virtual-pad mailbox; absent in the host unit test. */
#if defined(ME1_IO_NO_MAILBOX)
static uint32_t (*const me1_pad_get_buttons)(void) = 0;   /* unit test: no bare mailbox */
#else
extern uint32_t me1_pad_get_buttons(void) __attribute__((weak));
#endif

#define USER_ID 0x10000001u
#define PAD_HANDLE 1u
#define ME1_PAD_DATA_SIZE 120   /* sizeof(OrbisPadData) */
#define ME1_PAD_INFO_SIZE 28    /* sizeof(OrbisPadControllerInformation), reserve[8] at +20 */
/* shadPS4 handle: 0x20000000 | (type << 16) | port index */
#define AUDIO_HANDLE_FLAG 0x20000000ull
#define AUDIO_MAX_PORTS 16

static int g_strict;
static Me1PadSampler g_sampler;
static uint64_t (*g_time_us)(void);

/* pad */
static int pad_inited, pad_opened;
enum { IME_NONE, IME_RUNNING, IME_FINISHED };
enum { IME_ACCEPTED, IME_CANCELLED, IME_ABORTED, IME_NATIVE_FAILED };
enum { IME_AFTER_CLOSE = 1, IME_AFTER_TERM = 2 };
#define IME_NOT_RUNNING  0x80bc0105u
#define IME_NOT_FINISHED 0x80bc0106u
#define IME_NOT_IN_USE   0x80bc0107u
#define IME_MAX_UNITS 2048u
static struct {
    int keyboard_open, status, armed, native;
    uint32_t suppressed, endstatus, dialog, pad_pending, flip_pending;
    uint64_t resume_at, buffer;
    uint32_t max_units;
    uint16_t text[IME_MAX_UNITS + 1];
} ime;
extern void overlay_ime_name(const char *name) __attribute__((weak));
extern int me1_swkbd_open(const uint16_t *, uint32_t) __attribute__((weak));
extern int me1_swkbd_poll(uint16_t *, uint32_t) __attribute__((weak));
extern uint32_t me1_swkbd_close(void) __attribute__((weak));
enum { IME_ACTIVE = 1, EXIT_WAIT_RELEASE = 2, EXIT_REQUESTED = 4 };
static unsigned g_exit_state;
int me1_ime_active(void) {
    return (__atomic_load_n(&g_exit_state, __ATOMIC_RELAXED) & IME_ACTIVE) != 0;
}
int me1_lift_exit_requested(void) {
    return (__atomic_load_n(&g_exit_state, __ATOMIC_RELAXED) & EXIT_REQUESTED) != 0;
}

int me1_lift_exit_update(int plus_held, int plus_pressed, int connected) {
    unsigned state = __atomic_load_n(&g_exit_state, __ATOMIC_RELAXED);
    for (;;) {
        if (state & EXIT_REQUESTED) return 1;
        if ((state & IME_ACTIVE) || !connected) return 0;
        /* A dialog might open and close between host pad updates. Require a
         * connected, released sample even if we never saw its input. */
        if (state & EXIT_WAIT_RELEASE) {
            if (plus_held) return 0;
        } else if (!plus_pressed) {
            return 0;
        }
        unsigned next = (state & EXIT_WAIT_RELEASE) ? 0 : EXIT_REQUESTED;
        if (__atomic_compare_exchange_n(&g_exit_state, &state, next, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return next == EXIT_REQUESTED;
    }
}
/* user service */
static int us_inited, us_login_pending;
/* audio */
typedef struct { int used; uint32_t type, index, len, freq, param;
#ifdef ME1_AUDIO
    int32_t volume[8];
#endif
} AudioPort;
static int audio_inited;
static AudioPort audio_ports[AUDIO_MAX_PORTS];
#ifdef ME1_AUDIO
/* Device work recorded under io_lock and performed after releasing it: the sink may
 * wait for ring space or playback (lift_audio_submit/drain) and must never do so while
 * IO4 or any other runtime lock is held. */
enum { AUDIO_ACT_NONE, AUDIO_ACT_OPEN, AUDIO_ACT_SUBMIT, AUDIO_ACT_DRAIN };
#define AUDIO_ACT_MAX 16u
typedef struct { int kind; uint64_t ptr; uint32_t len; unsigned slot,format,freq; int32_t volume[8]; } AudioAction;
typedef struct { AudioAction a[AUDIO_ACT_MAX]; unsigned n; } AudioActions;
static void audio_act_push(AudioActions *q, int kind, uint64_t ptr, const AudioPort *p, unsigned slot) {
    if (!q || q->n >= AUDIO_ACT_MAX) abort();   /* bounded by construction (one per Outputs entry) */
    AudioAction *x = &q->a[q->n++]; x->kind = kind; x->ptr = ptr; x->slot=slot; x->format=p?p->param&255u:0; x->freq=p?p->freq:0;
    x->len = p ? p->len : 0;
    for (unsigned ch = 0; ch < 8; ch++) x->volume[ch] = p ? p->volume[ch] : 0;
}
static void audio_act_run(const AudioActions *q, uint8_t *guest) {
    lift_sync_assert_unlocked();
    for (unsigned i = 0; i < q->n; i++) {
        const AudioAction *x = &q->a[i];
        if (x->kind == AUDIO_ACT_OPEN) {int ready=lift_audio_open();lift_audio_diag_open(x->slot,x->format,x->freq,x->len,ready);}
        else if (x->kind == AUDIO_ACT_DRAIN) lift_audio_drain();
        else if (x->kind == AUDIO_ACT_SUBMIT)
            lift_audio_submit_port(x->slot,guest+x->ptr,x->len,x->format,x->volume);
    }
}
#define AUDIO_ACTS_PARAM , AudioActions *acts
#define AUDIO_ACTS_ARG , acts
#else
#define AUDIO_ACTS_PARAM
#define AUDIO_ACTS_ARG
#endif

void me1_io_set_pad_sampler(Me1PadSampler f) { lift_mutex_lock(&io_lock);g_sampler = f;lift_mutex_unlock(&io_lock); }
void me1_io_set_time_us(uint64_t (*f)(void)) { lift_mutex_lock(&io_lock);g_time_us = f;lift_mutex_unlock(&io_lock); }
void me1_io_set_strict(int strict) { lift_mutex_lock(&io_lock);g_strict = strict;lift_mutex_unlock(&io_lock); }
static void io_reset_locked(void) {
    lift_rumble_stop(); /* atomic only; HID is consumed by the main thread */
    pad_inited = pad_opened = 0;
    if (ime.native) me1_swkbd_close();
    memset(&ime, 0, sizeof ime);
    __atomic_store_n(&g_exit_state, 0, __ATOMIC_RELAXED);
    if (overlay_ime_name) overlay_ime_name(NULL);
    us_inited = us_login_pending = 0;
    audio_inited = 0;
    memset(audio_ports, 0, sizeof audio_ports);
}

static uint64_t now_us(void) {
    if (g_time_us) return g_time_us();
    struct timespec ts;
#if defined(_WIN32)
    timespec_get(&ts, TIME_UTC);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}

static int starts_with(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }
static int is(const char *s, const char *n) { return strcmp(s, n) == 0; }
static int gok(uint64_t guest_size, uint64_t addr, uint64_t n) {
    return addr != 0 && addr < guest_size && n <= guest_size - addr;
}

/* ------------------------------------------------------------------ pad */
void me1_pad_neutral(Me1PadSample *s) {
    memset(s, 0, sizeof *s);
    s->lx = s->ly = s->rx = s->ry = 0x80;
    s->orientation[3] = 1.0f;
    s->acceleration[1] = 9.81f;     /* resting pad: gravity on +y (shadPS4 default) */
    s->connected = 1;
}

uint32_t me1_pad_buttons_from_hid(uint64_t h) {
    uint32_t b = 0;
    /* Face buttons by position: Switch B (bottom) = Cross, A (right) = Circle,
     * Y (left) = Square, X (top) = Triangle. */
    if (h & ME1_HID_B) b |= ME1_PAD_CROSS;
    if (h & ME1_HID_A) b |= ME1_PAD_CIRCLE;
    if (h & ME1_HID_Y) b |= ME1_PAD_SQUARE;
    if (h & ME1_HID_X) b |= ME1_PAD_TRIANGLE;
    if (h & ME1_HID_L) b |= ME1_PAD_L1;
    if (h & ME1_HID_R) b |= ME1_PAD_R1;
    if (h & ME1_HID_ZL) b |= ME1_PAD_L2;
    if (h & ME1_HID_ZR) b |= ME1_PAD_R2;
    if (h & ME1_HID_STICK_L) b |= ME1_PAD_L3;
    if (h & ME1_HID_STICK_R) b |= ME1_PAD_R3;
    if (h & ME1_HID_PLUS) b |= ME1_PAD_OPTIONS;
    if (h & ME1_HID_MINUS) b |= ME1_PAD_TOUCH_PAD;
    if (h & ME1_HID_UP) b |= ME1_PAD_UP;
    if (h & ME1_HID_DOWN) b |= ME1_PAD_DOWN;
    if (h & ME1_HID_LEFT) b |= ME1_PAD_LEFT;
    if (h & ME1_HID_RIGHT) b |= ME1_PAD_RIGHT;
    return b;
}

static uint8_t stick_x(int32_t v) {
    if (v < -32768) v = -32768;
    if (v > 32767) v = 32767;
    return (uint8_t)((v + 32768) >> 8);
}

void me1_pad_sample_from_hid(Me1PadSample *s, uint64_t h, int32_t lx, int32_t ly, int32_t rx,
                             int32_t ry) {
    me1_pad_neutral(s);
    s->buttons = me1_pad_buttons_from_hid(h);
    s->lx = stick_x(lx);
    s->ly = stick_x(-ly);                        /* libnx y is up, Orbis y is down */
    s->rx = stick_x(rx);
    s->ry = stick_x(-ry);
    if (h & ME1_HID_ZL) s->l2 = 0xff;
    if (h & ME1_HID_ZR) s->r2 = 0xff;
}

/* Host-bench test hook: ME1_PAD_SCRIPT="startsec-endsec:0xmask+startsec-endsec:0xmask" ORs the mask into the
 * buttons while the HLE clock (seconds since the first pad read) is inside the interval ('+' separates entries:
 * qemu -E splits on commas). Absent on the console (getenv returns NULL there). */
/* Number of scripted-pad events so far (first read + every mask change); lift_render_job.c uses it to time captures. */
unsigned me1_pad_edge_count;
static uint32_t scripted_buttons(void) {
    static int init; static uint64_t t0; static const char *spec;
    if (!init) { init = 1; spec = getenv("ME1_PAD_SCRIPT"); t0 = now_us(); }
    if (!spec || !*spec) return 0;
    double t = (double)(now_us() - t0) / 1e6;
    uint32_t m = 0;
    for (const char *p = spec; *p;) {
        char *e; double a = strtod(p, &e); if (e == p || *e != '-') break;
        p = e + 1; double b = strtod(p, &e); if (e == p || *e != ':') break;
        p = e + 1; unsigned long v = strtoul(p, &e, 0); if (e == p) break;
        if (t >= a && t < b) m |= (uint32_t)v;
        p = (*e == '+') ? e + 1 : e;
        if (e == p && *e) break;
    }
    static uint32_t last; static unsigned reads;
    reads++;
    if (reads == 1) { me1_pad_edge_count++; printf("PAD_SCRIPT first_read\n"); }
    if (m != last) { me1_pad_edge_count++; printf("PAD_SCRIPT t=%.2f mask=0x%x reads=%u\n", t, m, reads); last = m; }
    return m;
}

static int sample_pad(Me1PadSample *s) {
    if (g_sampler) return g_sampler(s);
    me1_pad_neutral(s);
    if (me1_pad_get_buttons) {
        s->buttons = me1_pad_get_buttons() | scripted_buttons();
        if (s->buttons & ME1_PAD_L2) s->l2 = 0xff;
        if (s->buttons & ME1_PAD_R2) s->r2 = 0xff;
    }
    return 1;
}

/* The dialog owns its buttons until they come up, including after Term. */
#define IME_BUTTONS (ME1_PAD_CROSS | ME1_PAD_CIRCLE | ME1_PAD_R2 | ME1_PAD_OPTIONS)
static void ime_finish(uint32_t endstatus) {
    ime.endstatus = endstatus;
    ime.status = IME_FINISHED;
    if (!ime.native) {
        ime.pad_pending |= IME_AFTER_CLOSE;
        ime.flip_pending |= IME_AFTER_CLOSE;
    }
    lift_incident_note(LIFT_IME_FINISH, ime.dialog, endstatus, ime.native, 0);
    LIFT_DIAG_PRINTF("IME_NAME finished endstatus=%u backend=%s\n", endstatus, ime.native ? "swkbd" : "internal");
}

static uint32_t ime_note_flip_locked(uint64_t flip) {
    if (!ime.flip_pending) return 0;
    lift_incident_note(LIFT_IME_FLIP, ime.dialog, flip, ime.flip_pending, 0);
    if (ime.flip_pending & IME_AFTER_CLOSE)
        LIFT_DIAG_PRINTF("IME_NAME first_flip=%llu endstatus=%u\n", (unsigned long long)flip, ime.endstatus);
    ime.flip_pending = 0;
    return ime.dialog;
}

static uint32_t ime_input(uint32_t buttons) {
    uint32_t choice = buttons & IME_BUTTONS;
    ime.suppressed &= buttons;
    if (ime.resume_at) {
        if (now_us() < ime.resume_at) {
            ime.suppressed |= buttons;
            if (ime.status == IME_RUNNING && choice) ime.armed = 0;
            return buttons;
        }
        ime.resume_at = 0;
    }
    if (ime.status != IME_NONE) ime.suppressed |= choice;
    if (ime.status == IME_RUNNING) {
        if (!choice) ime.armed = 1;
        else if (ime.armed) ime_finish((choice & ME1_PAD_CIRCLE) ? IME_CANCELLED : IME_ACCEPTED);
    }
    return ime.suppressed;
}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static void putf(uint8_t *p, float v) { memcpy(p, &v, 4); }

/* OrbisPadData, 120 bytes zeroed then filled (offsets from shadPS4 pad.h):
 * buttons@0 lstick@4 rstick@6 l2/r2@8/9 orientation@12(x,y,z,w) accel@28 gyro@40
 * touchNum@52 touch[2]@60 (x u16,y u16,id u8) connected@76 timestamp@80
 * connectedCount@104 deviceUniqueDataLen@107. */
static void fill_pad_data(uint8_t *p, const Me1PadSample *s, int connected, uint64_t t) {
    memset(p, 0, ME1_PAD_DATA_SIZE);
    put32(p + 0, s->buttons);
    p[4] = s->lx; p[5] = s->ly; p[6] = s->rx; p[7] = s->ry;
    p[8] = s->l2; p[9] = s->r2;
    for (int i = 0; i < 4; i++) putf(p + 12 + 4 * i, s->orientation[i]);
    for (int i = 0; i < 3; i++) putf(p + 28 + 4 * i, s->acceleration[i]);
    for (int i = 0; i < 3; i++) putf(p + 40 + 4 * i, s->angular_velocity[i]);
    p[52] = s->touch_num > 2 ? 2 : s->touch_num;
    for (int i = 0; i < 2; i++) {
        put16(p + 60 + 8 * i, s->touch[i].x);
        put16(p + 62 + 8 * i, s->touch[i].y);
        p[64 + 8 * i] = s->touch[i].id;
    }
    p[76] = connected ? 1 : 0;
    put64(p + 80, t);
    p[104] = connected ? 1 : 0;
}

static int pad_handle_ok(uint64_t h, uint64_t *err) {
    if ((uint32_t)h != PAD_HANDLE || (h >> 32) != 0) { *err = ME1_PAD_ERROR_INVALID_HANDLE; return 0; }
    if (g_strict && !pad_inited) { *err = ME1_PAD_ERROR_NOT_INITIALIZED; return 0; }
    if (g_strict && !pad_opened) { *err = ME1_PAD_ERROR_INVALID_HANDLE; return 0; }
    return 1;
}

static uint64_t pad_call(const char *name, const uint64_t *a, uint8_t *guest, uint64_t gsize) {
    const uint64_t rdi = a[5], rsi = a[4], rdx = a[3];
    if (is(name, "scePadInit")) {
        if (g_strict && pad_inited) return ME1_PAD_ERROR_ALREADY_OPENED;
        pad_inited = 1;
        return 0;
    }
    if (is(name, "scePadOpen") || is(name, "scePadOpenExt")) {   /* (userId, type, index, param) */
        if (g_strict && !pad_inited) return ME1_PAD_ERROR_NOT_INITIALIZED;
        if (g_strict && (uint32_t)rsi != 0) return ME1_PAD_ERROR_INVALID_ARG;   /* only the standard port */
        pad_opened = 1;
        return PAD_HANDLE;
    }
    if (is(name, "scePadGetHandle")) {
        if (g_strict && !pad_opened) return ME1_PAD_ERROR_INVALID_HANDLE;
        return PAD_HANDLE;
    }
    if (is(name, "scePadClose")) {
        uint64_t err;
        if (!pad_handle_ok(rdi, &err)) return err;
        pad_opened = 0;
        lift_rumble_stop();
        return 0;
    }
    if (is(name, "scePadSetVibration")) {
        uint64_t err;
        if (!pad_handle_ok(rdi, &err)) return err;
        if (!pad_opened) return ME1_PAD_ERROR_INVALID_HANDLE;
        if (!guest || !gok(gsize, rsi, sizeof(LiftRumbleParams))) return ME1_PAD_ERROR_INVALID_ARG;
        LiftRumbleParams params;
        memcpy(&params, guest + rsi, sizeof params);
        /* io_lock serializes validation/close. Publication is lock-free and
         * makes no HID calls; the main pad thread consumes it after padUpdate. */
        lift_rumble_set(params);
        return 0;
    }
    if (is(name, "scePadReadState") || is(name, "scePadRead")) {
        int multi = is(name, "scePadRead");
        uint64_t err;
        if (!pad_handle_ok(rdi, &err)) return err;
        if (!gok(gsize, rsi, ME1_PAD_DATA_SIZE)) return ME1_PAD_ERROR_INVALID_ARG;
        if (multi && ((int32_t)rdx < 1 || (int32_t)rdx > 64)) return ME1_PAD_ERROR_INVALID_ARG;
        Me1PadSample s;
        int connected = sample_pad(&s);
        uint32_t raw = connected ? s.buttons : 0;
        uint32_t pending = ime.pad_pending;
        if (ime.native) me1_pad_neutral(&s);
        else if (ime.status != IME_NONE || ime.suppressed || ime.resume_at) {
            uint32_t masked = ime_input(connected ? s.buttons : 0);
            s.buttons &= ~masked;
            if (masked & ME1_PAD_R2) s.r2 = 0;
        }
        if (ime.status == IME_NONE && (__atomic_load_n(&g_exit_state, __ATOMIC_RELAXED) & EXIT_WAIT_RELEASE))
            s.buttons &= ~ME1_PAD_OPTIONS;
        fill_pad_data(guest + rsi, &s, connected, now_us());
        if (pending) {
            ime.pad_pending &= ~pending;
            lift_incident_note(LIFT_IME_PAD, ime.dialog, pending | ((uint32_t)!!connected << 2),
                               raw, s.buttons);
        }
        if (multi) return 1;                       /* one fresh state per call */
        return 0;
    }
    if (is(name, "scePadGetControllerInformation")) {
        uint64_t err;
        if (!pad_handle_ok(rdi, &err)) return err;
        if (!gok(gsize, rsi, ME1_PAD_INFO_SIZE)) return ME1_PAD_ERROR_INVALID_ARG;
        Me1PadSample s;
        int connected = sample_pad(&s);
        uint8_t *p = guest + rsi;
        memset(p, 0, ME1_PAD_INFO_SIZE);
        putf(p + 0, 1.0f);                         /* touchPadInfo.pixelDensity */
        put16(p + 4, 1920); put16(p + 6, 942);     /* touchPadInfo.resolution */
        p[8] = 1; p[9] = 1;                        /* stickInfo dead zones */
        p[10] = 0;                                 /* connectionType: standard */
        p[11] = connected ? 1 : 0;                 /* connectedCount */
        p[12] = connected ? 1 : 0;                 /* connected */
        put32(p + 16, 0);                          /* deviceClass: standard */
        return 0;
    }
    if (is(name, "scePadIsConnected")) return 1;
    (void)guest;
    return 0;   /* SetVibration / SetLightBar / ResetLightBar / SetMotionSensorState / ... */
}

/* Orbis layout and status values follow shadPS4 (shadPS4 Emulator Project,
 * GPL-2.0-or-later), src/core/libraries/ime/{ime_common,ime_dialog,ime_error}.h.
 * Keep the guest buffer untouched until the native keyboard confirms its edit. */
static void ime_internal_open(void) {
    char label[OVERLAY_COLS - 12];
    size_t length = 0;
    while (length < sizeof label - 1 && ime.text[length]) {
        uint16_t unit = ime.text[length];
        label[length++] = unit >= 32 && unit <= 126 ? (char)unit : '?';
    }
    label[length] = 0;
    Me1PadSample pad;
    uint32_t initial = sample_pad(&pad) ? pad.buttons : 0;
    ime.armed = !(initial & IME_BUTTONS);
    ime.suppressed = (ime.suppressed | IME_BUTTONS) & initial;
    if (overlay_ime_name) overlay_ime_name(label);
#ifdef ME1_HOST_VC_MOCK
    { extern void lift_vc_bridge_stop(void); lift_vc_bridge_stop(); }
#endif
    LIFT_DIAG_PUTS("IME_NAME opened backend=internal");
}

static int ime_close_native(uint32_t decision) {
    lift_incident_note(LIFT_IME_CLOSE_BEGIN, ime.dialog, decision, 0, 0);
    uint32_t rc = me1_swkbd_close();
    lift_incident_note(LIFT_IME_CLOSE_END, ime.dialog, decision, rc, 0);
    ime.pad_pending |= IME_AFTER_CLOSE;
    ime.flip_pending |= IME_AFTER_CLOSE;
    /* Input may take a few HID updates to return to the game after close. */
    ime.resume_at = now_us() + 120000;
    return rc == 0;
}

static uint64_t ime_init(uint8_t *guest, uint64_t size, uint64_t param) {
    if (ime.status != IME_NONE) return 0x80bc0001u;
    if (!gok(size, param, 96)) return 0x80bc0031u;
    uint32_t max_units;
    uint64_t buffer;
    memcpy(&max_units, guest + param + 0x24, sizeof max_units);
    memcpy(&buffer, guest + param + 0x28, sizeof buffer);
    if (!max_units || max_units > IME_MAX_UNITS) return 0x80bc0016u;
    if (!gok(size, buffer, 2ull * (max_units + 1))) return 0x80bc0017u;

    ime.buffer = buffer;
    ime.max_units = max_units;
    memcpy(ime.text, guest + buffer, max_units * sizeof(uint16_t));
    ime.text[max_units] = 0;
    ime.status = IME_RUNNING;
    if (++ime.dialog == 0) ++ime.dialog;
    ime.pad_pending = ime.flip_pending = 0;
    __atomic_fetch_or(&g_exit_state, IME_ACTIVE | EXIT_WAIT_RELEASE, __ATOMIC_RELAXED);
    ime.native = me1_swkbd_open && me1_swkbd_poll && me1_swkbd_close &&
                 me1_swkbd_open(ime.text, max_units);
    if (ime.native) LIFT_DIAG_PUTS("IME_NAME opened backend=swkbd");
    else ime_internal_open();
    return 0;
}

static void ime_poll_native(uint8_t *guest, uint64_t size) {
    int reply = me1_swkbd_poll(ime.text, ime.max_units);
    if (reply == ME1_SWKBD_RUNNING) return;
    uint32_t decision = reply == ME1_SWKBD_ACCEPTED ? IME_ACCEPTED :
                        reply == ME1_SWKBD_CANCELLED ? IME_CANCELLED : IME_NATIVE_FAILED;
    int closed = ime_close_native(decision);
    int valid_buffer = gok(size, ime.buffer, 2ull * (ime.max_units + 1));
    if (reply == ME1_SWKBD_CANCELLED || !valid_buffer) ime_finish(IME_CANCELLED);
    else if (closed && reply == ME1_SWKBD_ACCEPTED) {
        uint32_t length = 0;
        while (length < ime.max_units && ime.text[length]) ++length;
        ime.text[length] = 0;
        memcpy(guest + ime.buffer, ime.text, 2ull * (length + 1));
        ime_finish(IME_ACCEPTED);
    } else {
        memcpy(ime.text, guest + ime.buffer, ime.max_units * sizeof(uint16_t));
        ime.text[ime.max_units] = 0;
        fprintf(stderr, "IME_NAME swkbd failed, reverting to internal\n");
        ime_internal_open();
    }
    ime.native = 0;
}

static int ime_call(const char *name, const uint64_t *a, uint8_t *guest, uint64_t size, uint64_t *ret) {
    uint64_t arg = a[5];
    uint64_t result = 0;
    if (is(name, "sceImeKeyboardOpen")) {
        uint64_t handler = 0;
        if (!gok(size, a[4], 32)) result = 0x80bc0031u;
        else {
            memcpy(&handler, guest + a[4] + 16, sizeof handler);
            if (!handler) result = 0x80bc0022u;
            else if (ime.keyboard_open) result = 0x80bc0001u;
            else ime.keyboard_open = 1;
        }
    } else if (is(name, "sceImeKeyboardClose")) {
        if (!ime.keyboard_open) result = 0x80bc0002u;
        ime.keyboard_open = 0;
    } else if (is(name, "sceImeDialogInit")) result = ime_init(guest, size, arg);
    else if (is(name, "sceImeDialogGetStatus")) {
        if (ime.native) ime_poll_native(guest, size);
        else if (ime.status == IME_RUNNING) {
            Me1PadSample pad;
            if (sample_pad(&pad)) ime_input(pad.buttons);
        }
        result = ime.status;
    } else if (is(name, "sceImeDialogGetResult")) {
        if (ime.status == IME_NONE) result = IME_NOT_IN_USE;
        else if (ime.status != IME_FINISHED) result = IME_NOT_FINISHED;
        else if (!gok(size, arg, 16)) result = 0x80bc0031u;
        else {
            memset(guest + arg, 0, 16);
            put32(guest + arg, ime.endstatus);
        }
    } else if (is(name, "sceImeDialogTerm")) {
        if (ime.status == IME_NONE) result = IME_NOT_IN_USE;
        else if (ime.status != IME_FINISHED) result = IME_NOT_FINISHED;
        else {
            ime.status = IME_NONE;
            ime.pad_pending |= IME_AFTER_TERM;
            ime.flip_pending |= IME_AFTER_TERM;
            __atomic_fetch_and(&g_exit_state, (unsigned)~IME_ACTIVE, __ATOMIC_RELAXED);
            if (overlay_ime_name) overlay_ime_name(NULL);
        }
        if (ime.dialog) lift_incident_note(LIFT_IME_TERM, ime.dialog, result, 0, 0);
    } else if (is(name, "sceImeDialogAbort")) {
        if (ime.status == IME_NONE) result = IME_NOT_IN_USE;
        else if (ime.status != IME_RUNNING) result = IME_NOT_RUNNING;
        else {
            if (ime.native) ime_close_native(IME_ABORTED);
            ime_finish(IME_ABORTED);
            ime.native = 0;
        }
    } else return 0;
    *ret = result;
    return 1;
}

/* ----------------------------------------------------------- user service */
static uint64_t user_call(const char *name, const uint64_t *a, uint8_t *guest, uint64_t gsize) {
    const uint64_t rdi = a[5], rsi = a[4], rdx = a[3];
    if (is(name, "sceUserServiceInitialize")) {
        if (g_strict && us_inited) return ME1_USER_ERROR_ALREADY_INITIALIZED;
        us_inited = 1;
        us_login_pending = 1;                      /* one LOGIN for the initial user */
        return 0;
    }
    if (is(name, "sceUserServiceTerminate")) {
        if (g_strict && !us_inited) return ME1_USER_ERROR_NOT_INITIALIZED;
        us_inited = 0;
        us_login_pending = 0;
        return 0;
    }
    if (g_strict && !us_inited) return ME1_USER_ERROR_NOT_INITIALIZED;
    if (!us_inited) { us_inited = 1; us_login_pending = 1; }   /* lenient: implicit Initialize */
    if (is(name, "sceUserServiceGetInitialUser")) {
        if (!gok(gsize, rdi, 4)) return ME1_USER_ERROR_INVALID_ARGUMENT;
        put32(guest + rdi, USER_ID);
        return 0;
    }
    if (is(name, "sceUserServiceGetEvent")) {      /* SceUserServiceEvent { int type; int userId; } */
        if (!gok(gsize, rdi, 8)) return ME1_USER_ERROR_INVALID_ARGUMENT;
        if (!us_login_pending) return ME1_USER_ERROR_NO_EVENT;
        us_login_pending = 0;
        put32(guest + rdi, 0);                     /* SCE_USER_SERVICE_EVENT_TYPE_LOGIN */
        put32(guest + rdi + 4, USER_ID);
        return 0;
    }
    if (is(name, "sceUserServiceGetLoginUserIdList")) {   /* { int userId[4]; } */
        if (!gok(gsize, rdi, 16)) return ME1_USER_ERROR_INVALID_ARGUMENT;
        put32(guest + rdi, USER_ID);
        for (int i = 1; i < 4; i++) put32(guest + rdi + 4 * i, 0xffffffffu);
        return 0;
    }
    if (is(name, "sceUserServiceGetUserName")) {   /* (userId, char *name, size) */
        const char *n = "Shepard";
        if ((uint32_t)rdi != USER_ID || !gok(gsize, rsi, rdx) || rdx < 1) return ME1_USER_ERROR_INVALID_ARGUMENT;
        uint64_t i = 0;
        for (; n[i] && i + 1 < rdx; i++) guest[rsi + i] = (uint8_t)n[i];
        guest[rsi + i] = 0;
        return 0;
    }
    if (is(name, "sceUserServiceGetUserColor")) {  /* (userId, int *color) */
        if (!gok(gsize, rsi, 4)) return ME1_USER_ERROR_INVALID_ARGUMENT;
        put32(guest + rsi, 0);                     /* blue */
        return 0;
    }
    return 0;   /* setting getters and the rest */
}

/* ------------------------------------------------------------------ audio */
static int audio_slot(uint64_t h) {
    if ((h >> 32) || !(h & AUDIO_HANDLE_FLAG)) return -1;
    const uint32_t idx = (uint32_t)h & 0xffffu;
    return idx < AUDIO_MAX_PORTS ? (int)idx : -1;
}
static int audio_valid_len(uint32_t n) { return n >= 256 && n <= 2048 && n % 256 == 0; }
static int audio_valid_type(uint32_t t) { return t <= 8 || t == 14 || t == 126 || t == 127; }

#ifdef ME1_AUDIO
static uint64_t audio_send(unsigned slot,uint64_t ptr,uint8_t *guest,uint64_t size AUDIO_ACTS_PARAM) {
 (void)guest;
 AudioPort *p=&audio_ports[slot];
 if(!ptr){lift_audio_diag_add(slot,AD_DRAIN,1);audio_act_push(acts,AUDIO_ACT_DRAIN,0,NULL,slot);return 0;}
 unsigned fmt=p->param&0xffu,channels=lift_audio_channels(fmt),bytes=lift_audio_sample_bytes(fmt);
 lift_audio_diag_add(slot,AD_OFFERED,p->len);
 if(!channels){lift_audio_diag_add(slot,AD_DROP_FORMAT,p->len);return 0;}
 if(p->freq!=48000){lift_audio_diag_add(slot,AD_DROP_FREQ,p->len);return 0;}
 if(!audio_valid_len(p->len)){lift_audio_diag_add(slot,AD_DROP_LEN,p->len);return 0;}
 if(!gok(size,ptr,(uint64_t)p->len*channels*bytes)){lift_audio_diag_add(slot,AD_DROP_PTR,p->len);return ME1_AUDIO_ERROR_INVALID_POINTER;}
 audio_act_push(acts,AUDIO_ACT_SUBMIT,ptr,p,slot);return 0;
}
#endif

static uint64_t audio_call_impl(const char *name, const uint64_t *a, uint8_t *guest, uint64_t gsize AUDIO_ACTS_PARAM) {
    const uint64_t rdi = a[5], rsi = a[4], rdx = a[3], rcx = a[2];
    if (is(name, "sceAudioOutInit")) { audio_inited = 1; return 0; }
    if (is(name, "sceAudioOutOpen")) {             /* (userId, type, index, len, freq, param) */
        const uint32_t type = (uint32_t)rsi, index = (uint32_t)rdx, len = (uint32_t)rcx;
        const uint32_t freq = (uint32_t)a[10], param = (uint32_t)a[11];
        if (g_strict) {
            if (!audio_inited) return ME1_AUDIO_ERROR_NOT_INIT;
            if (!audio_valid_type(type)) return ME1_AUDIO_ERROR_INVALID_PORT_TYPE;
            if (!audio_valid_len(len)) return ME1_AUDIO_ERROR_INVALID_SIZE;
            if (freq != 48000) return ME1_AUDIO_ERROR_INVALID_SAMPLE_FREQ;
            if ((param & 0xffu) > 7) return ME1_AUDIO_ERROR_INVALID_FORMAT;
        }
        for (int i = 0; i < AUDIO_MAX_PORTS; i++) {
            if (audio_ports[i].used) continue;
            audio_ports[i] = (AudioPort){.used=1,.type=type,.index=index,.len=len,.freq=freq,.param=param};
#ifdef ME1_AUDIO
            for (unsigned ch=0;ch<8;ch++) audio_ports[i].volume[ch]=32768;
            lift_audio_diag_volume((unsigned)i,audio_ports[i].volume);
            audio_act_push(acts,AUDIO_ACT_OPEN,0,&audio_ports[i],(unsigned)i);
#endif
#ifndef ME1_AUDIO
            fprintf(stderr,"LIFT_AUDIO open handle=%llu param=0x%x fmt=%u len=%u\n",(unsigned long long)(AUDIO_HANDLE_FLAG | ((uint64_t)type << 16) | (uint64_t)i),param,param&0xffu,len);
#endif
            return AUDIO_HANDLE_FLAG | ((uint64_t)type << 16) | (uint64_t)i;
        }
        return ME1_AUDIO_ERROR_PORT_FULL;
    }
    /* every other call takes a port handle in RDI (Outputs takes an array, handled below) */
    if (is(name, "sceAudioOutOutputs")) {          /* (SceAudioOutOutputParam *param, uint32 num) */
        const uint32_t n = (uint32_t)rsi;
        if (!gok(gsize, rdi, 16ull * (n ? n : 1)) || n == 0) return ME1_AUDIO_ERROR_INVALID_POINTER;
        uint64_t first = 0;
        for (uint32_t i = 0; i < n; i++) {
            uint64_t h;
            memcpy(&h, guest + rdi + 16ull * i, 8);
            const int hs = audio_slot(h);
            if (hs < 0) return ME1_AUDIO_ERROR_INVALID_PORT;
#ifdef ME1_AUDIO
            lift_audio_diag_add((unsigned)hs,AD_OUTPUTS,1);
            if(!audio_ports[hs].used)lift_audio_diag_add((unsigned)hs,AD_ERRORS,1);
#endif
            if (!audio_ports[hs].used) return ME1_AUDIO_ERROR_NOT_OPENED;
            if (i == 0) first = audio_ports[hs].len;
#ifdef ME1_AUDIO
            AudioPort *port=&audio_ports[hs]; uint64_t ptr; memcpy(&ptr,guest+rdi+16ull*i+8,8);
            (void)port;
            uint64_t rc=audio_send((unsigned)hs,ptr,guest,gsize AUDIO_ACTS_ARG);if(rc){lift_audio_diag_add((unsigned)hs,AD_ERRORS,1);return rc;}
#endif
        }
        return first;
    }
    const int slot = audio_slot(rdi);
    if (slot < 0) {
        if (is(name, "sceAudioOutOutput") || is(name, "sceAudioOutClose") ||
            is(name, "sceAudioOutSetVolume") || is(name, "sceAudioOutGetPortState"))
            return ME1_AUDIO_ERROR_INVALID_PORT;
        return 0;
    }
    AudioPort *p = &audio_ports[slot];
    if (!p->used) {
        if (is(name, "sceAudioOutOutput") || is(name, "sceAudioOutClose") ||
            is(name, "sceAudioOutSetVolume") || is(name, "sceAudioOutGetPortState"))
            return ME1_AUDIO_ERROR_NOT_OPENED;
        return 0;
    }
    if (is(name, "sceAudioOutOutput")) {           /* (port, samples): silent, returns at once */
        if (rsi == 0) {
#ifdef ME1_AUDIO
            lift_audio_diag_add((unsigned)slot,AD_DRAIN,1);audio_act_push(acts,AUDIO_ACT_DRAIN,0,NULL,(unsigned)slot);
#endif
            return 0;
        }
        if (g_strict && !gok(gsize, rsi, 1)) {
#ifdef ME1_AUDIO
            lift_audio_diag_add((unsigned)slot,AD_OFFERED,p->len);lift_audio_diag_add((unsigned)slot,AD_DROP_PTR,p->len);
#endif
            return ME1_AUDIO_ERROR_INVALID_POINTER;
        }
#ifdef ME1_AUDIO
        uint64_t rc=audio_send((unsigned)slot,rsi,guest,gsize AUDIO_ACTS_ARG);if(rc)return rc;
#endif
        return p->len;                             /* samples consumed (never negative) */
    }
    if (is(name, "sceAudioOutClose")) { p->used = 0; return 0; }
    if (is(name, "sceAudioOutSetVolume")) {       /* (port, flag, int *vol) */
#ifdef ME1_AUDIO
        if (!gok(gsize,rdx,4)) return ME1_AUDIO_ERROR_INVALID_POINTER;
        int32_t vol; memcpy(&vol,guest+rdx,4); if(vol<0)vol=0;if(vol>32768)vol=32768;
        for(unsigned ch=0;ch<8;ch++) if(rsi & (1u<<ch)) p->volume[ch]=vol;
        lift_audio_diag_volume((unsigned)slot,p->volume);
#endif
        return 0;
    }
    if (is(name, "sceAudioOutGetPortState")) {     /* OrbisAudioOutPortState, 32 bytes */
        if (!gok(gsize, rsi, 32)) return ME1_AUDIO_ERROR_INVALID_POINTER;
        uint8_t *s = guest + rsi;
        memset(s, 0, 32);   /* rerouteCounter@6, flag@8, reserved64[2]@16 stay 0 */
        const uint32_t fmt = p->param & 0xffu;
        put16(s + 0, 1);                           /* output: connected, primary */
        s[2] = (fmt == 0 || fmt == 3) ? 1 : (fmt == 1 || fmt == 4) ? 2 : 8;   /* channels */
        put16(s + 4, 127);                         /* volume */
        return 0;
    }
    if (is(name, "sceAudioOutGetLastOutputTime")) {   /* (port, uint64 *time) */
        if (!gok(gsize, rsi, 8)) return ME1_AUDIO_ERROR_INVALID_POINTER;
        put64(guest + rsi, now_us());
        return 0;
    }
    (void)rdx;
    return 0;   /* SetMixLevel / SetHeadphoneOutMode / ... */
}

static uint64_t audio_call(const char *name,const uint64_t *a,uint8_t *guest,uint64_t size AUDIO_ACTS_PARAM) {
#ifdef ME1_AUDIO
 int p=audio_slot(a[5]);unsigned slot=p<0?AUDIO_DIAG_OTHER:(unsigned)p;
 if(is(name,"sceAudioOutOutputs"))slot=AUDIO_DIAG_OTHER;
 if(is(name,"sceAudioOutInit"))lift_audio_diag_add(AUDIO_DIAG_OTHER,AD_INIT,1);
 if(is(name,"sceAudioOutClose"))lift_audio_diag_add(slot,AD_CLOSE,1);
 if(is(name,"sceAudioOutSetVolume"))lift_audio_diag_add(slot,AD_SETVOLUME,1);
 if(is(name,"sceAudioOutOutput"))lift_audio_diag_add(slot,AD_OUTPUT,1);
 if(is(name,"sceAudioOutOutputs"))lift_audio_diag_add(AUDIO_DIAG_OTHER,AD_OUTPUTS,1);
#endif
 uint64_t rc=audio_call_impl(name,a,guest,size AUDIO_ACTS_ARG);
#ifdef ME1_AUDIO
 if((uint32_t)rc&0x80000000u) {
   if(is(name,"sceAudioOutOpen")){slot=AUDIO_DIAG_OTHER;lift_audio_diag_open(slot,(unsigned)a[11]&255u,(unsigned)a[10],(unsigned)a[2],-1);}
   lift_audio_diag_add(slot,AD_ERRORS,1);
 }
#endif
 return rc;
}

#ifdef ME1_AUDIO
/* Validation/accounting for one bounded Outputs chunk, with copied device actions. */
static uint64_t audio_outputs_range(uint8_t *guest,uint64_t size,uint64_t ptr,uint32_t begin,uint32_t end,uint64_t *first AUDIO_ACTS_PARAM) {
 for(uint32_t i=begin;i<end;i++) {
  uint64_t h,p;memcpy(&h,guest+ptr+16ull*i,8);memcpy(&p,guest+ptr+16ull*i+8,8);
  int slot=audio_slot(h);if(slot<0)return ME1_AUDIO_ERROR_INVALID_PORT;
#ifdef ME1_AUDIO
  lift_audio_diag_add((unsigned)slot,AD_OUTPUTS,1);
  if(!audio_ports[slot].used)lift_audio_diag_add((unsigned)slot,AD_ERRORS,1);
#endif
  if(!audio_ports[slot].used)return ME1_AUDIO_ERROR_NOT_OPENED;
  if(i==0)*first=audio_ports[slot].len;
#ifdef ME1_AUDIO
  uint64_t rc=audio_send((unsigned)slot,p,guest,size AUDIO_ACTS_ARG);
  if(rc){lift_audio_diag_add((unsigned)slot,AD_ERRORS,1);return rc;}
#else
  (void)size;(void)p;
#endif
 }
 return 0;
}

#endif /* ME1_AUDIO Outputs chunk helper */

/* localeconv(): C-locale struct lconv (FreeBSD/Orbis layout: ten char* then the char fields at CHAR_MAX) in the
 * libc scratch area of the guest (LIBC_TABLES_OFF 0x0C000000 + 0x3800, unused by the bare shims). Without it the
 * import returned a stale register (code bytes as a pointer) and _fn_0x43b060 crashed after the character-creation
 * load (pad3, PROGRESS.md). */
#define LOCALECONV_OFF 0x0C003800ull
static uint64_t localeconv_call(uint8_t *guest, uint64_t guest_size) {
    if (!gok(guest_size, LOCALECONV_OFF, 0x100)) return 0;
    uint8_t *p = guest + LOCALECONV_OFF;
    memset(p, 0, 0x100);
    memcpy(p + 0x80, ".", 2);                 /* "." at +0x80, "" at +0x82 */
    for (int i = 0; i < 10; i++) put64(p + 8 * i, LOCALECONV_OFF + (i == 0 ? 0x80 : 0x82));
    memset(p + 0x50, 127, 14);                /* int_frac_digits .. int_n_sign_posn = CHAR_MAX */
    return LOCALECONV_OFF;
}

static int io_hle_locked(const char *name, const uint64_t *a, uint8_t *guest, uint64_t guest_size,
               uint64_t *ret) {
    if (is(name, "localeconv")) { *ret = localeconv_call(guest, guest_size); return 1; }
    if (starts_with(name, "scePad")) { *ret = pad_call(name, a, guest, guest_size); return 1; }
    if (starts_with(name, "sceUserService")) { *ret = user_call(name, a, guest, guest_size); return 1; }
    if (starts_with(name, "sceAudioOut")) {
#if defined(LIFT_OWNER_PROBE) && !defined(__SWITCH__)
        uint64_t diagnostic_begin=me1_owner_audio_begin(name,a);
#endif
#ifdef ME1_AUDIO
        abort();   /* routed by me1_io_hle so device work runs outside io_lock */
#else
        *ret = audio_call(name, a, guest, guest_size);
#endif
#if defined(LIFT_OWNER_PROBE) && !defined(__SWITCH__)
        me1_owner_audio_end(name,a,*ret,diagnostic_begin);
#endif
        return 1;
    }
    if (starts_with(name, "sceIme")) return ime_call(name, a, guest, guest_size, ret);
    return 0;
}

void me1_io_reset(void){lift_mutex_lock(&io_lock);io_reset_locked();lift_mutex_unlock(&io_lock);
#if defined(ME1_HOST_AUDIO_PACED) && !defined(__SWITCH__)
 me1_host_audio_reset();
#endif
}
uint32_t me1_ime_note_flip(uint64_t flip){lift_mutex_lock(&io_lock);uint32_t r=ime_note_flip_locked(flip);lift_mutex_unlock(&io_lock);return r;}
int me1_io_hle(const char *name,const uint64_t *a,uint8_t *guest,uint64_t size,uint64_t *ret){
#ifdef ME1_AUDIO
 if(starts_with(name,"sceAudioOut")){
  AudioActions acts; acts.n=0;
  if(is(name,"sceAudioOutOutputs")){
   const uint64_t rdi=a[5]; const uint32_t n=(uint32_t)a[4];
   lift_audio_diag_add(AUDIO_DIAG_OTHER,AD_OUTPUTS,1);
   if(!gok(size,rdi,16ull*(n?n:1)) || n==0){lift_audio_diag_add(AUDIO_DIAG_OTHER,AD_ERRORS,1);*ret=ME1_AUDIO_ERROR_INVALID_POINTER;return 1;}
   uint64_t first=0;
   for(uint32_t begin=0;begin<n;begin+=AUDIO_ACT_MAX){
    const uint32_t end=n-begin>AUDIO_ACT_MAX?begin+AUDIO_ACT_MAX:n; acts.n=0;
    lift_mutex_lock(&io_lock);uint64_t r=audio_outputs_range(guest,size,rdi,begin,end,&first,&acts);lift_mutex_unlock(&io_lock);
    audio_act_run(&acts,guest);
    if(r){lift_audio_diag_add(AUDIO_DIAG_OTHER,AD_ERRORS,1);*ret=r;return 1;}
   }
   *ret=first;return 1;
  }
  lift_mutex_lock(&io_lock);*ret=audio_call(name,a,guest,size,&acts);lift_mutex_unlock(&io_lock);
  audio_act_run(&acts,guest);return 1;
 }
#endif
#if defined(ME1_HOST_AUDIO_PACED) && !defined(__SWITCH__)
 if(starts_with(name,"sceAudioOut")){
  lift_mutex_lock(&io_lock);int strict=g_strict;lift_mutex_unlock(&io_lock);
#ifdef LIFT_OWNER_PROBE
  uint64_t diagnostic_begin=me1_owner_audio_begin(name,a);
#endif
  *ret=me1_host_audio_call(name,a,guest,size,strict);
#ifdef LIFT_OWNER_PROBE
  me1_owner_audio_end(name,a,*ret,diagnostic_begin);
#endif
  return 1;
 }
#endif
#ifdef ME1_AUDIO
 if(starts_with(name,"sceAudio3d")){lift_audio_diag_3d(name);return me1_audio3d_hle(name,a,guest,size,ret);}
#endif
 /* Unknown HLE names may already hold a service mutex; never take IO4 for them. */
 if(!is(name,"localeconv") && !starts_with(name,"scePad") && !starts_with(name,"sceUserService") && !starts_with(name,"sceAudioOut") && !starts_with(name,"sceIme"))return 0;
 lift_mutex_lock(&io_lock);int r=io_hle_locked(name,a,guest,size,ret);lift_mutex_unlock(&io_lock);return r;
}

#ifdef ME1_AUDIO
int32_t me1_audio_native_output(int32_t handle,const void *samples) {
 AudioPort copy;int slot=audio_slot((uint32_t)handle);
 if(slot<0)return (int32_t)ME1_AUDIO_ERROR_INVALID_PORT;
 uint64_t audio_io_begin=lift_audio_cadence_ns();
 lift_mutex_lock(&io_lock);
 lift_audio_timing_io_lock(audio_io_begin,lift_audio_cadence_ns());
 copy=audio_ports[slot];lift_mutex_unlock(&io_lock);
 if(!copy.used)return (int32_t)ME1_AUDIO_ERROR_NOT_OPENED;
 if(!lift_audio_open())return (int32_t)ME1_AUDIO_ERROR_NOT_OPENED;
 if(!samples){lift_audio_drain();return 0;}
 unsigned accepted=lift_audio_submit_checked_port((unsigned)slot,samples,copy.len,copy.param&255u,copy.volume);
 return accepted==copy.len?(int32_t)copy.len:(int32_t)ME1_AUDIO_ERROR_NOT_OPENED;
}
#endif
