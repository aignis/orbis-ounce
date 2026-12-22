#!/usr/bin/env python3
"""Independently verify an imagepack package against its canonical PS4 ELF.

Uses the Python reader, not the Go loader, and compares the complete image,
imports, TLS metadata and hashes. Run:
    python tools/verify_guest_package.py out/ME1.canonical.elf out/codex-guest/verified
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

from ps4elf import PS4Executable


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValueError(message)


def sha(data: bytes | bytearray) -> str:
    return hashlib.sha256(data).hexdigest()


def verify(source: Path, package: Path) -> dict:
    exe = PS4Executable(str(source))
    data = exe.data
    require(data[:4] == b"\x7fELF", "source must be a canonical ELF")
    manifest = json.loads((package / "manifest.json").read_text(encoding="utf-8"))
    require(manifest["format"] == "me1-sw2.guest-image" and manifest["version"] == 1, "unsupported package format")
    require(manifest["addressing"] == "guest-offset" and manifest["guest_base"] == 0, "wrong address convention")
    require(manifest["source_sha256"] == sha(data), "source hash mismatch")
    require(manifest["entry"] == struct.unpack_from("<Q", data, 24)[0], "entry mismatch")
    segments = [s for s in exe.rep.segments if s.p_type in (1, 0x61000010) and s.p_memsz]
    expected = bytearray(max(s.p_vaddr + s.p_memsz for s in segments))
    for s in segments:
        expected[s.p_vaddr:s.p_vaddr + s.p_filesz] = data[s.p_offset:s.p_offset + s.p_filesz]
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phsize = struct.unpack_from("<H", data, 54)[0]
    layouts = []
    for i, s in enumerate(exe.rep.segments):
        if s in segments:
            flags = struct.unpack_from("<I", data, phoff + i * phsize + 4)[0]
            layouts.append(dict(index=i, type=s.p_type, flags=flags, vaddr=s.p_vaddr,
                                file_size=s.p_filesz, memory_size=s.p_memsz))
    require(layouts == manifest["segments"], "mapped segment metadata mismatch")
    tags = exe._dyn_tags()
    dyn = next(s for s in exe.rep.segments if s.p_type == 0x61000000)
    symbols = exe.symbol_entries()
    imports = []
    relative = internal = 0
    counts = {}
    for ptrtag, sizetag, kind in [("SCE_RELA", "SCE_RELASZ", "reloc64"), ("SCE_JMPREL", "SCE_PLTRELSZ", "jmprel")]:
        size = (tags.get(sizetag) or [0])[0]
        start = dyn.p_offset + (tags.get(ptrtag) or [0])[0]
        counts[kind] = size // 24
        for at in range(start, start + size, 24):
            target, info, addend = struct.unpack_from("<QQq", data, at)
            typ, sym = info & 0xFFFFFFFF, info >> 32
            if typ == 0:
                continue
            if typ == 8:
                value = addend
                relative += 1
            else:
                require(typ in (1, 6, 7), f"unsupported relocation {typ}")
                _, name, shndx, symvalue, _ = symbols[sym]
                if shndx == 0:
                    imports.append(dict(nid=name[:11], name=name, vaddr=target, kind=kind, type=typ, symbol=sym, addend=addend))
                    continue
                value = symvalue + (addend if typ == 1 else 0)
                internal += 1
            struct.pack_into("<Q", expected, target, value & ((1 << 64) - 1))
    actual = (package / "image.bin").read_bytes()
    require(expected == actual, "guest image differs from Python reconstruction")
    require(manifest["image"] == dict(file="image.bin", size=len(actual), sha256=sha(actual)), "image artifact metadata mismatch")
    require(imports == manifest["imports"], "import metadata mismatch")
    require(manifest["relocations"] == dict(rela=counts["reloc64"], jmprel=counts["jmprel"], relative_applied=relative, internal_applied=internal, pending_imports=len(imports)), "relocation counters mismatch")
    tls = next((s for s in exe.rep.segments if s.p_type == 7), None)
    template = (package / "tls.bin").read_bytes()
    if tls:
        require(template == actual[tls.p_vaddr:tls.p_vaddr + tls.p_filesz], "TLS template mismatch")
        index = exe.rep.segments.index(tls)
        alignment = struct.unpack_from("<Q", data, phoff + index * phsize + 48)[0] or 1
        require(manifest["tls"] == dict(template=dict(file="tls.bin", size=len(template), sha256=sha(template)), vaddr=tls.p_vaddr, memory_size=tls.p_memsz, alignment=alignment), "TLS metadata mismatch")
    else:
        require(not template and manifest["tls"] is None, "unexpected TLS template")
    return dict(result="PASS", image_bytes=len(actual), mapped_segments=len(segments), relative_applied=relative,
                pending_imports=len(imports), image_sha256=sha(actual), tls_zero_fill_bytes=tls.p_memsz - tls.p_filesz if tls else 0)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("elf", type=Path)
    ap.add_argument("package", type=Path)
    ap.add_argument("--report", type=Path)
    args = ap.parse_args()
    try:
        report = verify(args.elf, args.package)
    except (ValueError, OSError, KeyError, IndexError, StopIteration, struct.error) as exc:
        ap.exit(1, f"verify_guest_package: {exc}\n")
    text = json.dumps(report, indent=2) + "\n"
    if args.report:
        args.report.write_text(text, encoding="utf-8")
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
