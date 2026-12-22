#!/usr/bin/env python3
"""Build the guest memory image of a PS4 executable and apply its relocations.

This is the reference for the loader that will run on the console: it answers the
question that decides how much HLE work there is per executable.

    of the ~380k relocations, how many are R_X86_64_RELATIVE (self-relative, need no
    symbol at all) and how many are symbol-based (need NID resolution -> HLE)?

Input: a canonical ELF produced by tools/extract_self.py (or the SELF itself).
Output: stats + optional dumped image, JSON summary.

Usage:
    python tools/reloc_image.py out/ME1.canonical.elf --json out/reloc_ME1.json [--dump out/ME1.image]
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from ps4elf import PS4Executable  # noqa: E402

REL_SIZE = 24
SYM_SIZE = 24

REL_TYPES = {
    0: "R_X86_64_NONE",
    1: "R_X86_64_64",
    6: "R_X86_64_GLOB_DAT",
    7: "R_X86_64_JUMP_SLOT",
    8: "R_X86_64_RELATIVE",
    16: "R_X86_64_DTPMOD64",
    17: "R_X86_64_DTPOFF64",
    18: "R_X86_64_TPOFF64",
}

SYMBOL_BASED = {1, 6, 7, 16, 17, 18}


def image_layout(exe: PS4Executable) -> tuple[int, list[tuple[int, int, int]]]:
    """Return (image_size, [(vaddr, file_offset, size)]) for the loadable segments."""
    segs: list[tuple[int, int, int]] = []
    size = 0
    for s in exe.rep.segments:
        if s.p_type != 0x1 or not s.p_memsz:
            continue
        segs.append((s.p_vaddr, s.p_offset, s.p_filesz))
        size = max(size, s.p_vaddr + s.p_memsz)
    return size, segs


def looks_like_rela(data: bytes, off: int, size: int, image_size: int) -> bool:
    n = min(size // REL_SIZE, 32)
    if n < 4:
        return False
    good = 0
    for i in range(n):
        try:
            rel_off, rel_info, _addend = struct.unpack_from("<QQq", data, off + i * REL_SIZE)
        except struct.error:
            return False
        rtype = rel_info & 0xFFFFFFFF
        if rel_off < image_size and rtype in REL_TYPES:
            good += 1
    return good / n > 0.9


def build(exe: PS4Executable) -> tuple[bytearray, dict]:
    data = exe.data
    tags = exe._dyn_tags()
    image_size, segs = image_layout(exe)
    image = bytearray(image_size)

    for vaddr, foff, fsz in segs:
        chunk = data[foff: foff + fsz]
        image[vaddr: vaddr + len(chunk)] = chunk

    stats: dict = {
        "image_size": image_size,
        "segments": len(segs),
        "rela_total": 0,
        "by_type": {},
        "symbol_based": 0,
        "relative_applied": 0,
        "top_symbols": [],
        "warnings": [],
    }

    rela_ptr = (tags.get("SCE_RELA") or [None])[0]
    rela_sz = (tags.get("SCE_RELASZ") or [0])[0]

    def sym_name(index: int) -> str:
        return exe.symbol_name(index)

    counts: Counter[str] = Counter()
    per_symbol: Counter[str] = Counter()

    if rela_ptr and rela_sz:
        candidates = [rela_ptr]
        for b in exe.rep.blocks:
            if b.file_size and 0 <= rela_ptr < b.file_size:
                candidates.append(b.file_offset + rela_ptr)
        for s in exe.rep.segments:
            if s.p_filesz and 0 <= rela_ptr < s.p_filesz:
                candidates.append(s.p_offset + rela_ptr)
        off = next(
            (c for c in candidates if c + 16 <= len(data) and looks_like_rela(data, c, rela_sz, image_size)),
            None,
        )
        if off is None:
            stats["warnings"].append(f"cannot locate RELA table (ptr 0x{rela_ptr:x}, size 0x{rela_sz:x})")
        else:
            n = rela_sz // REL_SIZE
            stats["rela_total"] = n
            for i in range(n):
                rel_off, rel_info, addend = struct.unpack_from("<QQq", data, off + i * REL_SIZE)
                rtype = rel_info & 0xFFFFFFFF
                sym = rel_info >> 32
                counts[REL_TYPES.get(rtype, f"type_{rtype}")] += 1
                if rtype in SYMBOL_BASED:
                    per_symbol[f"{sym_name(sym)}"] += 1
                elif rtype == 8:
                    if rel_off + 8 <= image_size:
                        struct.pack_into("<Q", image, rel_off, addend & 0xFFFFFFFFFFFFFFFF)
                        stats["relative_applied"] += 1
            stats["by_type"] = dict(counts)
            stats["symbol_based"] = sum(
                v for name, v in counts.items()
                if name in {REL_TYPES[t] for t in SYMBOL_BASED}
            )
            stats["top_symbols"] = [{"symbol": k, "count": v} for k, v in per_symbol.most_common(20)]

    jmprel_sz = (tags.get("SCE_PLTRELSZ") or [0])[0]
    stats["jmprel_total"] = jmprel_sz // REL_SIZE if jmprel_sz else 0
    return image, stats


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Build PS4 guest image and apply relocations")
    ap.add_argument("elf")
    ap.add_argument("--json")
    ap.add_argument("--dump", help="write the relocated image to this file")
    args = ap.parse_args(argv)

    exe = PS4Executable(args.elf)
    image, stats = build(exe)

    if args.dump:
        Path(args.dump).write_bytes(image)
        stats["dumped"] = args.dump
    if args.json:
        Path(args.json).write_text(json.dumps(stats, indent=2), encoding="utf-8")

    print(f"image size      : {stats['image_size']} bytes ({stats['image_size'] / 1e6:.1f} MB)")
    print(f"loadable segs   : {stats['segments']}")
    print(f"relocations     : {stats['rela_total']} RELA + {stats['jmprel_total']} JUMPREL")
    print(f"  applied       : {stats['relative_applied']} R_X86_64_RELATIVE (self-relative, no symbols)")
    print(f"  symbol-based  : {stats['symbol_based']} (need NID resolution)")
    for name, count in sorted(stats["by_type"].items(), key=lambda kv: -kv[1]):
        print(f"    {name:22s} {count}")
    if stats["top_symbols"]:
        print("  top symbols:")
        for row in stats["top_symbols"][:10]:
            print(f"    {row['symbol']:14s} {row['count']}")
    for w in stats["warnings"]:
        print(f"  ! {w}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
