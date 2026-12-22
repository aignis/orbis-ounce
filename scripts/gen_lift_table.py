#!/usr/bin/env python3
"""Generate the dispatch table for the lifted guest corpus.

The runtime links the lifted corpus (one ``_fn_0x<guest_addr>`` symbol per lifted
function) right after the ``__lift_begin`` marker.  This script reads the linked
runtime ELF — the same link output that ``scripts/build-runtime.ps1`` produces
(and summarizes in ``out/me1_arm64.map`` via ``-Wl,-Map=``) — and emits a C file
with a compact table ``{ uint32_t guest_addr; uint32_t offset; }`` (8 bytes per
row), sorted ascending by ``guest_addr``.

``offset`` is the byte distance from ``__lift_begin`` to the start of the
function, so the consumer only needs the address of ``__lift_begin`` (a marker
the platform layer defines just before the corpus) to translate a guest address
into a pointer into the corpus.  The corpus size (``__lift_end - __lift_begin``)
is emitted in the header comment and used to validate that every offset is in
range.

Deterministic: same input ELF -> same output, byte for byte.
"""

import argparse
import os
import re
import struct
import sys

SHT_SYMTAB = 2
SHT_STRTAB = 3
SHN_UNDEF = 0

FN_RE = re.compile(r"^_fn_0x([0-9a-fA-F]+)$")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_ELF = os.path.join(ROOT, "out", "me1_arm64.elf")
DEFAULT_OUT = os.path.join(ROOT, "out", "lift_table.c")


def read_elf_symbols(path):
    """Return [(name, value, defined)] for every entry in the ELF symbol table.

    Only the symbol table (SHT_SYMTAB) is read; names come from its linked
    string table.  ``defined`` is False when st_shndx == SHN_UNDEF.
    """
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 64 or data[:4] != b"\x7fELF":
        raise ValueError("%s: not an ELF file" % path)
    if data[4] != 2 or data[5] != 1:
        raise ValueError("%s: expected little-endian ELF64" % path)

    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    e_shnum = struct.unpack_from("<H", data, 0x3C)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x3E)[0]

    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        name_off, sh_type, _flags, _addr, sh_offset, sh_size, sh_link, _info, _align, sh_entsize = (
            struct.unpack_from("<IIQQQQIIQQ", data, off)
        )
        sections.append({
            "name_off": name_off,
            "type": sh_type,
            "offset": sh_offset,
            "size": sh_size,
            "link": sh_link,
            "entsize": sh_entsize,
        })

    shstr = sections[e_shstrndx]
    shstr_data = data[shstr["offset"]:shstr["offset"] + shstr["size"]]

    def name_at(offset):
        end = shstr_data.find(b"\x00", offset)
        if end < 0:
            end = len(shstr_data)
        return shstr_data[offset:end].decode("utf-8", "replace")

    symtab = None
    for s in sections:
        if s["type"] == SHT_SYMTAB:
            symtab = s
            break
    if symtab is None:
        raise ValueError("%s: no symbol table (SHT_SYMTAB)" % path)

    strtab = sections[symtab["link"]]
    if strtab["type"] != SHT_STRTAB:
        raise ValueError("%s: symtab does not point at a string table" % path)
    str_data = data[strtab["offset"]:strtab["offset"] + strtab["size"]]
    sym_data = data[symtab["offset"]:symtab["offset"] + symtab["size"]]

    out = []
    for off in range(0, len(sym_data) - symtab["entsize"] + 1, symtab["entsize"]):
        st_name, _st_info, _st_other, st_shndx = struct.unpack_from("<IBBH", sym_data, off)
        st_value, _st_size = struct.unpack_from("<QQ", sym_data, off + 8)
        end = str_data.find(b"\x00", st_name)
        if end < 0:
            end = len(str_data)
        name = str_data[st_name:end].decode("utf-8", "replace")
        out.append((name, st_value, st_shndx != SHN_UNDEF))
    return out


def build_entries(symbols):
    """Return (entries, corpus_size) validated from the raw symbol list.

    ``entries`` is a list of (guest_addr, offset) sorted ascending by
    guest_addr.  Raises ValueError on a missing marker, a duplicate guest
    address, or an offset outside the corpus.
    """
    lift_begin = lift_end = None
    fn_vmas = {}  # guest_addr -> vma

    for name, value, defined in symbols:
        if name == "__lift_begin" and defined:
            lift_begin = value
        elif name == "__lift_end" and defined:
            lift_end = value
        else:
            m = FN_RE.match(name)
            if m and defined:
                guest_addr = int(m.group(1), 16)
                if guest_addr in fn_vmas:
                    raise ValueError("duplicate guest_addr 0x%x (symbol %s)" % (guest_addr, name))
                fn_vmas[guest_addr] = value

    if lift_begin is None:
        raise ValueError("missing defined symbol __lift_begin")
    if lift_end is None:
        raise ValueError("missing defined symbol __lift_end")
    if lift_end <= lift_begin:
        raise ValueError("__lift_end <= __lift_begin")

    corpus_size = lift_end - lift_begin
    entries = []
    for guest_addr in sorted(fn_vmas):
        offset = fn_vmas[guest_addr] - lift_begin
        if offset < 0 or offset >= corpus_size:
            raise ValueError(
                "offset %d out of range [0, %d) for guest 0x%x"
                % (offset, corpus_size, guest_addr)
            )
        entries.append((guest_addr, offset))
    return entries, corpus_size


def emit_c(entries, corpus_size):
    """Render the C table (deterministic, fixed-width hex)."""
    n = len(entries)
    lines = [
        "/* Generado por scripts/gen_lift_table.py -- NO editar. */",
        "/* Tabla de despacho del corpus liftado: { guest_addr, offset }, 8 B por fila. */",
        "/* Ordenada por guest_addr ascendente. offset = distancia en bytes desde     */",
        "/* __lift_begin hasta el inicio de la funcion.                               */",
        "/* n = %d entradas; corpus = %d bytes (__lift_begin..__lift_end).           */" % (n, corpus_size),
        "#include <stdint.h>",
        "const uint32_t lift_table_n = %du;" % n,
        "const struct { uint32_t guest_addr; uint32_t offset; } lift_table[%du] = {" % n,
    ]
    for guest_addr, offset in entries:
        lines.append("    {0x%08xu, 0x%08xu}," % (guest_addr, offset))
    lines.append("};")
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate the lifted-corpus dispatch table.")
    ap.add_argument("--elf", default=DEFAULT_ELF, help="linked runtime ELF (default: out/me1_arm64.elf)")
    ap.add_argument("-o", "--output", default=DEFAULT_OUT, help="output C file (default: out/lift_table.c)")
    ap.add_argument("--stdout", action="store_true", help="write to stdout instead of a file")
    args = ap.parse_args(argv)

    symbols = read_elf_symbols(args.elf)
    entries, corpus_size = build_entries(symbols)
    text = emit_c(entries, corpus_size)

    if args.stdout:
        sys.stdout.write(text)
    else:
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        with open(args.output, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    print(
        "lift_table: n=%d entradas, corpus=%d bytes, %s"
        % (len(entries), corpus_size, "OK" if text else "EMPTY"),
        file=sys.stderr,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
