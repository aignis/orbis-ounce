#!/bin/bash
# Lifter differential test on Windows + QEMU (P-D37). Port of PS4Recomp
# cmd/lifter-difftest-asm/run.sh, which needs macOS + Rosetta 2:
#   native x86-64: real CPU (Windows), tools/difftest/native_win.c
#   lifted arm64:  QEMU virt bare metal,  tools/difftest/asm_bare.c (results by semihosting)
#
#   bash tools/difftest/run.sh [listing.txt] [max-per-op]
# Default listing: every instruction the recompiler lifted for ME1 (out/lift/code_*.s).
# Generator: C:/src/PS4Recomp/cmd/lifter-difftest-me1 (upstream generator with the scratch at
# 0x60000000). Rebuild it after changing the lifter: go build -o out/difftest-gen.exe ./cmd/lifter-difftest-me1
set -e
cd "$(dirname "$0")/../.."
OUT=out/difftest
CLANG="/c/Program Files/LLVM/bin/clang.exe"
QEMU="/c/Program Files/qemu/qemu-system-aarch64.exe"
mkdir -p $OUT
(cd /c/src/PS4Recomp && go build -o "$OLDPWD/out/difftest-gen.exe" ./cmd/lifter-difftest-me1)
DIS=${1:-$OUT/listing.txt}
if [ ! -s "$DIS" ]; then
  grep -h '^    // 0x' out/lift/code_*.s | sed -E 's|^    // 0x([0-9a-f]+): |\1: |' > "$DIS"
fi
./out/difftest-gen.exe -image out/lift/guest_image.bin -dis "$DIS" -out $OUT -max-per-op ${2:-40} | tail -1
python tools/difftest/fix_native.py $OUT/native_tests.s $OUT/native_tests_win.s
"$CLANG" -O1 -w -Itools/difftest tools/difftest/native_win.c $OUT/native_tests_win.s -o $OUT/native_dt.exe
./$OUT/native_dt.exe $OUT/native.bin
python tools/macho_asm_to_elf.py $OUT/asm_tests.s $OUT/asm_tests_elf.s > /dev/null
"$CLANG" --target=aarch64-none-elf -march=armv8.5-a -nostdlib -ffreestanding -fno-builtin -O1 -w \
  -Itools/difftest/bare_inc -Itools/difftest -fuse-ld=lld -Wl,-Ttext=0x40080000 -Wl,-e,_start \
  tools/difftest/asm_bare.c $OUT/asm_tests_elf.s -o $OUT/asm_dt.elf
rm -f $OUT/asm.bin
timeout 1800 "$QEMU" -M virt -cpu max -m 1024 -nographic -semihosting-config enable=on,target=native \
  -kernel $OUT/asm_dt.elf | tail -1
python tools/difftest/compare.py $OUT/native.bin $OUT/asm.bin $OUT/tests.txt --real-x86 --summary $OUT/summary.md \
  > $OUT/compare.txt 2>&1 || true
grep "^FAIL" $OUT/compare.txt | cut -c1-120
tail -1 $OUT/compare.txt
