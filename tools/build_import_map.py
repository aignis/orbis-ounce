#!/usr/bin/env python3
"""Map emitted guest shim entries to canonical ELF import slots and NID names.

The resulting C table contains metadata and a lookup function, not HLE
implementations. It has no dependency on DeepSeek's runtime or generated shims.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

from nid_map import load_names
from ps4elf import PS4Executable

LABEL = re.compile(r"_fn_0x([0-9a-fA-F]+):$")
ADRP = re.compile(r"adrp\s+x0,\s*(_shim_[A-Za-z0-9_]+)(?:@PAGE)?$")
ADD = re.compile(r"add\s+x0,\s*x0,\s*(?::lo12:)?(_shim_[A-Za-z0-9_]+)(?:@PAGEOFF)?$")
MOVE = re.compile(r"(movz|movk)\s+x1,\s*#(0x[0-9a-fA-F]+|[0-9]+)(?:,\s*lsl\s*#(0|16|32|48))?$")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValueError(message)


def parse_stub(address: int, body: list[str], origin: str) -> dict:
    require(4 <= len(body) <= 7, f"{origin}: unexpected shim stub length")
    adrp, add = ADRP.fullmatch(body[0]), ADD.fullmatch(body[1])
    require(adrp is not None and add is not None and adrp[1] == add[1], f"{origin}: shim address mismatch")
    require(body[-1] == "b _recomp_call_shim", f"{origin}: wrong bridge target")
    value = 0
    shifts = set()
    for i, line in enumerate(body[2:-1]):
        move = MOVE.fullmatch(line)
        require(move is not None, f"{origin}: invalid x1 address setup")
        kind, immediate, shift = move[1], int(move[2], 0), int(move[3] or 0)
        require(immediate <= 0xFFFF and shift not in shifts, f"{origin}: invalid address chunk")
        require((i == 0 and kind == "movz") or (i > 0 and kind == "movk"), f"{origin}: invalid movz/movk order")
        shifts.add(shift)
        value |= immediate << shift
    require(value == address, f"{origin}: x1 does not match guest entry 0x{address:x}")
    return dict(guest_entry=address, emitted_shim=adrp[1], source=origin)


def scan_stubs(directory: Path) -> list[dict]:
    files = sorted(directory.glob("code_*.s"))
    require(bool(files), f"no code_*.s chunks in {directory}")
    stubs = {}
    for path in files:
        address = None
        body = []
        origin = ""
        with path.open(encoding="utf-8") as fh:
            for lineno, line in enumerate(fh, 1):
                if line.startswith("_fn_0x"):
                    require(not body, f"{origin}: incomplete shim stub")
                    label = LABEL.fullmatch(line.strip())
                    address = int(label[1], 16) if label else None
                    origin = f"{path.name}:{lineno}"
                    continue
                if address is None:
                    continue
                instruction = " ".join(line.strip().split())
                if not instruction or instruction.startswith("//"):
                    continue
                if not body and not instruction.startswith("adrp x0, _shim_"):
                    address = None
                    continue
                body.append(instruction)
                require(len(body) <= 7, f"{origin}: unexpected shim instructions")
                if instruction == "b _recomp_call_shim":
                    stub = parse_stub(address, body, origin)
                    require(address not in stubs, f"duplicate shim entry 0x{address:x}")
                    stubs[address] = stub
                    address, body = None, []
        require(not body, f"{origin}: incomplete shim stub at EOF")
    return [stubs[key] for key in sorted(stubs)]


def plt_slot(data: bytes, segments: list[dict], address: int) -> int:
    """Decode the original x86 FF /4 RIP-relative PLT jump at an emitted entry."""
    for s in segments:
        if s["type"] in (1, 0x61000010) and s["flags"] & 1 and s["vaddr"] <= address:
            delta = address - s["vaddr"]
            if delta + 6 <= s["file_size"]:
                offset = s["offset"] + delta
                require(offset + 6 <= len(data), "truncated PLT instruction")
                require(data[offset:offset + 2] == b"\xff\x25", f"0x{address:x}: not a RIP-relative PLT jump")
                return address + 6 + struct.unpack_from("<i", data, offset + 2)[0]
    raise ValueError(f"shim entry 0x{address:x} outside executable file-backed memory")


def original_plt(data: bytes, segments: list[dict], slots: dict[int, dict]) -> dict[int, int]:
    """Recover PS4's 16-byte FF25 + INT3-padding import stubs independently.

    Unused imports need not have an emitted ARM64 entry. Keep their metadata
    without inventing an ARM64 binding or claiming they are unreachable.
    """
    found = {}
    for s in segments:
        if s["type"] not in (1, 0x61000010) or not s["flags"] & 1:
            continue
        start, end = s["offset"], s["offset"] + s["file_size"]
        require(end <= len(data), "truncated executable segment")
        at = data.find(b"\xff\x25", start, end)
        while at >= 0:
            address = s["vaddr"] + at - start
            if address % 16 == 0 and at + 16 <= end and data[at + 6:at + 16] == b"\xcc" * 10:
                slot = address + 6 + struct.unpack_from("<i", data, at + 2)[0]
                if slot in slots and slots[slot]["kind"] == "jmprel":
                    require(address not in found, f"duplicate PLT entry 0x{address:x}")
                    found[address] = slot
            at = data.find(b"\xff\x25", at + 2, end)
    return found


def in_exec_segment(segments: list[dict], address: int) -> bool:
    for s in segments:
        if s["type"] in (1, 0x61000010) and s["flags"] & 1 and s["vaddr"] <= address:
            if (address - s["vaddr"]) + 6 <= s["file_size"]:
                return True
    return False


def connect_imports(data: bytes, segments: list[dict], imports: list[dict], stubs: list[dict], names: dict[str, str], *, ignore_external_stubs: bool = False) -> dict:
    slots = {}
    for item in imports:
        require(item["vaddr"] not in slots, f"duplicate import target 0x{item['vaddr']:x}")
        slots[item["vaddr"]] = item
    rows = []
    covered = set()
    decoded = original_plt(data, segments, slots)
    emitted = {}
    for stub in stubs:
        if ignore_external_stubs and not in_exec_segment(segments, stub["guest_entry"]):
            continue
        slot = plt_slot(data, segments, stub["guest_entry"])
        require(slot in slots, f"0x{stub['guest_entry']:x}: PLT slot 0x{slot:x} missing from package")
        require(decoded.get(stub["guest_entry"]) == slot, "emitted entry differs from canonical PLT stub")
        require(stub["guest_entry"] not in emitted, "duplicate emitted entry")
        emitted[stub["guest_entry"]] = stub
    for address, slot in sorted(decoded.items()):
        stub = emitted.get(address)
        item = slots[slot]
        require(item["kind"] == "jmprel" and item["type"] == 7, "PLT jump is not backed by JUMP_SLOT")
        binding = "not_emitted" if stub is None else "unresolved" if stub["emitted_shim"] == "_shim_unresolved_stub" else "named"
        row = dict(guest_entry=address, emitted_shim=stub["emitted_shim"] if stub else None, source=stub["source"] if stub else None,
                   slot_vaddr=slot, symbol=item["symbol"], nid=item["nid"], symbol_name=item["name"],
                   resolved_name=names.get(item["nid"]), emitter_binding=binding)
        rows.append(row)
        covered.add(slot)
    missing = sorted(item["vaddr"] for item in imports if item["kind"] == "jmprel" and item["vaddr"] not in covered)
    return dict(entries=sorted(rows, key=lambda row: row["guest_entry"]), jmprel_slots_without_plt=missing,
                pending_imports=[dict(item, resolved_name=names.get(item["nid"])) for item in imports])


def assign_identities(report: dict, symbol_info: dict[int, dict]) -> None:
    by_symbol = {}
    for row in report["entries"]:
        by_symbol.setdefault(row["symbol"], row)
        row["guest_identity"] = row["guest_entry"]
    imports_by_symbol = {}
    for item in report["pending_imports"]:
        imports_by_symbol.setdefault(item["symbol"], []).append(item)
    identities, patches, objects = [], [], []
    for symbol, items in sorted(imports_by_symbol.items()):
        info = symbol_info[symbol]
        require(info["type"] in (1, 2), f"symbol {symbol}: unsupported symbol type {info['type']}")
        item = items[0]
        function = info["type"] == 2
        entry = by_symbol.get(symbol)
        require(not function or entry is not None, f"function {symbol} has no canonical guest PLT identity")
        identity = entry["guest_entry"] if function else None
        host_symbol = "_shim_nid_" + re.sub(r"[^A-Za-z0-9_]", lambda m: f"_x{ord(m[0]):x}", item["nid"]) if function else None
        identities.append(dict(symbol=symbol, nid=item["nid"], symbol_name=item["name"], resolved_name=item["resolved_name"],
                               symbol_type="function" if function else "object", guest_identity=identity, size=info["size"],
                               guest_addr=identity, kind=0 if function else 1, host_symbol=host_symbol, store_off=0 if function else None))
        for item in items:
            item["guest_identity"] = identity
            item["symbol_type"] = "function" if function else "object"
            if item["kind"] == "jmprel":
                require(function, "object unexpectedly has a JUMP_SLOT")
                continue
            if function:
                require(item["type"] in (1, 6), "unsupported function-pointer relocation")
                patches.append(dict(slot_vaddr=item["vaddr"], guest_identity=identity, addend=item["addend"], type=item["type"], symbol=symbol))
            else:
                objects.append(dict(item, size=info["size"]))
    report["symbol_identities"] = identities
    report["function_patches"] = sorted(patches, key=lambda row: row["slot_vaddr"])
    report["object_slots"] = sorted(objects, key=lambda row: row["vaddr"])


def build(source: Path, manifest_path: Path, corpus: Path, names_path: Path, *, ignore_external_stubs: bool = False) -> dict:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    require(manifest["format"] == "me1-sw2.guest-image" and manifest["version"] == 1, "unsupported guest package")
    exe = PS4Executable(str(source))
    data = exe.data
    require(data[:4] == b"\x7fELF", "canonical ELF required")
    require(hashlib.sha256(data).hexdigest() == manifest["source_sha256"], "ELF does not match the guest package")
    # Cross-check every import, not just the PLT entries, against the original ELF.
    tags = exe._dyn_tags()
    dyn = next(s for s in exe.rep.segments if s.p_type == 0x61000000)
    symbols = exe.symbol_entries()
    expected = []
    for pointer, length, kind in [("SCE_RELA", "SCE_RELASZ", "reloc64"), ("SCE_JMPREL", "SCE_PLTRELSZ", "jmprel")]:
        start = dyn.p_offset + (tags.get(pointer) or [0])[0]
        size = (tags.get(length) or [0])[0]
        require(size % 24 == 0 and start + size <= len(data), "invalid relocation table bounds")
        for at in range(start, start + size, 24):
            target, info, addend = struct.unpack_from("<QQq", data, at)
            typ, symbol = info & 0xFFFFFFFF, info >> 32
            if typ not in (1, 6, 7):
                continue
            _, name, section, _, _ = symbols[symbol]
            if section == 0:
                expected.append(dict(nid=name[:11], name=name, vaddr=target, kind=kind, type=typ, symbol=symbol, addend=addend))
    require(expected == manifest["imports"], "package imports differ from canonical ELF")
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phsize = struct.unpack_from("<H", data, 54)[0]
    segments = [dict(type=s.p_type, flags=struct.unpack_from("<I", data, phoff + i * phsize + 4)[0],
                     vaddr=s.p_vaddr, file_size=s.p_filesz, offset=s.p_offset)
                for i, s in enumerate(exe.rep.segments)]
    result = connect_imports(data, segments, expected, scan_stubs(corpus), load_names(names_path), ignore_external_stubs=ignore_external_stubs)
    symbol_info = {index: dict(type=data[exe._symtab + index * 24 + 4] & 15, size=size)
                   for index, _, _, _, size in symbols}
    assign_identities(result, symbol_info)
    rows = result["entries"]
    return dict(format="me1-sw2.import-map", version=1, source_sha256=manifest["source_sha256"], image_sha256=manifest["image"]["sha256"],
                summary=dict(plt_entries=len(rows), unresolved_entries=sum(row["emitter_binding"] == "unresolved" for row in rows),
                             named_entries=sum(row["emitter_binding"] == "named" for row in rows),
                             not_emitted_entries=sum(row["emitter_binding"] == "not_emitted" for row in rows),
                             pending_import_slots=len(expected), missing_plt_slots=len(result["jmprel_slots_without_plt"]),
                             function_patch_slots=len(result["function_patches"]), object_slots=len(result["object_slots"])), **result)


HEADER = """/* Generated by tools/build_import_map.py. Metadata only; no HLE implementations. */
#ifndef ME1_IMPORT_MAP_H
#define ME1_IMPORT_MAP_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
    uint64_t guest_entry, slot_vaddr;
    uint32_t symbol, binding;
    const char *nid, *symbol_name, *resolved_name, *emitted_shim;
} Me1Import;
enum { ME1_IMPORT_NAMED = 0, ME1_IMPORT_UNRESOLVED = 1, ME1_IMPORT_NOT_EMITTED = 2 };
extern const Me1Import me1_import_map[];
extern const size_t me1_import_map_count;
const Me1Import *me1_import_by_entry(uint64_t guest_entry);
typedef struct {
    uint64_t slot_vaddr, guest_identity;
    int64_t addend;
    uint32_t type, symbol;
} Me1FunctionPatch;
extern const Me1FunctionPatch me1_function_patches[];
extern const size_t me1_function_patch_count;
/* Returns 0 on success, -1 on invalid bounds; validates all slots before writing.
   Patches only non-PLT FUNCTION imports. Objects and JUMP_SLOT remain untouched. */
