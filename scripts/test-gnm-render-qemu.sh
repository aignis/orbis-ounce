#!/bin/bash
# aarch64 builds of the VideoOut / render-job host tests, run under qemu-aarch64-static once the
# single QEMU slot is free (never two QEMU processes at once). Called by test-gnm-render.ps1 -Qemu.
cd "$(dirname "$0")/../runtime/switch/test" || exit 2
n=0
while pgrep -x qemu-aarch64-st >/dev/null && [ $n -lt 150 ]; do sleep 8; n=$((n + 1)); done
if pgrep -x qemu-aarch64-st >/dev/null; then echo QEMU_BUSY; exit 3; fi
T=/tmp/me1gnm
mkdir -p $T
CF="-O1 -static -Wall -Wextra -Wno-unused-parameter -DLIFT_VIDEOOUT_TEST"
aarch64-linux-gnu-gcc $CF test_videoout.c ../source/lift_videoout.c -o $T/videoout || exit 1
aarch64-linux-gnu-gcc $CF test_gnm_submit_flip.c ../source/lift_videoout.c -o $T/gnm_submit_flip || exit 1
aarch64-linux-gnu-gcc -O1 -static ../source/lift_render_job.c test_render_job.c -o $T/render_job || exit 1
for t in videoout gnm_submit_flip render_job; do
    echo "== $t"
    qemu-aarch64-static $T/$t | tail -2
done
