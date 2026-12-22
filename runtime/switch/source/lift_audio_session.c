/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "lift_audio_diag.h"
#include "lift_session.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
/* One sampler owns this cursor and the batch buffer throughout the session. */
static AudioDiagReader reader;
static char batch[64 * 1024];
static size_t used;
static int overflow;
static uint64_t last_ms;
static int started;
static void collect(void *ctx, const char *line) {
    (void)ctx;
    const char *build = lift_session_build(), *run = lift_session_run();
    if (!build || !run || overflow) { overflow = 1; return; }
    int n = snprintf(batch + used, sizeof batch - used, "build=%s run=%s %s\n", build, run, line);
    if (n < 0 || (size_t)n >= sizeof batch - used) { overflow = 1; return; }
    used += (size_t)n;
}
void lift_audio_session_sample(uint64_t ms, int final) {
    if (!lift_session_build() || !lift_session_run()) return;
    if (!final && started && (ms < last_ms || ms - last_ms < 5000)) return;
    used = 0; overflow = 0;
    int emitted = final ? lift_audio_diag_final(&reader, ms, collect, NULL)
                        : lift_audio_diag_poll(&reader, ms, collect, NULL);
    if (emitted == 1) {
        started = 1; last_ms = ms;
        if (!overflow && used) (void)lift_session_append_audio(batch, used, final);
    }
}
