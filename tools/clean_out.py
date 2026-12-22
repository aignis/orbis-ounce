#!/usr/bin/env python3
"""Cleanup guardian (#967) for out/ directories.

Scans build/noncorpus/*.json, build/corpus/, and tools/banco/ for references to
out/<dir> and blocks deletion of any directory with references > 0 or #967 protection.
Defaults to --dry-run.
"""

from __future__ import annotations

import argparse
import re
import shutil
import sys
from collections import defaultdict
from pathlib import Path

OUT_REF_RE = re.compile(r"out[/\\]([A-Za-z0-9._-]+)")
SCAN_SUFFIXES = {".json", ".py", ".md", ".txt", ".cfg", ".rsp", ".sh"}
STATIC_PROTECTED = {"banco", "tanda-b", "control"}


def repo_root() -> Path:
    return Path(__file__).resolve().parents[1]


def default_out_root(root: Path) -> Path:
    for candidate in [
        root / "out",
        Path("/mnt/v/masseffect/me1-sw2/out"),
        Path("V:/masseffect/me1-sw2/out"),
    ]:
        if candidate.is_dir():
            return candidate
    return root / "out"


def collect_scan_files(root: Path) -> list[Path]:
    files: list[Path] = []
    noncorpus = root / "build/noncorpus"
    if noncorpus.is_dir():
        files.extend(sorted(noncorpus.glob("*.json")))
    for rel in ["build/corpus", "tools/banco"]:
        base = root / rel
        if base.is_dir():
            for p in sorted(base.rglob("*")):
                if p.is_file() and p.suffix.lower() in SCAN_SUFFIXES and "__pycache__" not in p.parts:
                    files.append(p)
    return files


def scan_references(root: Path) -> dict[str, dict[str, int]]:
    """Return {out_subdir_name: {relative_file_path: ref_count}}."""
    refs: dict[str, dict[str, int]] = defaultdict(lambda: defaultdict(int))
    for path in collect_scan_files(root):
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        rel = path.relative_to(root).as_posix()
        for match in OUT_REF_RE.finditer(text):
            refs[match.group(1)][rel] += 1
    return refs


def recent_tanda_dirs(out_root: Path, keep_last: int = 4) -> set[str]:
    if not out_root.is_dir():
        return set()
    tandas = [
        p for p in out_root.iterdir()
        if p.is_dir() and not p.is_symlink() and p.name.startswith("tanda") and p.name != "tanda-b"
    ]
    tandas.sort(key=lambda p: p.stat().st_mtime, reverse=True)
    return {p.name for p in tandas[:keep_last]}


def normalize_target(raw: str) -> str:
    cleaned = raw.strip().replace("\\", "/").rstrip("/")
    if cleaned.startswith("out/"):
        cleaned = cleaned[4:]
    if "/" in cleaned or cleaned in ("", ".", ".."):
        raise ValueError(f"Target must be a top-level out/ folder name, got: {raw}")
    return cleaned


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("targets", nargs="*", help="Top-level out/ folder name(s) to check or delete.")
    p.add_argument("--root", type=Path, default=repo_root(), help="Repository root containing build/ and tools/.")
    p.add_argument("--out-root", type=Path, help="Path to out/ directory.")
    p.add_argument("--dry-run", action="store_true", default=True, help="Report only; never delete (default).")
    p.add_argument("--execute", action="store_true", help="Actually delete unreferenced, non-protected targets.")
    return p.parse_args()


def main() -> int:
    args = parse_args()
    root = args.root.resolve()
    out_root = (args.out_root or default_out_root(root)).resolve()
    dry_run = not args.execute

    refs = scan_references(root)
    protected_names = set(STATIC_PROTECTED) | recent_tanda_dirs(out_root)

    if not args.targets:
        referenced_dirs = sorted(refs)
        print(f"DRY_RUN={dry_run} out_root={out_root}")
        print(f"Referenced out/ folders ({len(referenced_dirs)}):")
        for name in referenced_dirs:
            total = sum(refs[name].values())
            print(f"  BLOCKED {name}: refs={total} files={len(refs[name])}")
        return 0

    blocked = False
    approved: list[str] = []
    for raw in args.targets:
        name = normalize_target(raw)
        file_counts = refs.get(name, {})
        total_refs = sum(file_counts.values())
        reasons: list[str] = []
        if total_refs > 0:
            sample = ", ".join(f"{k}({v})" for k, v in sorted(file_counts.items())[:5])
            reasons.append(f"refs={total_refs} [{sample}]")
        if name in protected_names or name.startswith("control"):
            reasons.append("protected(#967)")

        target_path = out_root / name
        if target_path.is_symlink():
            reasons.append("symlink_refused")

        if reasons:
            blocked = True
            print(f"BLOCKED: {name} ({'; '.join(reasons)})")
        else:
            approved.append(name)
            print(f"OK_TO_DELETE: {name} (refs=0)")

    if blocked:
        print("ABORTED: one or more targets are referenced or protected; nothing deleted.", file=sys.stderr)
        return 2

    if dry_run:
        print(f"DRY_RUN: would delete {len(approved)} folder(s); pass --execute to remove.")
        return 0

    for name in approved:
        target_path = out_root / name
        if not target_path.exists():
            print(f"SKIP_MISSING: {target_path}")
            continue
        if not target_path.is_dir():
            print(f"SKIP_NOT_DIR: {target_path}")
            continue
        shutil.rmtree(target_path)
        print(f"DELETED: {target_path}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
