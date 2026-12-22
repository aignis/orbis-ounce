#!/usr/bin/env python3
"""Check host tools and install the pinned PS4Recomp dependency."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any


TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
DEPS_FILE = TOOLS_DIR / "deps.json"

TIPS = {
    "en": {
        "git": "Install Git for Windows (or git) and add it to PATH.",
        "python": "Install Python 3 and add python to PATH.",
        "Pillow": "Install Pillow with: python -m pip install Pillow",
        "go": "Install the Go toolchain and add go to PATH.",
        "wsl": "Install WSL and a Linux distribution; see https://learn.microsoft.com/windows/wsl/install.",
        "devkitA64": "Install devkitPro/devkitA64 in WSL (pacman -S devkitA64).",
        "elf2nro": "Install devkitPro tools in WSL (pacman -S switch-tools).",
        "nacptool": "Install devkitPro tools in WSL (pacman -S switch-tools).",
        "ps4recomp": "Run this script to clone the pinned PS4Recomp dependency, then build its relifter if needed.",
    },
    "es": {
        "git": "Instala Git y añádelo a PATH.",
        "python": "Instala Python 3 y añade python a PATH.",
        "Pillow": "Instala Pillow con: python -m pip install Pillow",
        "go": "Instala Go y añade go a PATH.",
        "wsl": "Instala WSL y una distribución de Linux: https://learn.microsoft.com/windows/wsl/install.",
        "devkitA64": "Instala devkitPro/devkitA64 en WSL (pacman -S devkitA64).",
        "elf2nro": "Instala las herramientas devkitPro en WSL (pacman -S switch-tools).",
        "nacptool": "Instala las herramientas devkitPro en WSL (pacman -S switch-tools).",
        "ps4recomp": "Ejecuta este script para clonar la versión fijada de PS4Recomp y compila el relifter si lo necesitas.",
    },
}


def load_config(path: Path = DEPS_FILE) -> dict[str, Any]:
    config = json.loads(path.read_text(encoding="utf-8"))
    if config.get("schema") != 1 or not isinstance(config.get("ps4recomp"), dict):
        raise ValueError(f"Unsupported dependency config schema: {path}")
    return config


def _wsl_has(executable: str) -> bool:
    if sys.platform != "win32":
        return shutil.which(executable) is not None
    if shutil.which("wsl") is None:
        return False
    try:
        result = subprocess.run(
            ["wsl", "bash", "-lc", f"command -v {executable} >/dev/null 2>&1"],
            capture_output=True, text=True, timeout=10,
        )
        return result.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def check_prerequisites(repo_root: Path = REPO_ROOT) -> dict[str, bool]:
    try:
        import PIL  # noqa: F401
        pillow = True
    except ImportError:
        pillow = False
    env_recomp = os.environ.get("PS4RECOMP")
    ps4recomp = bool(
        (env_recomp and (Path(env_recomp).expanduser().exists() or shutil.which(env_recomp)))
        or shutil.which("ps4-recomp")
        or shutil.which("ps4recomp")
        or (repo_root / "deps" / "PS4Recomp").is_dir()
    )
    return {
        "git": shutil.which("git") is not None,
        "python": sys.executable is not None,
        "Pillow": pillow,
        "go": shutil.which("go") is not None,
        "wsl": sys.platform != "win32" or shutil.which("wsl") is not None,
        "devkitA64": shutil.which("aarch64-none-elf-gcc") is not None or _wsl_has("aarch64-none-elf-gcc"),
        "elf2nro": shutil.which("elf2nro") is not None or _wsl_has("elf2nro"),
        "nacptool": shutil.which("nacptool") is not None or _wsl_has("nacptool"),
        "ps4recomp": ps4recomp,
    }


def install_ps4recomp(dest: Path, dependency: dict[str, Any], run=subprocess.run) -> tuple[bool, str]:
    dest = dest.resolve()
    commit = str(dependency["commit"])
    if dest.exists():
        if not (dest / ".git").exists():
            return False, f"Destination exists but is not a Git checkout: {dest}"
        try:
            head = run(["git", "-C", str(dest), "rev-parse", "HEAD"], capture_output=True, text=True)
        except OSError as exc:
            return False, f"Git is unavailable: {exc}"
        if head.returncode == 0 and head.stdout.strip().lower() == commit.lower():
            return True, f"PS4Recomp already at pinned commit {commit}."
        try:
            fetch = run(["git", "-C", str(dest), "fetch", "origin", str(dependency["branch"])], capture_output=True, text=True)
        except OSError as exc:
            return False, f"Git is unavailable: {exc}"
        if fetch.returncode != 0:
            return False, fetch.stderr.strip() or "Could not fetch PS4Recomp."
    else:
        dest.parent.mkdir(parents=True, exist_ok=True)
        try:
            clone = run(["git", "clone", "--branch", str(dependency["branch"]), str(dependency["url"]), str(dest)], capture_output=True, text=True)
        except OSError as exc:
            return False, f"Git is unavailable: {exc}"
        if clone.returncode != 0:
            return False, clone.stderr.strip() or "Could not clone PS4Recomp."
    try:
        checkout = run(["git", "-C", str(dest), "checkout", "--detach", commit], capture_output=True, text=True)
    except OSError as exc:
        return False, f"Git is unavailable: {exc}"
    if checkout.returncode != 0:
        return False, checkout.stderr.strip() or f"Could not check out pinned commit {commit}."
    return True, f"PS4Recomp checked out at pinned commit {commit}: {dest}"


def build_relifter(dest: Path, run=subprocess.run) -> tuple[bool, str]:
    if shutil.which("go") is None:
        return False, "Go is not installed; cannot build the relifter."
    output = dest / "bin" / "t2213"
    output.parent.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update({"GOOS": "linux", "GOARCH": "amd64"})
    result = run(["go", "build", "-o", str(output), "./cmd/t2213"], cwd=str(dest), env=env, capture_output=True, text=True)
    if result.returncode != 0:
        return False, result.stderr.strip() or "Relifter build failed."
    return True, "PS4Recomp relifter built successfully."


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-only", action="store_true", help="Only inspect prerequisites; do not clone or build")
    parser.add_argument("--json", action="store_true", help="Print structured JSON")
    parser.add_argument("--dest", type=Path, default=None, help="PS4Recomp checkout path")
    parser.add_argument("--lang", choices=("en", "es"), default="en")
    parser.add_argument("--build-relifter", action="store_true", help="Build the Go relifter after checkout")
    args = parser.parse_args(argv)

    config = load_config()
    dependency = config["ps4recomp"]
    dest = (args.dest or REPO_ROOT / dependency["default_path"]).resolve()
    checks = check_prerequisites()
    messages: list[str] = []
    failed: list[str] = []
    if not args.check_only and not checks["git"]:
        messages.append(f"[missing] git: {TIPS[args.lang]['git']}")
        failed.append("git")
    elif not args.check_only:
        ok, message = install_ps4recomp(dest, dependency)
        messages.append(message)
        if ok and args.build_relifter:
            ok, message = build_relifter(dest)
            messages.append(message)
        if not ok:
            failed.append(message)
        checks["ps4recomp"] = ok
    for name, available in checks.items():
        if not available:
            failed.append(name)
            messages.append(f"[missing] {name}: {TIPS[args.lang][name]}")
    payload = {"schema": 1, "ok": not failed, "prerequisites": checks, "missing": [k for k, v in checks.items() if not v], "messages": messages, "destination": str(dest)}
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        for name, available in checks.items():
            print(f"[{ 'ok' if available else 'missing' }] {name}")
        for message in messages:
            print(message)
        if failed:
            print("Host setup is incomplete. See the install tips above.")
    return 0 if not failed else 1


if __name__ == "__main__":
    raise SystemExit(main())
