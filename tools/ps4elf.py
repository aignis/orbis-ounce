#!/usr/bin/env python3
"""PS4 (Orbis) executable reader: SELF block table, SCE dynamic table, imports.

Why this exists: the loader that goes into ``loader/`` needs a verified reference of
*where* the PS4 metadata actually lives. A PS4 SELF is not a thin header over an ELF:
it carries its own block table, and the ELF program headers keep the *nominal* packed
layout, so ``p_offset`` values drift from the real file positions. This module locates
the SCE dynamic table by scoring candidate positions and validates every table it
resolves by content (module names must look like PS4 module names, symbol names like
NIDs).

Structures: shadPS4 ``src/core/loader/elf.h`` (GPL-2.0-or-later).

Usage:
    python tools/ps4elf.py <game.elf> [--json] [--nids] [--modules]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass, field
from pathlib import Path

ELF_MAGIC = b"\x7fELF"
SELF_MAGIC = 0x1D3D154F
EF_SEEK = 0x20  # SELF header size; segment block table starts right after

ET_SCE_DYNEXEC = 0xFE10
ET_SCE_DYNAMIC = 0xFE18

PT_NAMES = {
    0x0: "PT_NULL", 0x1: "PT_LOAD", 0x2: "PT_DYNAMIC", 0x3: "PT_INTERP", 0x4: "PT_NOTE",
    0x7: "PT_TLS", 0x60000000: "PT_SCE_RELA", 0x61000000: "PT_SCE_DYNLIBDATA",
    0x61000001: "PT_SCE_PROCPARAM", 0x61000002: "PT_SCE_MODULE_PARAM",
    0x61000010: "PT_SCE_RELRO", 0x6474E550: "PT_GNU_EH_FRAME",
    0x6FFFFF00: "PT_SCE_COMMENT", 0x6FFFFF01: "PT_SCE_LIBVERSION",
}

# dynamic tags (subset of interest)
DT = {
    "NULL": 0x0, "NEEDED": 0x1, "RELA": 0x7, "FLAGS": 0x1E,
    "INIT_ARRAY": 0x19, "INIT_ARRAYSZ": 0x1B, "FINI_ARRAY": 0x1A, "FINI_ARRAYSZ": 0x1C,
    "SCE_FINGERPRINT": 0x61000007, "SCE_ORIG_FILENAME": 0x61000009,
    "SCE_MODULE_INFO": 0x6100000D, "SCE_NEEDED_MODULE": 0x6100000F,
    "SCE_MODULE_ATTR": 0x61000011, "SCE_EXPORT_LIB": 0x61000013,
    "SCE_IMPORT_LIB": 0x61000015, "SCE_IMPORT_LIB_ATTR": 0x61000019,
    "SCE_HASH": 0x61000025, "SCE_PLTGOT": 0x61000027, "SCE_JMPREL": 0x61000029,
    "SCE_PLTREL": 0x6100002B, "SCE_PLTRELSZ": 0x6100002D, "SCE_RELA": 0x6100002F,
    "SCE_RELASZ": 0x61000031, "SCE_RELAENT": 0x61000033, "SCE_STRTAB": 0x61000035,
    "SCE_STRSZ": 0x61000037, "SCE_SYMTAB": 0x61000039, "SCE_SYMENT": 0x6100003B,
    "SCE_HASHSZ": 0x6100003D, "SCE_SYMTABSZ": 0x6100003F,
}
DT_NAME = {v: k for k, v in DT.items()}

TAG_SET = set(DT.values())
REQUIRED = ("SCE_STRTAB", "SCE_STRSZ", "SCE_SYMTAB", "SCE_SYMTABSZ")
SYM_SIZE = 24
NID_CHARS = set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/-")


def is_nid(s: str) -> bool:
    """PS4 NIDs are 11 characters of a base64-like alphabet, '+' and '-' included."""
    return len(s) == 11 and all(c in NID_CHARS for c in s)
REL_SIZE = 24
DYN_SIZE = 16


@dataclass
class Seg:
    idx: int
    p_type: int
    p_flags: int
    p_offset: int
    p_vaddr: int
    p_filesz: int
    p_memsz: int
    p_align: int

    @property
    def name(self) -> str:
        return PT_NAMES.get(self.p_type, f"0x{self.p_type:x}")


@dataclass
class Block:
    idx: int
    flags: int
    file_offset: int
    file_size: int
    mem_size: int

    @property
    def seg_id(self) -> int:
        return (self.flags >> 20) & 0xFFF


@dataclass
class Report:
    path: str = ""
    sha256: str = ""
    file_size: int = 0
    self_header: dict = field(default_factory=dict)
    blocks: list[Block] = field(default_factory=list)
    elf_offset: int = 0
    e_type: int = 0
    e_machine: int = 0
    e_entry: int = 0
    segments: list[Seg] = field(default_factory=list)
    dyn_offset: int = 0
    dyn_entries: int = 0
    comment: str = ""
    libversion: str = ""
    needed_modules: list[dict] = field(default_factory=list)
    import_libs: list[dict] = field(default_factory=list)
    symbols_total: int = 0
    symbols_defined: int = 0
    nids: list[str] = field(default_factory=list)
    rela_entries: int = 0
    jmprel_entries: int = 0
    warnings: list[str] = field(default_factory=list)

    def counts(self) -> dict:
        return {
            "needed_modules": len(self.needed_modules),
            "import_libs": len(self.import_libs),
            "symbols": self.symbols_total,
            "symbols_defined": self.symbols_defined,
            "nids": len(self.nids),
            "rela_entries": self.rela_entries,
            "jmprel_entries": self.jmprel_entries,
        }


class PS4Executable:
    def __init__(self, path: str | Path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        self.rep = Report(path=str(self.path), sha256=hashlib.sha256(self.data).hexdigest(),
                          file_size=len(self.data))
        self._strtab = 0
        self._strsz = 0
        self._symtab = 0
        self._symsz = 0
        self._parse()

    # ------------------------------------------------------------- SELF/ELF

    def _parse(self) -> None:
        d = self.data
        magic = struct.unpack_from("<I", d, 0)[0] if len(d) >= 4 else 0
        if magic == SELF_MAGIC:
            (magic, version, mode, endian, attributes, category, program_type,
             _pad1, header_size, meta_size, file_size, _pad2, seg_count,
             unknown1a, _pad3) = struct.unpack_from("<IBBBBBBHHHIIHHI", d, 0)
            self.rep.self_header = {
                "format": "SELF", "magic": hex(magic), "version": version, "mode": mode,
                "endian": endian, "category": category, "program_type": program_type,
                "header_size": hex(header_size), "meta_size": hex(meta_size),
                "file_size": hex(file_size), "segment_count": seg_count,
                "unknown1a": hex(unknown1a),
            }
            for i in range(seg_count):
                flags, foff, fsize, msize = struct.unpack_from("<QQQQ", d, EF_SEEK + i * 32)
                self.rep.blocks.append(Block(i, flags, foff, fsize, msize))
        else:
            self.rep.self_header = {"format": "plain-elf"}

        off = d.find(ELF_MAGIC)
        if off < 0:
            raise ValueError("no embedded ELF header")
        self.rep.elf_offset = off
        e = d[off:]
        e_type, e_machine = struct.unpack_from("<HH", e, 16)
        e_entry = struct.unpack_from("<Q", e, 24)[0]
        e_phoff = struct.unpack_from("<Q", e, 32)[0]
        e_phentsize, e_phnum = struct.unpack_from("<HH", e, 54)
        self.rep.e_type, self.rep.e_machine, self.rep.e_entry = e_type, e_machine, e_entry
        for i in range(e_phnum):
            t, fl, po, va, pa, fs, ms, al = struct.unpack_from("<IIQQQQQQ", e, e_phoff + i * e_phentsize)
            self.rep.segments.append(Seg(i, t, fl, po, va, fs, ms, al))

        self._parse_comment()
        self._locate_dynamic()
        self._resolve_tables()
        self._parse_entries()

    def _parse_comment(self) -> None:
        for b in self.rep.blocks:
            if b.file_size in (0x8D9, 0x38) or True:
                pass
        # PT_SCE_COMMENT: small block whose content is "src=... sdk_ver=..."
        for b in self.rep.blocks:
            raw = self.data[b.file_offset: b.file_offset + b.file_size]
            if b"src=" in raw and b"sdk_ver" in raw:
                txt = raw.decode("ascii", "replace").replace("\0", " ")
                self.rep.comment = " ".join(txt.split())
                break

    # ------------------------------------------------------------- dynamic

    def _is_plausible_tag(self, tag: int) -> bool:
        """PS4 dynamic tables mix standard (0..0x40) and SCE (0x61xxxxxx) tags."""
        return 0 <= tag <= 0x40 or 0x60000000 <= tag <= 0x7FFFFFFF

    def _candidate_starts(self) -> list[int]:
        """Positions of SCE_STRTAB qwords, walked back to plausible table starts."""
        needle = struct.pack("<q", DT["SCE_STRTAB"])
        starts: list[int] = []
        p = self.data.find(needle)
        while p >= 0:
            for back in range(0, 0x1400, DYN_SIZE):
                s = p - back
                if s < 0:
                    break
                starts.append(s)
            p = self.data.find(needle, p + 1)
        return starts

    def _score_table(self, start: int) -> tuple[int, int]:
        """Return (score, entry_count) for a candidate dynamic table start."""
        d = self.data
        seen: set[str] = set()
        n = 0
        o = start
        while o + DYN_SIZE <= len(d) and n < 512:
            tag = struct.unpack_from("<q", d, o)[0]
            if tag == 0:
                n += 1
                break
            if not self._is_plausible_tag(tag):
                return (-1, 0)
            seen.add(DT_NAME.get(tag, f"0x{tag:x}"))
            n += 1
            o += DYN_SIZE
        if not all(k in seen for k in REQUIRED):
            return (-1, 0)
        score = 0
        score += 10 * len([k for k in seen if k in ("NEEDED", "SCE_NEEDED_MODULE")])
        score += 5 * len([k for k in seen if k.startswith("SCE_IMPORT_LIB")])
        score += 3 * (n // 32)
        score += 2 * len(seen)
        if n % 8 == 0:  # tables are multiples of 8 entries in practice; weak prior
            score += 1
        return (score, n)

    def _locate_dynamic(self) -> None:
        best = (-1, 0, 0)
        for start in self._candidate_starts():
            score, n = self._score_table(start)
            if score > best[0]:
                best = (score, n, start)
        if best[0] < 0:
            self.rep.warnings.append("SCE dynamic table not found")
            return
        self.rep.dyn_offset, self.rep.dyn_entries = best[2], best[1]

    def _dyn_tags(self) -> dict[str, list[int]]:
        out: dict[str, list[int]] = {}
        o = self.rep.dyn_offset
        for _ in range(self.rep.dyn_entries):
            tag, val = struct.unpack_from("<qQ", self.data, o)
            if tag == 0:
                break
            out.setdefault(DT_NAME.get(tag, f"0x{tag:x}"), []).append(val)
            o += DYN_SIZE
        return out

    def _try_offsets(self, value: int, size: int, validator) -> int | None:
        """Try every plausible interpretation of a table pointer until it validates."""
        cands = [value, value + self.rep.elf_offset]
        for b in self.rep.blocks:
            if b.file_size and b.file_size == size:
                cands.append(b.file_offset)
            if b.file_size and 0 <= value < b.file_size:
                cands.append(b.file_offset + value)
        # plain-ELF rebuilds: the table lives inside some segment, at an offset from it
        for s in self.rep.segments:
            if s.p_filesz and 0 <= value < s.p_filesz:
                cands.append(s.p_offset + value)
            if s.p_filesz and s.p_offset <= value < s.p_offset + s.p_filesz:
                cands.append(value)
        seen = set()
        for c in cands:
            if c in seen or c < 0 or c + min(size, 64) > len(self.data):
                continue
            seen.add(c)
            try:
                if validator(c, size):
                    return c
            except Exception:  # noqa: BLE001 - validator is heuristic
                continue
        return None

    def _valid_strtab(self, off: int, size: int) -> bool:
        blob = self.data[off: off + min(size, 8192)]
        if len(blob) < 32:
            return False
        printable = sum(1 for b in blob if 0x20 <= b <= 0x7E or b == 0)
        strings = blob.count(b"lib") + blob.count(b".prx") + blob.count(b"#")
        return printable / len(blob) > 0.95 and strings >= 2

    def _valid_symtab(self, off: int, size: int) -> bool:
        if size < SYM_SIZE * 4:
            return False
        n = min(16, size // SYM_SIZE)
        return self._symtab_score(off, n) > 0.4

    def _symtab_score(self, off: int, n: int = 32) -> float:
        """Fraction of leading symbols whose name starts with an 11-char NID."""
        strtab = self._strtab
        if not strtab:
            return 0.0
        ok = 0
        for i in range(n):
            o = off + i * SYM_SIZE
            if o + SYM_SIZE > len(self.data):
                return 0.0
            st_name = struct.unpack_from("<I", self.data, o)[0]
            if st_name >= self._strsz:
                continue
            name = self.cstr(strtab + st_name)
            # PS4 encodes imports as "<NID>#<libid>#<something>"; exports are plain NIDs.
            if is_nid(name[:11]):
                ok += 1
        return ok / n

    def _resolve_tables(self) -> None:
        if not self.rep.dyn_offset:
            return
        tags = self._dyn_tags()
        strtab_val = (tags.get("SCE_STRTAB") or [0])[0]
        strsz = (tags.get("SCE_STRSZ") or [0])[0]
        if not strtab_val or not strsz:
            self.rep.warnings.append("SCE_STRTAB/STRSZ missing")
            return
        off = self._try_offsets(strtab_val, strsz, self._valid_strtab)
        if off is None:
            self.rep.warnings.append(f"cannot resolve SCE_STRTAB (0x{strtab_val:x})")
            return
        self._strtab, self._strsz = off, strsz

        sym_val = (tags.get("SCE_SYMTAB") or [0])[0]
        symsz = (tags.get("SCE_SYMTABSZ") or [0])[0]
        if sym_val and symsz:
            soff = self._try_offsets(sym_val, symsz, self._valid_symtab)
            if soff is None:
                self.rep.warnings.append(f"cannot resolve SCE_SYMTAB (0x{sym_val:x})")
            else:
                self._symtab, self._symsz = soff, symsz

    def cstr(self, off: int, limit: int = 128) -> str:
        if off <= 0 or off >= len(self.data):
            return ""
        end = self.data.find(b"\0", off, off + limit)
        if end < 0:
            return ""
        raw = self.data[off:end]
        if not raw or any(b < 0x20 or b > 0x7E for b in raw):
            return ""
        return raw.decode("ascii")

    # ------------------------------------------------------------- entries

    def _parse_entries(self) -> None:
        if not self.rep.dyn_offset:
            return
        tags = self._dyn_tags()
        base = self._strtab

        def name_at(off: int) -> str:
            return self.cstr(base + off) if base else ""

        for val in tags.get("SCE_NEEDED_MODULE", []):
            self.rep.needed_modules.append({
                "name": name_at(val & 0xFFFFFFFF),
                "version_major": (val >> 40) & 0xFF,
                "version_minor": (val >> 32) & 0xFF,
                "id": (val >> 48) & 0xFFFF,
            })
        for val in tags.get("SCE_IMPORT_LIB", []):
            self.rep.import_libs.append({
                "name": name_at(val & 0xFFFFFFFF),
                "version": (val >> 32) & 0xFFFF,
                "id": (val >> 48) & 0xFFFF,
            })
        for val in tags.get("NEEDED", []):
            nm = name_at(val)
            if nm and nm not in [m["name"] for m in self.rep.needed_modules]:
                self.rep.needed_modules.append({"name": nm, "version_major": 0,
                                                "version_minor": 0, "id": -1})

        relasz = (tags.get("SCE_RELASZ") or [0])[0]
        pltrelsz = (tags.get("SCE_PLTRELSZ") or [0])[0]
        self.rep.rela_entries = relasz // REL_SIZE if relasz else 0
        self.rep.jmprel_entries = pltrelsz // REL_SIZE if pltrelsz else 0

        if self._symtab and self._symsz:
            count = self._symsz // SYM_SIZE
            und: set[str] = set()
            defined = 0
            for i in range(count):
                o = self._symtab + i * SYM_SIZE
                if o + SYM_SIZE > len(self.data):
                    break
                st_name, _info, _other, st_shndx, _value, _size = struct.unpack_from(
                    "<IBBHQQ", self.data, o)
                nm = name_at(st_name)
                if st_shndx == 0:
                    nid = nm[:11]
                    if is_nid(nid):
                        und.add(nid)
                else:
                    defined += 1
            self.rep.symbols_total = count
            self.rep.symbols_defined = defined
            self.rep.nids = sorted(und)

        self._parse_comment2()

    def _parse_comment2(self) -> None:
        for b in self.rep.blocks:
            raw = self.data[b.file_offset: b.file_offset + b.file_size]
            if b"sdk_ver" in raw:
                self.rep.comment = " ".join(raw.decode("ascii", "replace").replace("\0", " ").split())
            if b"FreeBSD" in raw and b"Orbis" in raw:
                self.rep.libversion = raw[:64].hex()
        if not self.rep.comment:
            # plain ELF: look for the SCE comment payload anywhere in the file
            for needle in (b"src=", b"sdk_ver"):
                p = self.data.find(needle)
                if p >= 0:
                    raw = self.data[max(0, p - 32): p + 192]
                    txt = " ".join(raw.decode("ascii", "replace").replace("\0", " ").split())
                    self.rep.comment = (self.rep.comment + " " + txt).strip()
                    break

    def symbol_entries(self) -> list[tuple[int, str, int, int, int]]:
        """(index, name, st_shndx, st_value, st_size) for every SCE symbol entry."""
        out: list[tuple[int, str, int, int, int]] = []
        if not (self._symtab and self._symsz):
            return out
        for i in range(self._symsz // SYM_SIZE):
            o = self._symtab + i * SYM_SIZE
            if o + SYM_SIZE > len(self.data):
                break
            st_name, _info, _other, shndx, value, size = struct.unpack_from(
                "<IBBHQQ", self.data, o)
            name = self.cstr(self._strtab + st_name) if self._strtab else ""
            out.append((i, name, shndx, value, size))
        return out

    def symbol_name(self, index: int) -> str:
        entries = self.symbol_entries()
        if 0 <= index < len(entries):
            name = entries[index][1]
            return name[:11] if name else f"sym#{index}"
        return f"sym#{index}"

    # ------------------------------------------------------------- output

    def to_json(self) -> str:
        d = self.rep
        return json.dumps({
            "path": d.path, "sha256": d.sha256, "file_size": d.file_size,
            "self": d.self_header, "elf_offset": hex(d.elf_offset),
            "e_type": hex(d.e_type), "e_machine": d.e_machine, "e_entry": hex(d.e_entry),
            "blocks": [{"idx": b.idx, "seg_id": b.seg_id, "offset": hex(b.file_offset),
                        "size": hex(b.file_size), "mem": hex(b.mem_size)} for b in d.blocks],
            "segments": [{"type": s.name, "vaddr": hex(s.p_vaddr), "filesz": hex(s.p_filesz),
                          "memsz": hex(s.p_memsz)} for s in d.segments],
            "dynamic": {"offset": hex(d.dyn_offset), "entries": d.dyn_entries},
            "comment": d.comment, "counts": d.counts(),
            "needed_modules": d.needed_modules, "import_libs": d.import_libs,
            "nids": d.nids, "warnings": d.warnings,
        }, indent=2)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Read a PS4 SELF/ELF: dynamic table, imports, NIDs")
    ap.add_argument("exe")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--out", help="write the JSON report to this file (UTF-8)")
    ap.add_argument("--nids", action="store_true", help="print every imported NID")
    args = ap.parse_args(argv)

    exe = PS4Executable(args.exe)
    if args.out:
        Path(args.out).write_text(exe.to_json(), encoding="utf-8")
        print(f"wrote {args.out}")
        return 0
    if args.json:
        print(exe.to_json())
        return 0

    r = exe.rep
    print(f"file          : {r.path}")
    print(f"sha256        : {r.sha256}")
    print(f"size          : {r.file_size} bytes")
    print(f"SELF          : {r.self_header}")
    print(f"ELF @0x{r.elf_offset:x} : e_type=0x{r.e_type:x} e_machine={r.e_machine} entry=0x{r.e_entry:x}")
    print("blocks:")
    for b in r.blocks:
        print(f"  [{b.idx:2d}] seg={b.seg_id:<3d} off=0x{b.file_offset:<8x} size=0x{b.file_size:<8x} mem=0x{b.mem_size:x}")
    print(f"dynamic table : 0x{r.dyn_offset:x} ({r.dyn_entries} entries)")
    print(f"comment       : {r.comment or '-'}")
    print(f"counts        : {r.counts()}")
    if r.warnings:
        print("warnings:")
        for w in r.warnings:
            print(f"  ! {w}")
    print(f"\nneeded modules ({len(r.needed_modules)}):")
    for m in r.needed_modules:
        print(f"  {m['name']:30s} v{m['version_major']}.{m['version_minor']} id={m['id']}")
    print(f"\nimport libs ({len(r.import_libs)}):")
    for lib in r.import_libs:
        print(f"  {lib['name']:30s} v{lib['version']} id={lib['id']}")
    if args.nids and r.nids:
        print(f"\nimported NIDs ({len(r.nids)}):")
        for n in r.nids:
            print(f"  {n}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
