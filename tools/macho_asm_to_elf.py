#!/usr/bin/env python3
"""Rewrite the lifter's Mach-O flavoured ARM64 assembly into ELF (GNU) syntax.

PS4Recomp's emitter targets Apple: ``.section __TEXT,__recomp_guest``, ``symbol@PAGE`` /
``symbol@PAGEOFF``. The Switch 2 / QEMU toolchain is ``aarch64-none-elf`` (ELF), so the
output is rewritten before it can be assembled.

Rewrites:
    .section __TEXT,<...>                ->  .section .text / .rodata / .data
    adrp x, sym@PAGE                     ->  adrp x, sym
    add  x, x, sym@PAGEOFF               ->  add  x, x, :lo12:sym
    .subsections_via_symbols etc.        ->  removed
    128-bit register accesses            ->  split into two 64-bit accesses (see below)

Why the split: x86 SSE allows unaligned 16-byte loads/stores. This target faults on them
even with SCTLR.A=0 (verified on QEMU 11.1 with cortex-a72/a76/a710, neoverse-n1 and max;
bare metal with the MMU off treats memory as Device, where unaligned accesses are
UNPREDICTABLE). `q<i>` is `d<2i>` (low 64 bits) plus `d<2i+1>` (high 64 bits), so one
16-byte access becomes two 8-byte accesses at addr and addr+8.

Usage:
    python tools/macho_asm_to_elf.py <in.s> <out.s>
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

SECTION_MAP = {
    "__TEXT,__recomp_guest,regular,pure_instructions": ".text",
    "__TEXT,__text,regular,pure_instructions": ".text",
    "__TEXT,__const": ".rodata",
    "__TEXT,__cstring,cstring_literals": ".rodata",
    "__DATA,__data": ".data",
    "__DATA,__bss": ".bss",
}

DROP_DIRECTIVES = (
    ".subsections_via_symbols",
    ".build_version",
    ".macosx_version_min",
    ".private_extern",
    ".no_dead_strip",
)

_PAGE = re.compile(r"(\\?)([A-Za-z_.$][\w.$]*)@PAGE\b")
_PAGEOFF = re.compile(r"(\\?)([A-Za-z_.$][\w.$]*)@PAGEOFF\b")
_GOTPAGE = re.compile(r"([A-Za-z_.$][\w.$]*)@GOTPAGE\b")
_GOTPAGEOFF = re.compile(r"([A-Za-z_.$][\w.$]*)@GOTPAGEOFF\b")

# ldr/str q<reg>, [ ... ] with an optional trailing comment
import os as _os
# WARNING (P-D37): do not enable. On AArch64 d<n> is the low half of v<n>; q<i> is NOT
# d<2i>:d<2i+1> (that is AArch32 NEON), so this split loads/stores the wrong registers.
SPLIT_Q = _os.environ.get("SPLIT_Q", "0") == "1"
_Q_ACCESS = re.compile(
    r"^(\s*)(ldr|str)(\s+)q(\d+),(\s*)\[(.+?)\]\s*(!?)\s*(//.*)?$"
)


def split_q_access(line: str) -> list[str] | None:
    m = _Q_ACCESS.match(line)
    if not m:
        return None
    indent, op, sp1, reg, sp2, inner, bang, comment = m.groups()
    if bang:  # pre/post-index forms are not emitted for q registers
        return None
    tail = ("  " + comment) if comment else ""
    q = int(reg)
    lo, hi = q * 2, q * 2 + 1
    parts = [p.strip() for p in inner.split(",")]
    base = parts[0]

    if len(parts) == 1:
        return [f"{indent}{op}{sp1}d{lo},{sp2}[{base}]{tail}",
                f"{indent}{op}{sp1}d{hi},{sp2}[{base}, #8]"]

    off = parts[1]
    if off.startswith("#"):
        try:
            bumped = f"#{int(off[1:], 0) + 8:#x}"
        except ValueError:
            bumped = off
        return [f"{indent}{op}{sp1}d{lo},{sp2}[{base}, {off}]{tail}",
                f"{indent}{op}{sp1}d{hi},{sp2}[{base}, {bumped}]"]

    shift = ""
    if len(parts) >= 3 and "lsl" in parts[2]:
        shift = ", " + parts[2]
    first = f"{indent}{op}{sp1}d{lo},{sp2}[{base}, {off}{shift}]{tail}"
    if shift:
        prep = [f"{indent}lsl  x17, {off}{shift}"]
    else:
        prep = [f"{indent}mov  x17, {off}"]
    return prep + [first,
                   f"{indent}add  x17, x17, #8",
                   f"{indent}{op}{sp1}d{hi},{sp2}[{base}, x17]"]


def convert_line(line: str) -> str | None:
    stripped = line.strip()
    # The Switch EL0 clock is the physical counter (libnx armGetSystemTick).
    # PS4Recomp emits CNTVCT for guest RDTSC; use the shared ELF corpus clock.
    if re.match(r"^mrs\s+x\d+,\s*cntvct_el0\b", stripped, re.IGNORECASE):
        line = re.sub(r"\bcntvct_el0\b", "cntpct_el0", line, flags=re.IGNORECASE)
        stripped = line.strip()
    for directive in DROP_DIRECTIVES:
        if stripped.startswith(directive):
            return None
    if stripped.startswith(".section "):
        rest = stripped[len(".section "):].strip()
        target = SECTION_MAP.get(rest)
        if target:
            return f"\t.section {target}\n"
        return f"\t.section {rest.split(',')[0]}\n"
    if SPLIT_Q and stripped.startswith(("ldr", "str")) and re.search(r"\bq\d+,", stripped):
        pieces = split_q_access(line)
        if pieces is not None:
            return "\n".join(pieces) + "\n"
    line = _PAGEOFF.sub(r":lo12:\1\2", line)
    line = _GOTPAGEOFF.sub(r":got_lo12:\1", line)
    line = _PAGE.sub(r"\1\2", line)
    line = _GOTPAGE.sub(r":got:\1", line)
    return line


def convert(src: Path, dst: Path) -> tuple[int, int, int]:
    kept = dropped = split = 0
    out_lines: list[str] = []
    with src.open(encoding="utf-8", errors="replace") as fh:
        for line in fh:
            new = convert_line(line)
            if new is None:
                dropped += 1
                continue
            if new.count("\n") > 1:
                split += 1
            out_lines.append(new)
            kept += 1
    dst.write_text("".join(out_lines), encoding="utf-8")
    return kept, dropped, split


def main(argv: list[str]) -> int:
    if len(argv) < 3:
        print(__doc__)
        return 2
    kept, dropped, split = convert(Path(argv[1]), Path(argv[2]))
    print(f"{argv[1]} -> {argv[2]}: {kept} lines, {split} q-accesses split, "
          f"{dropped} Mach-O directives dropped")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
