#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 5 ]]; then
    echo "usage: $0 REPO_ROOT ARTIFACT_ROOT BUILD_DIR GUEST_IMAGE LOG_FILE" >&2
    exit 2
fi

ROOT=$(realpath "$1")
ARTIFACT_ROOT=$(realpath "$2")
BUILD=$(realpath -m "$3")
IMAGE=$(realpath "$4")
LOG=$(realpath -m "$5")
mkdir -p "$BUILD" "$(dirname "$LOG")"

if ! command -v qemu-aarch64-static >/dev/null || ! command -v timeout >/dev/null || ! command -v pgrep >/dev/null || ! command -v flock >/dev/null; then
    echo "required command missing (qemu-aarch64-static, timeout, pgrep, flock)" >&2
    exit 2
fi

exec 9>"$BUILD/.bench_core_check.lock"
if ! flock -n 9; then
    echo "another bench_core_check.sh is active for this build directory" >&2
    exit 2
fi
# Linux comm is limited to 15 bytes, so qemu-aarch64-static appears truncated.
if pgrep -x qemu-aarch64-st >/dev/null; then
    echo "another qemu-aarch64-static instance is running" >&2
    exit 2
fi

: > "$LOG"
exec 2>>"$LOG"
if ! make -C "$ROOT/runtime/host" -f Makefile.core-probe ROOT="$ROOT" ARTIFACT_ROOT="$ARTIFACT_ROOT" BUILD="$BUILD" IMAGE="$IMAGE" all >>"$LOG" 2>&1; then
    echo 'CORE_LIST=EMPTY assert="BUILD_FAILED" queries=0'
    exit 1
fi

set +e
bash -c 'timeout --signal=INT --kill-after=5s 120s qemu-aarch64-static -L /usr/aarch64-linux-gnu -E "ME1_GUEST_IMAGE=$1" -E ME1_ENTRY=0x80 "$2/lift-host"' _ "$IMAGE" "$BUILD" >>"$LOG" 2>&1
run_rc=$?
set -e

queries=$(grep -c 'LIST_QUERY site=0x16b54e0 ' "$LOG" || true)
last_count=$(grep 'CORE_PROBE_LOOKUP .*count=' "$LOG" | tail -n 1 | sed -E 's/.*count=([0-9]+).*/\1/' || true)
if [[ -n "$last_count" && "$last_count" -gt 0 ]]; then verdict=OK; else verdict=EMPTY; fi
assertion=$(grep 'Assertion failed:' "$LOG" | tail -n 1 | sed 's/.*Assertion failed: /Assertion failed: /' || true)
[[ -n "$assertion" ]] || assertion=NONE
printf 'CORE_LIST=%s assert="%s" queries=%s run_rc=%s\n' "$verdict" "$assertion" "$queries" "$run_rc"
