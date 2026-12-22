#!/usr/bin/env python3
"""Rebuild a canonical ELF from a PS4 SELF container.

A PS4 SELF is not a thin header over an ELF: the container stores the segments in its
own *block table* (``self_segment_header`` entries, 32 bytes each, right after the
32-byte ``self_header``), and the embedded ELF program headers keep the *nominal*
packed layout. Those two disagree for real titles, so the naive "strip the SELF
header" trick produces a file whose ``p_offset`` point at the wrong bytes.

This tool rebuilds the file the way a loader expects to see it:

1. parse the SELF header and its block table;
2. match every data-bearing block to the program header with the same ``p_filesz``;
3. write each block's bytes at the offset that program header declares;
4. verify by re-reading the result and checking that the SCE dynamic table is where
   ``PT_DYNAMIC`` says it is.

Blocks that match no program header are reported; segments whose bytes come from a
larger matched block (``PT_TLS``, ``PT_SCE_PROCPARAM``, ``PT_GNU_EH_FRAME``,
``PT_DYNAMIC`` inside ``PT_SCE_DYNLIBDATA``, ...) are covered automatically.

Usage:
    python tools/extract_self.py <game.elf> <out.elf> [--json]
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

SELF_MAGIC = 0x1D3D154F
PT_NAMES = {0x1: "PT_LOAD", 0x2: "PT_DYNAMIC", 0x3: "PT_INTERP", 0x7: "PT_TLS",
            0x60000000: "PT_SCE_RELA", 0x61000000: "PT_SCE_DYNLIBDATA",
            0x61000001: "PT_SCE_PROCPARAM", 0x61000002: "PT_SCE_MODULE_PARAM",
            0x61000010: "PT_SCE_RELRO", 0x6474E550: "PT_GNU_EH_FRAME",
            0x6FFFFF00: "PT_SCE_COMMENT", 0x6FFFFF01: "PT_SCE_LIBVERSION"}


@dataclass
class Block:
    idx: int
    flags: int
    file_offset: int
    file_size: int
    mem_size: int


@dataclass
class Phdr:
    idx: int
    p_type: int
    p_offset: int
    p_vaddr: int
    p_filesz: int
    p_memsz: int


@dataclass
class Result:
    source: str = ""
    output: str = ""
    self_header: dict = field(default_factory=dict)
    blocks: list[Block] = field(default_factory=list)
    phdrs: list[Phdr] = field(default_factory=list)
    matches: list[dict] = field(default_factory=list)
    unmatched_blocks: list[int] = field(default_factory=list)
    unmatched_phdrs: list[int] = field(default_factory=list)
    output_size: int = 0
    dynamic_ok: bool = False
    dynamic_offset: int = 0
    warnings: list[str] = field(default_factory=list)


def parse_self(data: bytes) -> tuple[dict, list[Block], int]:
    (magic, version, mode, endian, attributes, category, program_type, _pad1,
     header_size, meta_size, file_size, _pad2, seg_count, unknown1a,
     _pad3) = struct.unpack_from("<IBBBBBBHHHIIHHI", data, 0)
    if magic != SELF_MAGIC:
        raise ValueError("not a PS4 SELF (bad magic)")
    blocks = []
    for i in range(seg_count):
        flags, foff, fsize, msize = struct.unpack_from("<QQQQ", data, 0x20 + i * 32)
        blocks.append(Block(i, flags, foff, fsize, msize))
    header = {
        "magic": hex(magic), "version": version, "mode": mode, "endian": endian,
        "category": category, "program_type": program_type,
        "header_size": hex(header_size), "meta_size": hex(meta_size),
        "declared_file_size": hex(file_size), "segment_count": seg_count,
        "unknown1a": hex(unknown1a),
    }
    return header, blocks, file_size


def parse_phdrs(elf: bytes) -> list[Phdr]:
    phoff = struct.unpack_from("<Q", elf, 32)[0]
    phentsize, phnum = struct.unpack_from("<HH", elf, 54)
    out = []
    for i in range(phnum):
        t, _fl, po, va, _pa, fs, ms, _al = struct.unpack_from(
            "<IIQQQQQQ", elf, phoff + i * phentsize)
        out.append(Phdr(i, t, po, va, fs, ms))
    return out


def extract(src: Path, dst: Path) -> Result:
    data = src.read_bytes()
    res = Result(source=str(src), output=str(dst))
    header, blocks, declared_size = parse_self(data)
    res.self_header, res.blocks = header, blocks

    elf_off = data.find(b"\x7fELF")
    if elf_off < 0:
        raise ValueError("no embedded ELF header")
    elf = data[elf_off:]
    phdrs = parse_phdrs(elf)
    res.phdrs = phdrs

    # match blocks to program headers by exact file size (data-bearing segments)
    used_ph: set[int] = set()
    assignments: list[tuple[Block, Phdr]] = []
    for b in blocks:
        if not b.file_size:
            continue
        cand = [p for p in phdrs if p.p_filesz == b.file_size and p.idx not in used_ph]
        if cand:
            p = cand[0]
            used_ph.add(p.idx)
            assignments.append((b, p))
            res.matches.append({"block": b.idx, "phdr": p.idx,
                                "type": PT_NAMES.get(p.p_type, hex(p.p_type)),
                                "offset": hex(p.p_offset), "size": hex(p.p_filesz)})
        else:
            res.unmatched_blocks.append(b.idx)
    for p in phdrs:
        if p.p_filesz and p.idx not in used_ph:
            res.unmatched_phdrs.append(p.idx)

    out_size = max([p.p_offset + p.p_filesz for p in phdrs] + [declared_size & 0xFFFFFFFF])
    buf = bytearray(out_size)
    # ELF header + program headers first, then the matched segment bytes.
    phoff = struct.unpack_from("<Q", elf, 32)[0]
    phentsize, phnum = struct.unpack_from("<HH", elf, 54)
    hdr_len = phoff + phnum * phentsize
    buf[0:hdr_len] = elf[0:hdr_len]
    for b, p in assignments:
        buf[p.p_offset: p.p_offset + b.file_size] = data[b.file_offset: b.file_offset + b.file_size]
    dst.write_bytes(buf)
    res.output_size = len(buf)

    # verification: PT_DYNAMIC must now hold the SCE dynamic table at its p_offset
    dyn = next((p for p in phdrs if p.p_type == 2), None)
    if dyn:
        start = dyn.p_offset
        tags = [struct.unpack_from("<q", buf, start + i * 16)[0] for i in range(6)]
        # a valid SCE dynamic table starts with a plausible tag run
        ok = all(0 <= t <= 0x40 or 0x60000000 <= t <= 0x7FFFFFFF for t in tags[:4])
        res.dynamic_ok = ok
        res.dynamic_offset = start
        if not ok:
            res.warnings.append(
                f"PT_DYNAMIC at 0x{start:x} does not look like a tag run: {[hex(t) for t in tags]}"
            )
    for b in res.unmatched_blocks:
        res.warnings.append(f"SELF block {b} has no program header of the same size")
    for p in res.unmatched_phdrs:
        res.warnings.append(
            f"program header {p} ({PT_NAMES.get(phdrs[p].p_type, hex(phdrs[p].p_type))}) "
            f"0x{phdrs[p].p_filesz:x} bytes not backed by a SELF block"
        )
    return res


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Rebuild a canonical ELF from a PS4 SELF")
    ap.add_argument("self_exe")
    ap.add_argument("out")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    res = extract(Path(args.self_exe), Path(args.out))
    if args.json:
        print(json.dumps({
            "source": res.source, "output": res.output, "self": res.self_header,
            "output_size": res.output_size, "dynamic_ok": res.dynamic_ok,
            "dynamic_offset": hex(res.dynamic_offset),
            "matches": res.matches, "unmatched_blocks": res.unmatched_blocks,
            "unmatched_phdrs": res.unmatched_phdrs, "warnings": res.warnings,
        }, indent=2))
        return 0 if res.dynamic_ok else 2

    print(f"source        : {res.source}")
    print(f"output        : {res.output} ({res.output_size} bytes)")
    print(f"SELF          : {res.self_header}")
    print("block -> program header:")
    for m in res.matches:
        print(f"  block {m['block']:2d} -> PH{m['phdr']:2d} {m['type']:18s} "
              f"@0x{m['offset'][2:]:<8s} {m['size']}")
    print(f"PT_DYNAMIC    : @0x{res.dynamic_offset:x} looks valid = {res.dynamic_ok}")
    if res.warnings:
        print("warnings:")
        for w in res.warnings:
            print(f"  ! {w}")
    return 0 if res.dynamic_ok else 2


if __name__ == "__main__":
    sys.exit(main())
