#!/usr/bin/env python3
"""Index a read-only ME1 root into JSON and a portable C /app0 file catalog.

Reads file names and sizes, not file contents. The index is relocatable from a
Windows dump to an SD card; it contains no absolute root or embedded game bytes.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import os
import stat
from pathlib import Path


def collect(root: Path) -> list[dict]:
    if not root.is_dir():
        raise ValueError(f"game root is not a directory: {root}")
    found = {}
    def walk_error(error: OSError) -> None:
        raise error
    for base, dirs, files in os.walk(root, followlinks=False, onerror=walk_error):
        dirs.sort()
        files.sort()
        for name in dirs + files:
            path = Path(base) / name
            info = path.lstat()
            if path.is_symlink() or getattr(info, "st_file_attributes", 0) & 0x400:
                raise ValueError(f"linked/reparse entry needs explicit handling: {path}")
        for name in files:
            path = Path(base) / name
            if not stat.S_ISREG(path.lstat().st_mode):
                raise ValueError(f"non-regular asset file: {path}")
            relative = path.relative_to(root).as_posix()
            if not relative.isascii() or len(relative) >= 4096 or any(not 32 <= ord(c) < 127 or c in ':*?"<>|\\' for c in relative):
                raise ValueError(f"unsupported asset path: {relative!r}")
            key = relative.lower()
            if key in found:
                raise ValueError(f"case-insensitive path collision: {relative!r} and {found[key]['path']!r}")
            size = path.stat().st_size
            if size > (1 << 63) - 1:
                raise ValueError(f"file exceeds signed 64-bit offsets: {relative}")
            found[key] = dict(key=key, path=relative, size=size)
    return [found[key] for key in sorted(found)]


HEADER = """/* Generated file catalog. No game contents. */
#ifndef ME1_ASSET_INDEX_H
#define ME1_ASSET_INDEX_H
#include "me1_vfs.h"
extern const Me1VfsEntry me1_asset_catalog[];
extern const size_t me1_asset_catalog_count;
#endif
"""


def render_c(entries: list[dict]) -> str:
    lines = ['/* Generated file names/sizes; mount the original files separately. */', '#include "asset_index.h"', 'const Me1VfsEntry me1_asset_catalog[] = {']
    for e in entries:
        lines.append(f"    {{{json.dumps(e['key'])}, {json.dumps(e['path'])}, UINT64_C({e['size']})}},")
    if not entries:
        lines.append("    {0},")
    lines.extend(["};", f"const size_t me1_asset_catalog_count = {len(entries)};"])
    return "\n".join(lines) + "\n"


def build(root: Path, output: Path) -> dict:
    root, output = root.resolve(), output.resolve()
    if output == root or root in output.parents:
        raise ValueError("output must be outside the original game root")
    if output.exists():
        raise ValueError(f"output already exists: {output}")
    entries = collect(root)
    canonical = json.dumps(entries, sort_keys=True, separators=(",", ":")).encode()
    report = dict(format="me1-sw2.asset-index", version=1, mount="/app0", path_case="ascii-insensitive",
                  summary=dict(files=len(entries), bytes=sum(e["size"] for e in entries),
                               extensions=dict(sorted(Counter(Path(e["path"]).suffix.lower() or "<none>" for e in entries).items()))),
                  catalog_sha256=hashlib.sha256(canonical).hexdigest(), files=entries)
    output.mkdir(parents=True)
    (output / "asset_index.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    (output / "asset_index.h").write_text(HEADER, encoding="utf-8")
    (output / "asset_index.c").write_text(render_c(entries), encoding="utf-8")
    return report


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("game_root", type=Path)
    ap.add_argument("--out", required=True, type=Path)
    args = ap.parse_args()
    try:
        report = build(args.game_root, args.out)
    except (OSError, ValueError) as exc:
        ap.exit(1, f"build_asset_index: {exc}\n")
    print(json.dumps(report["summary"], indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
