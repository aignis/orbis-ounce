#!/usr/bin/env python3
"""Extract one function verbatim from the lifted corpus, so a test can link only it.

Linking a whole chunk drags in every other function and their shim references, which
forces either stub tables or `--unresolved-symbols=ignore-all`. Neither is acceptable as
evidence that the game's own code ran. This tool cuts the exact lines of one function
(from its label to the next `.globl`, which is how the emitter separates them) and writes
a standalone assembly file with the source location in a comment.

Usage:
    python tools/extract_fn.py out/lift 0x423d0 out/fn_423d0.s
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

LABEL_RE = re.compile(r"^_fn_0x([0-9a-f]+):")
GLOBL_RE = re.compile(r"^\.globl\b")


def extract(corpus: Path, addr: str, out: Path) -> tuple[Path, int]:
    addr = addr.lower().removeprefix("0x")
    for s in sorted(corpus.glob("*.s")):
        lines = s.read_text(encoding="utf-8", errors="replace").splitlines()
        for i, line in enumerate(lines):
            m = LABEL_RE.match(line)
            if not m or m.group(1) != addr:
                continue
            body = [line]
            for nxt in lines[i + 1:]:
                if GLOBL_RE.match(nxt) or LABEL_RE.match(nxt):
                    break
                body.append(nxt)
            header = [
                f"// extracted verbatim from {s.name}:{i + 1} by tools/extract_fn.py",
                f"// function _fn_0x{addr} - unmodified lifted output",
                "",
                "\t.text",
                f"\t.globl _fn_0x{addr}",
            ]
            out.write_text("\n".join(header + body) + "\n", encoding="utf-8")
            return s, len(body)
    raise SystemExit(f"function 0x{addr} not found in {corpus}")


def main(argv: list[str]) -> int:
    if len(argv) < 4:
        print(__doc__)
        return 2
    src, count = extract(Path(argv[1]), argv[2], Path(argv[3]))
    print(f"fn_0x{argv[2]}: {count} lines from {src.name} -> {argv[3]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
