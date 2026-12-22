#!/usr/bin/env python3
"""Work out where a PS4 shader's GCN code sits relative to its OrbShdr footer.

The footer starts with "OrbShdr" and carries a 24-bit `length`. This tries the plausible
interpretations of it (bytes/dwords, before the footer or before the trailing s_endpgm) and
runs each candidate through gcn_probe, so the correct layout is decided by whether the GCN
decoder accepts it - not by guessing.

Usage:
    python tools/gcn_probe_windows.py <package.xxx> [--stage ps|vs] [--count 3]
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


def find_footer(buf: bytes, stage_type: int, min_len: int = 64, max_len: int = 20000):
    pos = 0
    while True:
        f = buf.find(SIGNATURE, pos)
        if f < 0:
            return None
        pos = f + 1
        word = struct.unpack_from("<I", buf, f + 8)[0]
        stype = (word >> 2) & 0xF
        length = (word >> 8) & 0xFFFFFF
        if stype == stage_type and min_len <= length <= max_len:
            return f, length


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("package")
    ap.add_argument("--stage", default="ps")
    ap.add_argument("--count", type=int, default=3)
    ap.add_argument("--probe", default="out/gcn_probe.exe")
    ap.add_argument("--out", default="out/gcn_try")
    args = ap.parse_args(argv[1:])

    data = Path(args.package).read_bytes()
    hdr = parse_header(data)
    exp = parse_exports(data, hdr)[0]
    buf = data[exp["offset"] : exp["offset"] + exp["size"]]
    buf = buf[: len(buf) - (len(buf) % 4)]

    outdir = Path(args.out)
    outdir.mkdir(parents=True, exist_ok=True)
    found = 0
    pos = 0
    while found < args.count:
        hit = find_footer(buf[pos:], STAGE_TYPE[args.stage])
        if not hit:
            break
        f, length = hit[0] + pos, hit[1]
        pos = f + 1
        end = None
        for b in range(f - 4, max(0, f - 0x40000), -4):
            if struct.unpack_from("<I", buf, b)[0] == GCN_END:
                end = b + 4
                break
        if end is None:
            continue
        found += 1
        print(f"footer@{f} length={length} code_end={end} (gap {f - end} bytes)")
        windows = {
            "bytes_before_footer": (f - length, f),
            "dwords_before_footer": (f - length * 4, f),
            "bytes_before_end": (end - length, end),
            "dwords_before_end": (end - length * 4, end),
        }
        for name, (s, e) in windows.items():
            if s < 0 or e > len(buf):
                print(f"  {name}: fuera de rango")
                continue
            blob = buf[s:e]
            blob = blob[: len(blob) - (len(blob) % 4)]
            if len(blob) < 32:
                continue
            fp = outdir / f"{name}_{found}.gcn"
            fp.write_bytes(blob)
            r = subprocess.run(
                [args.probe, "-f", str(fp), "-stage", args.stage, "-o", str(outdir / "t.spv")],
                capture_output=True,
                text=True,
            )
            first = struct.unpack_from("<I", blob, 0)[0]
            if "SPIR-V:" in r.stdout:
                words = [l for l in r.stdout.splitlines() if "SPIR-V:" in l][0]
                print(f"  {name}: {len(blob)} B first=0x{first:08x} -> OK {words}")
            else:
                err = [l for l in (r.stdout + r.stderr).splitlines() if "failed" in l or "Assertion" in l]
                print(f"  {name}: {len(blob)} B first=0x{first:08x} -> FAIL {err[0][:80] if err else ''}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
