#!/usr/bin/env python3
"""Build the exact corpus override manifest consumed by build/noncorpus/compose.py."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BASE = ROOT / "build" / "noncorpus" / "corpus.json"
MACHO_CONVERTER = ROOT / "tools" / "macho_asm_to_elf.py"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def base_code_names(path: Path) -> tuple[str, list[str]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    objects = data.get("objects")
    if not isinstance(objects, dict):
        raise ValueError(f"base corpus has no objects mapping: {path}")
    names = sorted(
        name for name in objects
        if Path(name).name.startswith("code_") and Path(name).name.endswith(".o")
    )
    if len(names) != 465:
        raise ValueError(f"base corpus must list 465 code_*.o objects, found {len(names)}")
    return str(data["reference_sha256"]), names


def assemble(lift_dir: Path, compiler: str) -> Path:
    sources = sorted(lift_dir.glob("code_*.s"))
    synth = lift_dir / "guest_modules_synth.s"
    if synth.is_file():
        sources.append(synth)
    if not sources:
        raise ValueError(f"--assemble requested but no .s sources were found in {lift_dir}")
    executable = shutil.which(compiler)
    if not executable:
        raise ValueError(f"assembler compiler not found on PATH: {compiler}")
    out_dir = lift_dir.parent / (lift_dir.name + "-elf")
    out_dir.mkdir(parents=True, exist_ok=True)
    for source in sources:
        converted = out_dir / source.name
        obj = out_dir / (source.stem + ".o")
        subprocess.run([sys.executable, str(MACHO_CONVERTER), str(source), str(converted)], check=True)
        args = [executable]
        if "clang" in Path(executable).name.lower():
            args.append("--target=aarch64-none-elf")
        args += ["-march=armv8.5-a", "-c", str(converted), "-o", str(obj)]
        subprocess.run(args, check=True)
    return out_dir


def generate(lift_dir: Path, output: Path, base_corpus: Path, assemble_sources: bool, compiler: str) -> dict:
    lift_dir = lift_dir.resolve()
    if assemble_sources:
        assemble(lift_dir, compiler)
    reference_sha, expected_names = base_code_names(base_corpus)
    search_dirs = [lift_dir.parent / (lift_dir.name + "-elf"), lift_dir]
    objects: dict[str, str] = {}
    found_names: set[str] = set()
    for name in expected_names:
        filename = Path(name).name
        candidates = [directory / filename for directory in search_dirs]
        found = next((path.resolve() for path in candidates if path.is_file()), None)
        if found is not None:
            objects[str(found)] = sha256(found)
            found_names.add(name)
    if not objects:
        raise ValueError(f"no code_*.o corpus objects found in {lift_dir} (use --assemble for .s files)")
    missing = sorted(set(expected_names) - found_names)
    if missing:
        raise ValueError(f"corpus is incomplete: found {len(objects)} of 465 required code_*.o objects; first missing: {missing[0]}")
    # Include any extra emitted code_*.o chunks (e.g. newer PS4Recomp emitting 494+ chunks)
    # and guest_modules_synth.o when present alongside the required 465 base slots.
    seen_basenames = {Path(name).name for name in found_names}
    for directory in search_dirs:
        if not directory.is_dir():
            continue
        extras = sorted(directory.glob("code_*.o"))
        synth = directory / "guest_modules_synth.o"
        if synth.is_file():
            extras.append(synth)
        for path in extras:
            if path.name not in seen_basenames:
                objects[str(path.resolve())] = sha256(path.resolve())
                seen_basenames.add(path.name)
    manifest = {"reference_sha256": reference_sha, "objects": objects}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lift-dir", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--base-corpus", type=Path, default=DEFAULT_BASE)
    parser.add_argument("--assemble", action="store_true", help="convert Mach-O .s files and assemble them")
    parser.add_argument("--compiler", default="aarch64-none-elf-gcc", help="AArch64 ELF compiler (default: aarch64-none-elf-gcc)")
    args = parser.parse_args(argv)
    try:
        manifest = generate(args.lift_dir, args.out, args.base_corpus, args.assemble, args.compiler)
    except (OSError, ValueError, KeyError, json.JSONDecodeError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"error: {exc}\n")
    print(f"wrote {args.out}: {len(manifest['objects'])} objects")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