int me1_apply_function_imports(uint8_t *guest, size_t guest_size);
#endif
"""


def c_string(value: str | None) -> str:
    return "0" if value is None else json.dumps(value, ensure_ascii=True)


def render_c(report: dict) -> str:
    lines = ['/* Generated metadata; names do not imply a working shim. */', '#include "import_map.h"', "const Me1Import me1_import_map[] = {"]
    for r in report["entries"]:
        binding = {"named":0, "unresolved":1, "not_emitted":2}[r["emitter_binding"]]
        fields = [f"UINT64_C(0x{r['guest_entry']:x})", f"UINT64_C(0x{r['slot_vaddr']:x})", str(r["symbol"]), str(binding)]
        fields += [c_string(r[key]) for key in ("nid", "symbol_name", "resolved_name", "emitted_shim")]
        lines.append("    {" + ", ".join(fields) + "},")
    # Keep even the zero-entry result valid ISO C while exporting count zero.
    if not report["entries"]:
        lines.append("    {0},")
    lines += ["};", f"const size_t me1_import_map_count = {len(report['entries'])};", """
const Me1Import *me1_import_by_entry(uint64_t guest_entry) {
    size_t low = 0, high = me1_import_map_count;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (me1_import_map[mid].guest_entry < guest_entry) low = mid + 1;
        else high = mid;
    }
    if (low < me1_import_map_count && me1_import_map[low].guest_entry == guest_entry)
        return &me1_import_map[low];
    return 0;
}
"""]
    lines.append("const Me1FunctionPatch me1_function_patches[] = {")
    patches = report.get("function_patches", [])
    for p in patches:
        # Signed addend is decoded from a 64-bit bit pattern without an
        # out-of-range decimal signed constant (including INT64_MIN).
        bits = p["addend"] & ((1 << 64) - 1)
        lines.append(f"    {{UINT64_C(0x{p['slot_vaddr']:x}), UINT64_C(0x{p['guest_identity']:x}), (int64_t)UINT64_C(0x{bits:x}), {p['type']}, {p['symbol']}}},")
    if not patches:
        lines.append("    {0},")
    lines += ["};", f"const size_t me1_function_patch_count = {len(patches)};", """
