#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -Iruntime/switch/source runtime/switch/test/test_profile_session.c runtime/switch/source/lift_session.c -o "$tmp/host-test"
"$tmp/host-test"
"$tmp/host-test" no-attach
"$tmp/host-test" attach-failure
"$tmp/host-test" fault
"$tmp/host-test" trunc
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -Iruntime/switch/source runtime/switch/test/test_profile_integration.c runtime/switch/source/lift_profile_integration.c runtime/switch/source/lift_session.c -o "$tmp/integration-test"
"$tmp/integration-test"
python3 scripts/lift_session_build.py prepare --header "$tmp/lift_build_identity.h"
cc=/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc
objdump=/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objdump
flags=(-O2 -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -D__SWITCH__ -DLIFT_VIDEOCORE -DLIFT_GFX=1 -DME1_NRO_FILELIST -DME1_AUDIO -DLIFT_STOP=0 -DLIFT_FAULT=0 -DLIFT_TRACE_FULL=0 -DLIFT_TRACE_RING=1 -I/opt/devkitpro/libnx/include -I/opt/devkitpro/libounce/include -Iruntime/switch/source -Iruntime/bare -I"$tmp")
for name in lift_session lift_nro_io runtime_lift lift_profile_integration; do
    "$cc" "${flags[@]}" -c "runtime/switch/source/$name.c" -o "$tmp/$name.o"
    sha256sum "$tmp/$name.o" | sed "s|$tmp/||"
done
if "$objdump" -d "$tmp"/*.o | grep -i 'mrs.*tpidr_el0'; then
    echo ISA_FAIL; exit 1
fi
echo ISA_MRS_TPIDR_EL0_COUNT=0
