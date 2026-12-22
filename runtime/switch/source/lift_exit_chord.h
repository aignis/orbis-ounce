/* SPDX-License-Identifier: MIT */
#ifndef LIFT_EXIT_CHORD_H
#define LIFT_EXIT_CHORD_H
#include <stdint.h>
int me1_lift_exit_update(int held, int pressed, int connected);
static inline int lift_exit_chord_update(uint64_t held, uint64_t pressed,
                                         uint64_t plus, uint64_t minus, int connected) {
    uint64_t chord = plus | minus;
    int both = (held & chord) == chord;
    return me1_lift_exit_update(both, both && (pressed & chord) != 0, connected);
}
#endif
