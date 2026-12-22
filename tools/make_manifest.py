#!/usr/bin/env python3
"""Generate a sw2_ftp put-batch JSON manifest from local file paths.

Each positional entry is either:
  path/to/file.nro
  path/to/file.nro=REMOTE_NAME_IN_SWITCH

Local paths in the manifest are written relative to the manifest directory
(or --base-dir / cwd when writing to stdout) using POSIX forward slashes.
"""
import argparse
import hashlib
import json
import os
import posixpath
import sys
from pathlib import Path


def sha256_and_size(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    total = 0
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
            total += len(chunk)
    return h.hexdigest(), total


def parse_entry(spec: str) -> tuple[Path, str]:
    if "=" in spec:
        local_raw, remote_raw = spec.rsplit("=", 1)
    else:
        local_raw, remote_raw = spec, ""
    local_path = Path(local_raw)
    if remote_raw:
        remote = remote_raw if remote_raw.startswith("/") else posixpath.join("/switch", remote_raw)
    else:
        remote = posixpath.join("/switch", local_path.name)
    remote = posixpath.normpath(remote).replace("\\", "/")
    return local_path, remote


def rel_posix(target: Path, base_dir: Path) -> str:
    t_res = target.resolve()
    try:
        rel = os.path.relpath(t_res, base_dir.resolve())
    except ValueError:
        rel = str(t_res)
    return rel.replace("\\", "/")


def build_manifest(
    entries: list[str],
    base_dir: Path | None = None,
    archive_nro: list[str] | None = None,
    require_off: bool = False,
) -> dict:
    if not entries:
        raise ValueError("at least one entry is required")
    base = (base_dir or Path.cwd()).resolve()
    files = []
    seen_remotes: set[str] = set()
    for spec in entries:
        local_path, remote = parse_entry(spec)
        if not local_path.is_file():
            raise FileNotFoundError(f"input file not found: {local_path}")
        if remote in seen_remotes:
            raise ValueError(f"duplicate remote target: {remote}")
        seen_remotes.add(remote)
        digest, size = sha256_and_size(local_path)
        files.append({
            "local": rel_posix(local_path, base),
            "remote": remote,
            "sha256": digest,
            "bytes": size,
        })
    manifest: dict = {"files": files}
    if archive_nro:
        manifest["archive_nro"] = list(archive_nro)
    if require_off:
        manifest["require_off"] = True
    return manifest


def write_manifest(manifest: dict, out_path: Path | None = None) -> None:
    text = json.dumps(manifest, indent=2) + "\n"
    if out_path is None:
        sys.stdout.write(text)
    else:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(text, encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Build sw2_ftp put-batch manifest")
    ap.add_argument("entries", nargs="+", help="path or path=name_in_/switch/")
    ap.add_argument("-o", "--out", type=Path, default=None, help="output JSON path (default: stdout)")
    ap.add_argument("--base-dir", type=Path, default=None, help="base directory for relative local paths")
    ap.add_argument("--archive-nro", action="append", default=[], help="NRO name to archive in /switch/old/")
    ap.add_argument("--require-off", action="store_true", help="set require_off=true in manifest")
    args = ap.parse_args(argv)

    base_dir = args.base_dir
    if base_dir is None:
        base_dir = args.out.resolve().parent if args.out is not None else Path.cwd()
    manifest = build_manifest(
        args.entries,
        base_dir=base_dir,
        archive_nro=args.archive_nro or None,
        require_off=args.require_off,
    )
    write_manifest(manifest, args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