int me1_apply_function_imports(uint8_t *guest, size_t guest_size) {
    size_t i;
    if (!guest) return -1;
    for (i = 0; i < me1_function_patch_count; ++i) {
        uint64_t at = me1_function_patches[i].slot_vaddr;
        if (at > guest_size || guest_size - (size_t)at < 8) return -1;
    }
    for (i = 0; i < me1_function_patch_count; ++i) {
        const Me1FunctionPatch *p = &me1_function_patches[i];
        uint64_t value = p->guest_identity;
        unsigned byte;
        if (p->type == 1) value += (uint64_t)p->addend;
        for (byte = 0; byte < 8; ++byte)
            guest[(size_t)p->slot_vaddr + byte] = (uint8_t)(value >> (byte * 8));
    }
    return 0;
}
"""]
    return "\n".join(lines)


DISPATCH_HEADER = """/* Host-side dispatch entries, compatible with DeepSeek's P-D4 interface. */
#ifndef ME1_DISPATCH_FUNCTIONS_H
#define ME1_DISPATCH_FUNCTIONS_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
    uint64_t guest_addr;
    uint32_t kind; /* 0=function, 1=data */
    void (*fn)(void);
    uint64_t store_off;
    const char *name;
} dispatch_entry;
extern const dispatch_entry me1_function_dispatch[];
extern const size_t me1_function_dispatch_count;
/* Object storage is assigned by the runtime, not this generator. See JSON object_slots. */
#endif
"""


def render_dispatch_c(report: dict) -> str:
    functions = sorted((s for s in report["symbol_identities"] if s["kind"] == 0), key=lambda s: s["guest_addr"])
    lines = ['/* Host-side function pointers: NEVER copy fn into guest memory. */', '#include "dispatch_functions.h"']
    for name in sorted({s["host_symbol"] for s in functions}):
        lines.append(f"extern void {name}(void);")
    lines.append("const dispatch_entry me1_function_dispatch[] = {")
    for s in functions:
        lines.append(f"    {{UINT64_C(0x{s['guest_addr']:x}), 0, {s['host_symbol']}, 0, {c_string(s['resolved_name'] or s['symbol_name'])}}},")
    if not functions:
        lines.append("    {0},")
    lines.extend(["};", f"const size_t me1_function_dispatch_count = {len(functions)};"])
    return "\n".join(lines) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("elf", type=Path)
    ap.add_argument("manifest", type=Path)
    ap.add_argument("corpus", type=Path)
    ap.add_argument("--names", type=Path, default=Path(__file__).resolve().parents[1] / "data/aerolib.csv")
    ap.add_argument("--ignore-external-stubs", action="store_true", help="Skip emitted shim stubs outside the main ELF (e.g. linked PRX modules)")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    try:
        require(not args.out.exists(), f"output already exists: {args.out}")
        report = build(args.elf, args.manifest, args.corpus, args.names, ignore_external_stubs=args.ignore_external_stubs)
        args.out.mkdir(parents=True)
        (args.out / "import_map.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        (args.out / "import_map.h").write_text(HEADER, encoding="utf-8")
        (args.out / "import_map.c").write_text(render_c(report), encoding="utf-8")
        (args.out / "dispatch_functions.h").write_text(DISPATCH_HEADER, encoding="utf-8")
        (args.out / "dispatch_functions.c").write_text(render_dispatch_c(report), encoding="utf-8")
    except (ValueError, OSError, KeyError, IndexError, StopIteration, struct.error) as exc:
        ap.exit(1, f"build_import_map: {exc}\n")
    print(json.dumps(report["summary"], indent=2))
    return 2 if report["jmprel_slots_without_plt"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
