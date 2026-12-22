#!/usr/bin/env python3
"""Extract cooked PS4 shaders from a UE3 shader cache using the Orbis footer.

Layout of a PS4 shader blob: [GCN code][BinaryInfo footer]. The footer starts with "OrbShdr"
and carries the code length in dwords (24-bit field), the shader type, a hash and a CRC32
(src/video_core/amdgpu/regs_shader.h, `struct BinaryInfo`):

    u8  signature[7]   "OrbShdr"
    u8  version
    u32 pssl_or_cg:1, cached:1, type:4, source_type:2, length:24
    u8  chunk_usage_base_offset_in_dw, num_input_usage_slots, flags, reserved3
    u64 shader_hash
    u32 crc32

So a footer at offset F means the code is data[F - length*4 : F]. This is far more reliable
than guessing length prefixes.

Usage:
    python tools/gcn_scan.py <package.xxx> [--export 0] [--out out/gcn_blobs] [--limit 20]
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ue3_pkg import parse_exports, parse_header  # noqa: E402

SIGNATURE = b"OrbShdr"
FOOTER_SIZE = 28
STAGE_NAMES = {0: "ps", 1: "vs", 2: "gs", 3: "es", 4: "hs", 5: "ls", 6: "cs"}


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("package")
    ap.add_argument("--export", type=int, default=0)
    ap.add_argument("--out", default="out/gcn_blobs")
    ap.add_argument("--limit", type=int, default=12)
    args = ap.parse_args(argv[1:])

    data = Path(args.package).read_bytes()
    hdr = parse_header(data)
    exp = parse_exports(data, hdr)[args.export]
    start, size = exp["offset"], exp["size"]
    buf = data[start : start + size]
    print(f"export[{args.export}] size={size} offset={start}")

    outdir = Path(args.out)
    outdir.mkdir(parents=True, exist_ok=True)

    found = 0
    written = 0
    pos = 0
    stats: dict[str, int] = {}
    while True:
        f = buf.find(SIGNATURE, pos)
        if f < 0:
            break
        pos = f + 1
        if f + FOOTER_SIZE > len(buf):
            continue
        version = buf[f + 7]
        word = struct.unpack_from("<I", buf, f + 8)[0]
        shader_type = (word >> 2) & 0xF
        length_dw = (word >> 8) & 0xFFFFFF
        if length_dw == 0 or length_dw > 0x20000:
            continue
        # Layout (verified empirically): [GCN code][usage data][OrbShdr footer]. `length` is
        # the code size in BYTES, so the code ends right after the trailing s_endpgm and
        # starts `length` bytes before that end.
        end = None
        for b in range(f - 4, max(0, f - 0x40000), -4):
            if struct.unpack_from("<I", buf, b)[0] == 0xBF810000:
                end = b + 4
                break
        if end is None:
            continue
        code_start = end - length_dw
        if code_start < 0:
            continue
        found += 1
        stage = STAGE_NAMES.get(shader_type, f"t{shader_type}")
        stats[stage] = stats.get(stage, 0) + 1
        if written < args.limit:
            blob = buf[code_start:end]
            name = outdir / f"shader_{written:03d}_{stage}_{length_dw}B.gcn"
            name.write_bytes(blob)
            shash, crc = struct.unpack_from("<QI", buf, f + 16)
            print(
                f"  {name.name}: ver={version} type={stage} dwords={length_dw} "
                f"hash=0x{shash:016x} crc=0x{crc:08x}"
            )
            written += 1

    print(f"footers OrbShdr vÃ¡lidos: {found}  (por etapa: {stats})")
    print(f"escritos {written} shaders en {outdir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
