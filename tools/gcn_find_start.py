#!/usr/bin/env python3
"""Find the real code start of a cooked shader by letting the GCN decoder decide.

`length` in the OrbShdr footer does not line up with the nearest s_endpgm on every shader
(vertex shaders carry a fetch shader after the main program), so instead of guessing: try
aligned start candidates around the computed one, build a memory image for each, and keep the
one the recompiler accepts. Reports whether it fully compiled or how far it got.

Usage:
    python tools/gcn_find_start.py <package.xxx> --stage vs --index 0 [--radius 256]
"""

from __future__ import annotations

import argparse
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ue3_pkg import parse_exports, parse_header  # noqa: E402

SIGNATURE = b"OrbShdr"
GCN_END = 0xBF810000
STAGE_TYPE = {"ps": 0, "vs": 1, "gs": 2, "es": 3, "hs": 4, "ls": 5, "cs": 6}
FOOTER_SIZE = 28
BASE = 0x10000000


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("package")
    ap.add_argument("--stage", default="vs")
    ap.add_argument("--index", type=int, default=0)
    ap.add_argument("--radius", type=int, default=256)
    ap.add_argument("--probe", default="out/gcn_probe.exe")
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
            raise SystemExit("no footer")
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

    ends = []
    for b in range(f - 4, max(0, f - 0x40000), -4):
        if struct.unpack_from("<I", buf, b)[0] == GCN_END:
            ends.append(b + 4)
            if len(ends) >= 3:
                break

    outdir = Path(args.out)
    outdir.mkdir(parents=True, exist_ok=True)
    best = None
    attempts = 0
    for end in ends:
        guess = end - length
        for delta in range(-args.radius, args.radius + 1, 4):
            start = guess + delta
            if start < 0 or start + 4 > len(buf):
                continue
            image = buf[start : f + FOOTER_SIZE]
            attempts += 1
            path = outdir / "cand.bin"
            path.write_bytes(image)
            r = subprocess.run(
                [args.probe, "-mem", "-addr", hex(BASE), "-stage", args.stage, "-f", str(path),
                 "-o", str(outdir / "cand.spv")],
                capture_output=True,
                text=True,
            )
            if "SPIR-V:" in r.stdout:
                words = [l for l in r.stdout.splitlines() if "SPIR-V:" in l][0]
                print(f"OK start=0x{start:x} (end=0x{end:x}, delta={delta:+d}) {words}")
                return 0
            # Track the farthest progress: a semantic error means decoding succeeded.
            msg = r.stdout + r.stderr
            if "decode.cpp" not in msg and "status=-3" in msg:
                best = (start, end, delta, [l for l in msg.splitlines() if "Assertion" in l or "failed" in l][:1])
    print(f"sin compilación completa tras {attempts} intentos")
    if best:
        print(f"mejor progreso: start=0x{best[0]:x} end=0x{best[1]:x} delta={best[2]:+d} err={best[3]}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
