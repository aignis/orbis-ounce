#!/usr/bin/env bash
set -euo pipefail
source /home/icasula/e2-ouncevk-va-reserve-06d7dbd/env.sh
exec python3 "$(dirname "$0")/rebuild.py" "$@"
