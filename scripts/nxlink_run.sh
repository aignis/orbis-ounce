#!/bin/bash
# Launch any dist/*.nro on the Switch 2 via NetLoader (nxlink), from WSL, and
# tee the output into a timestamped log so it can be read afterwards.
#
#   scripts/nxlink_run.sh <nombre> [IP]        # lanza dist/<nombre>.nro
#   scripts/nxlink_run.sh --dry-run <nombre>   # imprime comando + log, no lanza
#   scripts/nxlink_run.sh --list               # lista dist/*.nro + veredicto
#
# <nombre> es el nombre base de cualquier NRO de dist/ (sin lista blanca): si
# dist/<nombre>.nro existe, vale.  IP por defecto: $SWITCH_IP.
# Antes de lanzar comprueba que nxlink existe y que el NRO pasa
# scripts/check_nro.py (un FAIL aborta).
set -uo pipefail

cd "$(dirname "$0")/.." || exit 1

PY="${PY:-python3}"

list_dist() {
  # Imprime una línea por NRO de dist/ con su veredicto del checker.
  local nro name verdict
  local found=0
  if [ ! -f "scripts/check_nro.py" ]; then
    echo "error: falta scripts/check_nro.py" >&2
    exit 1
  fi
  for nro in dist/*.nro; do
    [ -f "$nro" ] || continue
    found=1
    name="$(basename "$nro" .nro)"
    if "$PY" scripts/check_nro.py "$nro" >/dev/null 2>&1; then
      verdict="PASS"
    else
      verdict="FAIL"
    fi
    printf "  %-20s %s\n" "$name" "$verdict"
  done
  if [ "$found" -eq 0 ]; then
    echo "  (no hay NROs en dist/)"
  fi
}

usage() {
  local nro names=""
  for nro in dist/*.nro; do
    [ -f "$nro" ] || continue
    names="$names $(basename "$nro" .nro)"
  done
  echo "uso: scripts/nxlink_run.sh [--dry-run] <nombre> [IP]" >&2
  echo "     scripts/nxlink_run.sh --list" >&2
  echo "  <nombre> se resuelve como dist/<nombre>.nro (cualquier NRO en dist/)." >&2
  if [ -n "$names" ]; then
    echo "  artefactos actuales:$names" >&2
  fi
  echo "  IP por defecto: \$SWITCH_IP." >&2
  exit 2
}

DRY=0
LIST=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    --dry-run) DRY=1 ;;
    --list) LIST=1 ;;
    --) shift; break ;;
    -*) echo "error: opción desconocida: $1" >&2; usage ;;
    *) break ;;
  esac
  shift
done

if [ "$LIST" -eq 1 ]; then
  echo "NROs en dist/:"
  list_dist
  exit 0
fi

NAME="${1:-}"
IP="${2:-${SWITCH_IP:-}}"
if [ -z "$IP" ]; then
  echo "error: falta IP de la consola (argumento 2 o SWITCH_IP)" >&2
  exit 2
fi

# Sin lista blanca, pero el nombre debe ser un nombre base de dist/ (nada de
# rutas que escapen de dist/ ni del nombre del log).
case "$NAME" in
  ""|.|..|*/*|*\\*) usage ;;
esac

NRO="dist/$NAME.nro"
if [ ! -f "$NRO" ]; then
  echo "error: no existe $NRO" >&2
  exit 1
fi

NXLINK="${NXLINK:-/opt/devkitpro/tools/bin/nxlink}"
if [ ! -x "$NXLINK" ]; then
  echo "error: nxlink no encontrado/ejecutable en $NXLINK (exporta NXLINK=/ruta/a/nxlink)" >&2
  exit 1
fi

if [ ! -f "scripts/check_nro.py" ]; then
  echo "error: falta scripts/check_nro.py" >&2
  exit 1
fi

LOG="out/nxlink-$NAME-$(date +%Y%m%d-%H%M%S).log"
mkdir -p out

# Todo NRO que vaya a ejecutarse en la consola pasa antes por el checker.
echo "== check_nro.py $NRO =="
if ! "$PY" scripts/check_nro.py "$NRO"; then
  echo "error: $NRO no pasa scripts/check_nro.py; se aborta el lanzamiento." >&2
  exit 1
fi

CMD=( "$NXLINK" -a "$IP" -s "$NRO" )

echo "NetLoader: $NRO -> $IP"
echo "IMPORTANTE: en hbmenu, pulsa Y (NetLoader) en la Switch antes de continuar."
echo "comando: ${CMD[*]}"
echo "log: $LOG"

if [ "$DRY" -eq 1 ]; then
  echo "(dry-run: no se lanza nada)"
  exit 0
fi

"${CMD[@]}" 2>&1 | tee "$LOG"
rc=${PIPESTATUS[0]}

echo "log guardado en: $LOG"
exit "$rc"
