#!/usr/bin/env python3
"""Generate all runtime/switch/frozen_aux/* artifacts from a user dump and lift output.

Outputs (matching build/noncorpus/config.json):
    <out>/lift-gen/shims_gen.c
    <out>/codex-imports/final/import_map.c  (+ .h, .json, dispatch_functions.{c,h})
    <out>/pd3-gen/imports_gen.c             (+ .h)
    <out>/pd3-gen/import_ids.c
    <out>/pd3-gen/import_names.c            (+ .h)
    <out>/pd3-gen/objects_gen.c
    <out>/selected/dispatch_gen_patched.c   (+ dispatch_gen.h)
    <out>/filelist.txt
    <out>/calibration/cal_layout.h

All generation uses existing tools in tools/ and never reads any private repo or
NO-BORRAR directory.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
REQUIRED_FILES = (
    "lift-gen/shims_gen.c",
    "codex-imports/final/import_map.c",
    "pd3-gen/imports_gen.c",
    "pd3-gen/import_ids.c",
    "pd3-gen/import_names.c",
    "pd3-gen/objects_gen.c",
    "selected/dispatch_gen_patched.c",
    "filelist.txt",
    "calibration/cal_layout.h",
)

CAL_LAYOUT_STUB = """\
/* Auto-generated minimal calibration stub by tools/gen_frozen_aux.py. */
#ifndef O2O_CAL_LAYOUT_H
#define O2O_CAL_LAYOUT_H
#include <stdint.h>
#include "lift_calibration.h"

static const LiftCalLayout cal_layout = {{
    .image_size = {image_size}u,
    .arena_size = 0u,
    .world_slot = 0u,
    .engine_slot = 0u,
    .names = 0u,
    .image_sha = {{ {image_sha_bytes} }},
}};

typedef struct {{
    uint64_t pc;
    unsigned n;
    unsigned char bytes[24];
}} LiftCalAnchor;

static const LiftCalAnchor cal_anchors[] = {{
    {{ 0u, 0u, {{0}} }},
}};

