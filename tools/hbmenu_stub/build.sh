#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
# shellcheck source=/dev/null
source "$DEVKITPRO/switch2vars.sh"

exec make -C "$DIR" "$@"
