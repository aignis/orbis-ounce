#!/usr/bin/env python3
"""Inspect and extract a runtime/bare GNM frame capture.

The capture is intentionally a raw guest-memory snapshot, not a host-specific
serialization.  This tool resolves guest addresses in the snapshot, checks the
file layout, and extracts the submitted DCB/CCB streams for a host PM4 player.
"""
from __future__ import annotations

import argparse
import collections
import pathlib
import struct

MAGIC = (0x4631454D, 0x454D4152)  # "ME1FRAME"


class Capture:
    def __init__(self, path: pathlib.Path):
        self.path = path
        self.data = path.read_bytes()
        if len(self.data) < 24:
            raise ValueError("capture is shorter than its header")
        m0, m1, self.version, nsub, nrange, reserved = struct.unpack_from(
            "<6I", self.data, 0
        )
        if (m0, m1) != MAGIC or self.version != 1 or reserved != 0:
            raise ValueError(f"bad ME1FRAME header: {(m0, m1, self.version, reserved)!r}")
        self.submits = [
            struct.unpack_from("<4Q", self.data, 24 + 32 * i)
            for i in range(nsub)
        ]
        off = 24 + 32 * nsub
        self.ranges = []
        for _ in range(nrange):
            addr, size = struct.unpack_from("<2Q", self.data, off)
            off += 16
            if off + size > len(self.data):
                raise ValueError("truncated memory range")
            self.ranges.append((addr, size, off))
            off += size
        if off != len(self.data):
            raise ValueError(f"trailing bytes: {len(self.data) - off}")

    def read(self, addr: int, size: int) -> bytes:
        for base, length, off in self.ranges:
            if base <= addr and addr + size <= base + length:
                p = off + addr - base
                return self.data[p:p + size]
        raise ValueError(f"guest range not captured: {addr:#x}+{size:#x}")

    def stream(self, addr: int, size: int):
        raw = self.read(addr, size)
        if len(raw) % 4:
            raise ValueError("PM4 stream is not dword aligned")
        return struct.unpack(f"<{len(raw) // 4}I", raw)


def pm4_summary(words):
    counts = collections.Counter()
    shaders = []
    color_bases = []
    i = 0
    while i < len(words):
        h = words[i]
        typ = h >> 30
        if typ == 2:
            counts["TYPE2"] += 1
            i += 1
            continue
        if typ != 3:
            counts[f"TYPE{typ}"] += 1
            break
        op = (h >> 8) & 0xff
        n = ((h >> 16) & 0x3fff) + 1
        body = words[i + 1:i + 1 + n]
        if len(body) != n:
            counts["TRUNCATED"] += 1
            break
        counts[f"OP_{op:02x}"] += 1
        # SET_SH_REG: first body dword is register offset, remaining are values.
        if op == 0x76 and body:
            reg = body[0] & 0xffff
            vals = body[1:]
            # SPI_SHADER_PGM_LO_VS = 0x48, SPI_SHADER_PGM_LO_PS = 0x08.
            if reg in (0x48, 0x08):
                if vals:
                    shaders.append((reg, vals[0] << 8))
        # CB_COLOR0_BASE lives in the context register space (SET_CONTEXT_REG,
        # base 0xa000): offset 0x318, address expressed in 256-byte units.
        elif op == 0x69 and body:
            reg = body[0] & 0xffff
            vals = body[1:]
            if reg == 0x318 and vals:
                color_bases.append(vals[0] << 8)
        i += n + 1
    return counts, shaders, color_bases


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("capture", type=pathlib.Path)
    ap.add_argument("--extract-dir", type=pathlib.Path)
    ap.add_argument("--dump-addr", action="append", default=[],
                    help="dump a guest memory range from this address (hex or decimal)")
    ap.add_argument("--dump-size", type=lambda x: int(x, 0), default=0x10000)
    ap.add_argument("--dump-dir", type=pathlib.Path, default=pathlib.Path("out/gnm/frame-dumps"))
    ns = ap.parse_args()
    cap = Capture(ns.capture)
    print(f"capture={cap.path} bytes={len(cap.data)} version={cap.version}")
    print(f"submits={len(cap.submits)} ranges={len(cap.ranges)}")
    for base, size, _ in cap.ranges:
        print(f"range guest={base:#x} size={size:#x}")
    for i, (dcb, dcb_size, ccb, ccb_size) in enumerate(cap.submits):
        print(f"submit[{i}] dcb={dcb:#x}+{dcb_size:#x} ccb={ccb:#x}+{ccb_size:#x}")
        words = cap.stream(dcb, dcb_size)
        counts, shaders, colors = pm4_summary(words)
        draw_ops = ("OP_2d", "OP_27", "OP_35", "OP_24", "OP_25")
        vs_bases = sorted({x for reg, x in shaders if reg == 0x48})
        ps_bases = sorted({x for reg, x in shaders if reg == 0x08})
        print("  pm4=" + " ".join(f"{k}={v}" for k, v in counts.most_common()))
        print("  draws=" + str(sum(counts[op] for op in draw_ops)))
        print("  shader_bases=" + ",".join(f"{x:#x}" for _, x in shaders))
        print("  vs_shader_bases=" + ",".join(f"{x:#x}" for x in vs_bases))
        print("  ps_shader_bases=" + ",".join(f"{x:#x}" for x in ps_bases))
        print("  color_bases=" + ",".join(f"{x:#x}" for x in colors))
        if ns.extract_dir:
            ns.extract_dir.mkdir(parents=True, exist_ok=True)
            (ns.extract_dir / f"submit_{i:03d}_dcb.pm4").write_bytes(cap.read(dcb, dcb_size))
            if ccb and ccb_size:
                (ns.extract_dir / f"submit_{i:03d}_ccb.pm4").write_bytes(cap.read(ccb, ccb_size))
    if ns.dump_addr:
        ns.dump_dir.mkdir(parents=True, exist_ok=True)
        for text_addr in ns.dump_addr:
            addr = int(text_addr, 0)
            data = cap.read(addr, ns.dump_size)
            out = ns.dump_dir / f"guest_{addr:#x}_{ns.dump_size:#x}.bin"
            out.write_bytes(data)
            print(f"dump guest={addr:#x}+{ns.dump_size:#x} -> {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
