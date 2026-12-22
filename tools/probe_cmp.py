#!/usr/bin/env python3
"""Insert deterministic diagnostic probes before every canary compare in one function.

The stack-canary failure of `_fn_0x2c9c0` happens at an epilogue `cmp x19, x16`
(RAX vs [RBP-0x10]). A debugger session was flaky, so this writes the compared values into
reserved guest memory instead, without touching guest registers or flags:

    movz x17, #0x0300, lsl #16   ; 0x03000000
    movk x17, #<slot>            ; slot = 0x1000 + 0x10 * probe_index
    str  x19, [x28, x17]         ; left  operand
    add  x17, x17, #8            ; ADD without S: flags untouched
    str  x16, [x28, x17]         ; right operand

x17 is guest scratch; `str`/`add` do not modify NZCV. Each probe gets its own slot so two
compares in the same function stay distinguishable (0x03001000, 0x03001010, ...).

Usage:
    python tools/probe_cmp.py <in.s> <out.s> [-fn 2c9c0]
"""

from __future__ import annotations

import re
import sys
from pathlib import Path


def main(argv: list[str]) -> int:
    if len(argv) < 3:
        print(__doc__)
        return 2
    src, dst = Path(argv[1]), Path(argv[2])
    func = "2c9c0"
    if "-fn" in argv:
        func = argv[argv.index("-fn") + 1].lower().removeprefix("0x")

    lines = src.read_text(encoding="utf-8", errors="replace").splitlines()
    out: list[str] = []
    inside = False
    inserted = 0
    cmp_re = re.compile(r"^\s*cmp\s+x(19|0),\s*x16\s*$")
    for line in lines:
        m = re.match(r"^_fn_0x([0-9a-f]+):", line)
        if m:
            inside = m.group(1) == func
        if inside and cmp_re.match(line):
            slot = 0x1000 + inserted * 0x10
            out += [
                "    // --- diagnostic probe (tools/probe_cmp.py) ---",
                "    movz x17, #0x0300, lsl #16",
                f"    movk x17, #{slot:#06x}",
                "    str  x19, [x28, x17]",
                "    add  x17, x17, #8",
                "    str  x16, [x28, x17]",
                "    // --- end probe ---",
            ]
            inserted += 1
        out.append(line)

    if inserted == 0:
        print(f"warning: no canary compare found inside _fn_0x{func}", file=sys.stderr)
        return 1
    dst.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"inserted {inserted} probe(s) in {dst.name} (function 0x{func})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
