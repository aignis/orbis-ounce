#!/usr/bin/env python3
"""Build a guest-memory image for one cooked shader so it can be recompiled offline.

A PS4 vertex shader binary is [main GCN code][fetch shader][usage data][OrbShdr footer]:
the recompiler follows the shader's `s_swappc` into the fetch shader, which it reads from
guest memory. gcn_probe's `-mem` mode takes a memory image plus a base address and installs
the read_guest callback, so this tool lays out the image and reports the arguments to use.

Usage:
    python tools/gcn_make_mem.py <package.xxx> --stage vs --index 0 --out out/gcn_mem
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ue3_pkg import parse_exports, parse_header  # noqa: E402

SIGNATURE = b"OrbShdr"
GCN_END = 0xBF810000
STAGE_TYPE = {"ps": 0, "vs": 1, "gs": 2, "es": 3, "hs": 4, "ls": 5, "cs": 6}
FOOTER_SIZE = 28
BASE = 0x10000000


def ends_before(buf: bytes, footer: int, limit: int = 0x40000) -> list[int]:
    """Offsets (exclusive ends) of the s_endpgm words before `footer`, nearest first."""
    out = []
    for b in range(footer - 4, max(0, footer - limit), -4):
        if struct.unpack_from("<I", buf, b)[0] == GCN_END:
            out.append(b + 4)
            if len(out) >= 4:
                break
    return out


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("package")
    ap.add_argument("--stage", default="vs")
    ap.add_argument("--index", type=int, default=0, help="which shader of that stage")
    ap.add_argument("--out", default="out/gcn_mem")
    args = ap.parse_args(argv[1:])

    data = Path(args.package).read_bytes()
    hdr = parse_header(data)
    exp = parse_exports(data, hdr)[0]
    buf = data[exp["offset"] : exp["offset"] + exp["size"]]
    buf = buf[: len(buf) - (len(buf) % 4)]

    stage_type = STAGE_TYPE[args.stage]
    seen = 0
    pos = 0
    while True:
        f = buf.find(SIGNATURE, pos)
        if f < 0:
            raise SystemExit("no footer found")
        pos = f + 1
        word = struct.unpack_from("<I", buf, f + 8)[0]
        if ((word >> 2) & 0xF) != stage_type:
            continue
        length = (word >> 8) & 0xFFFFFF
        if not (64 <= length <= 0x20000):
            continue
        if seen < args.index:
            seen += 1
            continue
        break

    ends = ends_before(buf, f)
    if not ends:
        raise SystemExit("no s_endpgm before the footer")
    main_end = ends[1] if len(ends) > 1 else ends[0]
    main_start = main_end - length
    if main_start < 0:
        raise SystemExit("negative code start")
    image = buf[main_start : f + FOOTER_SIZE]

    outdir = Path(args.out)
    outdir.mkdir(parents=True, exist_ok=True)
    path = outdir / f"mem_{args.stage}_{args.index}.bin"
    path.write_bytes(image)
    print(f"stage={args.stage} index={args.index} footer@{f} length={length}")
    print(f"main code: [0x{main_start:x},0x{main_end:x})  fetch ends at: {[hex(e) for e in ends[:3]]}")
    print(f"image: {path} ({len(image)} bytes)")
    print(f"probe args: -mem -addr 0x{BASE:x} -stage {args.stage} -f {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
