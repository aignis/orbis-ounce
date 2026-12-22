#!/usr/bin/env python3
"""Insert a register probe at the entry of a lifted guest function.

Stores the chosen guest register into a reserved guest slot so the exception handler can
print it. Used to locate where a callee-saved register (R15 here) stops being valid.

Probe at the entry label of `_fn_0x<fn>`:

    movz x18, #0x0300, lsl #16
    movk x18, #<slot>
    str  x15, [x28, x18]

x18 is never touched by guest code (contract: x18 is platform-reserved), so the probe does
not clobber any guest state; `str` does not affect the flags.

Usage:
    python tools/probe_reg.py <in.s> <out.s> -fn 2c1a0 [-reg 15] [-slot 0x3000]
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
    fn = "2c1a0"
    reg = "15"
    slot = 0x3000
    if "-fn" in argv:
        fn = argv[argv.index("-fn") + 1].lower().removeprefix("0x")
    if "-reg" in argv:
        reg = argv[argv.index("-reg") + 1]
    if "-slot" in argv:
        slot = int(argv[argv.index("-slot") + 1], 0)

    lines = src.read_text(encoding="utf-8", errors="replace").splitlines()
    probe = [
        "    // --- entry register probe (tools/probe_reg.py) ---",
        "    movz x18, #0x0300, lsl #16",
        f"    movk x18, #{slot:#06x}",
        f"    str  x{reg}, [x28, x18]",
        "    // --- end probe ---",
    ]
    out: list[str] = []
    done = False
    entry = re.compile(rf"^(\.globl )?_fn_0x0*{fn}:$")
    for line in lines:
        out.append(line)
        if not done and entry.match(line.strip()):
            out.extend(probe)
            done = True
    if not done:
        print(f"error: entry of _fn_0x{fn} not found", file=sys.stderr)
        return 1
    dst.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"probe of x{reg} at _fn_0x{fn} entry -> slot {slot:#x}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
