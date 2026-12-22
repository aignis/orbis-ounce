#!/bin/bash
# Parallel version of scripts/assemble-lift.ps1 (P-D38): convert Mach-O -> ELF and assemble every
# lifted chunk that has no .o yet, JOBS at a time (default: number of CPUs).
#   bash scripts/assemble-lift-parallel.sh [JOBS]
# ELF_DIR=out/lift-elf-noflagm2 assembles a transformed copy (default out/lift-elf); a chunk whose
# .s is already in ELF_DIR is assembled as is, without converting it again.
cd "$(dirname "$0")/.."
JOBS=${1:-$(nproc)}
CLANG=${CLANG:-"/mnt/c/Program Files/LLVM/bin/clang.exe"}
ELF_DIR=${ELF_DIR:-out/lift-elf}
export CLANG ELF_DIR
mkdir -p "$ELF_DIR"
one() {
  b=$(basename "$1" .s)
  [ -f "$ELF_DIR/$b.o" ] && exit 0
  [ -f "$ELF_DIR/$b.s" ] || python3 tools/macho_asm_to_elf.py "$1" "$ELF_DIR/$b.s.tmp" > /dev/null && mv "$ELF_DIR/$b.s.tmp" "$ELF_DIR/$b.s" 2>/dev/null
  "$CLANG" --target=aarch64-none-elf -march=armv8.5-a -c "$ELF_DIR/$b.s" -o "$ELF_DIR/$b.o.tmp" \
    && mv "$ELF_DIR/$b.o.tmp" "$ELF_DIR/$b.o" || echo "FAIL $b"
}
export -f one
ls out/lift/code_*.s out/lift/guest_modules_synth.s | xargs -P "$JOBS" -I{} bash -c 'one {}'
echo "objetos: $(ls "$ELF_DIR"/*.o | wc -l) / $(ls out/lift/code_*.s out/lift/guest_modules_synth.s | wc -l)"