#endif /* O2O_CAL_LAYOUT_H */
"""


def _run(cmd: list[str], *, allowed_rcs: tuple[int, ...] = (0,)) -> None:
    proc = subprocess.run(cmd, text=True, capture_output=True)
    if proc.returncode not in allowed_rcs:
        detail = (proc.stderr or proc.stdout or "").strip()
        raise RuntimeError(f"command failed (rc={proc.returncode}): {' '.join(cmd)}\n{detail}")


def build_guest_manifest(elf_path: Path, out_manifest: Path) -> dict:
    """Build the minimal me1-sw2.guest-image v1 manifest required by build_import_map.py."""
    if str(TOOLS_DIR) not in sys.path:
        sys.path.insert(0, str(TOOLS_DIR))
    from ps4elf import PS4Executable

    exe = PS4Executable(str(elf_path))
    data = exe.data
    if data[:4] != b"\x7fELF":
        raise ValueError(f"canonical ELF required: {elf_path}")
    tags = exe._dyn_tags()
    dyn = next((s for s in exe.rep.segments if s.p_type == 0x61000000), None)
    if dyn is None:
        raise ValueError(f"missing PT_SCE_DYNLIBDATA segment in ELF: {elf_path}")
    symbols = exe.symbol_entries()
    imports: list[dict] = []
    for pointer, length, kind in (
        ("SCE_RELA", "SCE_RELASZ", "reloc64"),
        ("SCE_JMPREL", "SCE_PLTRELSZ", "jmprel"),
    ):
        start = dyn.p_offset + (tags.get(pointer) or [0])[0]
        size = (tags.get(length) or [0])[0]
        if size % 24 != 0 or start + size > len(data):
            raise ValueError(f"invalid {pointer}/{length} relocation table bounds")
        for at in range(start, start + size, 24):
            target, info, addend = struct.unpack_from("<QQq", data, at)
            typ, symbol = info & 0xFFFFFFFF, info >> 32
            if typ not in (1, 6, 7):
                continue
            _, name, section, _, _ = symbols[symbol]
            if section == 0:
                imports.append(
                    {
                        "nid": name[:11],
                        "name": name,
                        "vaddr": target,
                        "kind": kind,
                        "type": typ,
                        "symbol": symbol,
                        "addend": addend,
                    }
                )
    digest = hashlib.sha256(data).hexdigest()
    manifest = {
        "format": "me1-sw2.guest-image",
        "version": 1,
        "source_sha256": digest,
        "image": {"sha256": digest},
        "imports": imports,
    }
    out_manifest.parent.mkdir(parents=True, exist_ok=True)
    out_manifest.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def write_cal_layout_stub(out_header: Path, image_size: int = 0, image_sha_hex: str = "") -> None:
    """Emit a clean minimal calibration/cal_layout.h stub."""
    if image_sha_hex:
        raw = bytes.fromhex(image_sha_hex)
        if len(raw) != 32:
            raise ValueError(f"image_sha must be 32 bytes (64 hex chars), got {len(raw)} bytes")
        sha_bytes = ", ".join(f"0x{b:02x}" for b in raw)
    else:
        sha_bytes = "0"
    out_header.parent.mkdir(parents=True, exist_ok=True)
    out_header.write_text(
        CAL_LAYOUT_STUB.format(image_size=int(image_size), image_sha_bytes=sha_bytes),
        encoding="utf-8",
    )


def generate_frozen_aux(
    elf_path: Path,
    lift_dir: Path,
    game_root: Path,
    out_dir: Path,
    *,
    names_csv: Path | None = None,
    tools_dir: Path = TOOLS_DIR,
    image_size: int = 0,
    image_sha_hex: str = "",
) -> list[Path]:
    """Generate all required frozen_aux files into out_dir and return their paths."""
    elf_path = elf_path.resolve()
    lift_dir = lift_dir.resolve()
    game_root = game_root.resolve()
    out_dir = out_dir.resolve()
    if not elf_path.is_file():
        raise FileNotFoundError(f"ELF not found: {elf_path}")
    if not lift_dir.is_dir():
        raise FileNotFoundError(f"lift directory not found: {lift_dir}")
    if not game_root.is_dir():
        raise FileNotFoundError(f"game root not found: {game_root}")

    if out_dir.exists():
        # build_import_map.py refuses to write into an existing final/ dir.
        final_dir = out_dir / "codex-imports" / "final"
        if final_dir.exists():
            shutil.rmtree(final_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    py = sys.executable
    with tempfile.TemporaryDirectory(prefix="o2o-frozen-aux-") as td:
        tmp = Path(td)
        effective_elf = elf_path
        with elf_path.open("rb") as fh:
            magic = fh.read(4)
        if magic != b"\x7fELF":
            if magic == struct.pack("<I", 0x1D3D154F):
                extracted = tmp / "canonical.elf"
                _run([py, str(tools_dir / "extract_self.py"), str(elf_path), str(extracted)], allowed_rcs=(0, 2))
                effective_elf = extracted
            else:
                raise ValueError(f"expected canonical ELF or PS4 SELF: {elf_path}")
        guest_manifest = tmp / "guest_manifest.json"
        build_guest_manifest(effective_elf, guest_manifest)

        if names_csv is not None and names_csv.is_file():
            effective_csv = names_csv.resolve()
        else:
            default_csv = tools_dir.parent / "data" / "aerolib.csv"
            if default_csv.is_file():
                effective_csv = default_csv
            else:
                effective_csv = tmp / "empty_aerolib.csv"
                effective_csv.write_text("", encoding="utf-8")

        # 1. lift-gen/shims_gen.c
        _run([py, str(tools_dir / "gen_shims.py"), str(lift_dir), str(out_dir / "lift-gen")])

        # 2. codex-imports/final/import_map.{c,h,json} (+ dispatch_functions.{c,h})
        import_map_dir = out_dir / "codex-imports" / "final"
        import_map_dir.parent.mkdir(parents=True, exist_ok=True)
        _run(
            [
                py,
                str(tools_dir / "build_import_map.py"),
                str(effective_elf),
                str(guest_manifest),
                str(lift_dir),
                "--names",
                str(effective_csv),
                "--ignore-external-stubs",
                "--out",
                str(import_map_dir),
            ],
            allowed_rcs=(0, 2),
        )

        # 3. pd3-gen/imports_gen.c, import_ids.c, import_names.c
        pd3_dir = out_dir / "pd3-gen"
        _run([py, str(tools_dir / "gen_imports.py"), str(guest_manifest), str(effective_csv), str(pd3_dir)])

        # 4. pd3-gen/objects_gen.c
        _run([py, str(tools_dir / "gen_objects.py"), str(import_map_dir / "import_map.json"), str(pd3_dir)])

        # 5. selected/dispatch_gen_patched.c
        selected_dir = out_dir / "selected"
        _run([py, str(tools_dir / "gen_dispatch_table.py"), str(lift_dir), str(selected_dir)])
        gen_dispatch = selected_dir / "dispatch_gen.c"
        patched_dispatch = selected_dir / "dispatch_gen_patched.c"
        if gen_dispatch.is_file():
            gen_dispatch.replace(patched_dispatch)

        # 6. filelist.txt
        _run([py, str(tools_dir / "gen_filelist.py"), str(game_root), str(out_dir / "filelist.txt")])

        # 7. calibration/cal_layout.h
        write_cal_layout_stub(
            out_dir / "calibration" / "cal_layout.h",
            image_size=image_size,
            image_sha_hex=image_sha_hex,
        )

    produced: list[Path] = []
    missing: list[str] = []
    for rel in REQUIRED_FILES:
        path = out_dir / rel
        if path.is_file():
            produced.append(path)
        else:
            missing.append(rel)
    if missing:
        raise RuntimeError(f"gen_frozen_aux did not produce required file(s): {', '.join(missing)}")
    return produced


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--elf", type=Path, required=True, help="Path to user game ELF (e.g. ME1/LTCG-BioGame.elf)")
    ap.add_argument("--lift-dir", type=Path, required=True, help="PS4Recomp lift output directory containing code_*.s")
    ap.add_argument("--game-root", type=Path, required=True, help="Game data directory for filelist.txt (e.g. <dump>/ME1)")
    ap.add_argument("--out", type=Path, required=True, help="Output frozen_aux directory")
    ap.add_argument("--names", type=Path, default=None, help="Optional aerolib.csv NID name table")
    ap.add_argument("--image-size", type=int, default=0, help="Optional guest_image.bin size for cal_layout.h stub")
    ap.add_argument("--image-sha", default="", help="Optional guest_image.bin SHA-256 hex for cal_layout.h stub")
    args = ap.parse_args(argv)
    try:
        produced = generate_frozen_aux(
            args.elf,
            args.lift_dir,
            args.game_root,
            args.out,
            names_csv=args.names,
            image_size=args.image_size,
            image_sha_hex=args.image_sha,
        )
    except (OSError, ValueError, KeyError, RuntimeError, struct.error, json.JSONDecodeError) as exc:
        ap.exit(1, f"gen_frozen_aux: {exc}\n")
    print(f"generated {len(produced)} required frozen_aux files in {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
