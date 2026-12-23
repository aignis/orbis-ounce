#!/usr/bin/env python3
"""Check host tools and install the pinned PS4Recomp dependency."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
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
        "go": "Install Go 1.27.1 or newer and add go to PATH.",
        "wsl": "Install WSL and a Linux distribution; see https://learn.microsoft.com/windows/wsl/install.",
        "devkitA64": "Install devkitPro/devkitA64 in WSL (pacman -S devkitA64).",
        "elf2nro": "Install devkitPro tools in WSL (pacman -S switch-tools).",
        "nacptool": "Install devkitPro tools in WSL (pacman -S switch-tools).",
        "ps4recomp": "Run this script to clone the pinned PS4Recomp dependency, then build its relifter if needed.",
        "libouncevk": "Run this script to download the pinned libouncevk.a release artifact (or pass --ouncevk-lib / OUNCEVK_LIB). For source rebuild, see build/ouncevk/switch2/.",
    },
    "es": {
        "git": "Instala Git y añádelo a PATH.",
        "python": "Instala Python 3 y añade python a PATH.",
        "Pillow": "Instala Pillow con: python -m pip install Pillow",
        "go": "Instala Go 1.27.1 o posterior y añade go a PATH.",
        "wsl": "Instala WSL y una distribución de Linux: https://learn.microsoft.com/windows/wsl/install.",
        "devkitA64": "Instala devkitPro/devkitA64 en WSL (pacman -S devkitA64).",
        "elf2nro": "Instala las herramientas devkitPro en WSL (pacman -S switch-tools).",
        "nacptool": "Instala las herramientas devkitPro en WSL (pacman -S switch-tools).",
        "ps4recomp": "Ejecuta este script para clonar la versión fijada de PS4Recomp y compila el relifter si lo necesitas.",
        "libouncevk": "Ejecuta este script para descargar el artefacto fijado libouncevk.a (o pasa --ouncevk-lib / OUNCEVK_LIB). Para compilar desde fuente, ver build/ouncevk/switch2/.",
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


def _find_tool(executable: str, *default_dirs: Path) -> bool:
    if shutil.which(executable) is not None:
        return True
    return any(shutil.which(executable, path=str(directory)) is not None for directory in default_dirs)


def _devkitpro_dirs(*parts: str) -> list[Path]:
    roots = [Path("/opt/devkitpro")]
    if os.environ.get("DEVKITPRO"):
        roots.insert(0, Path(os.environ["DEVKITPRO"]))
    return [root.joinpath(*parts) for root in roots]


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
        "go": _find_tool("go", Path("/usr/local/go/bin")),
        "wsl": sys.platform != "win32" or shutil.which("wsl") is not None,
        "devkitA64": _find_tool("aarch64-none-elf-gcc", *_devkitpro_dirs("devkitA64", "bin")) or _wsl_has("aarch64-none-elf-gcc"),
        "elf2nro": _find_tool("elf2nro", *_devkitpro_dirs("tools", "bin")) or _wsl_has("elf2nro"),
        "nacptool": _find_tool("nacptool", *_devkitpro_dirs("tools", "bin")) or _wsl_has("nacptool"),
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


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def install_libouncevk(
    dest: Path,
    artifact: dict[str, Any],
    source_path: Path | None = None,
    opener=urllib.request.urlopen,
) -> tuple[bool, str]:
    dest = dest.resolve()
    expected = str(artifact["sha256"]).lower()
    url = str(artifact["url"])
    if source_path is not None:
        src = source_path.expanduser().resolve()
        if not src.is_file():
            return False, f"libouncevk override file not found: {src}"
        actual = sha256_file(src)
        if actual != expected:
            return False, f"libouncevk SHA-256 mismatch for {src}: expected {expected}, got {actual}"
        dest.parent.mkdir(parents=True, exist_ok=True)
        if src != dest:
            shutil.copy2(src, dest)
        return True, f"libouncevk.a verified and installed from override ({actual[:12]}): {dest}"
    if dest.is_file():
        actual = sha256_file(dest)
        if actual == expected:
            return True, f"libouncevk.a already installed with pinned SHA-256 {expected[:12]}: {dest}"
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    try:
        with opener(url, timeout=60) as resp, tmp.open("wb") as out:
            shutil.copyfileobj(resp, out)
    except urllib.error.HTTPError as exc:
        if tmp.exists():
            tmp.unlink()
        if exc.code == 404:
            return False, (
                f"libouncevk.a release artifact not yet uploaded (HTTP 404): {url}. "
                f"Upload it with SHA-256 {expected} (commit {artifact['commit']}), "
                f"pass --ouncevk-lib / OUNCEVK_LIB, or rebuild from source via build/ouncevk/switch2/."
            )
        return False, f"Failed downloading libouncevk.a from {url}: HTTP {exc.code}"
    except (OSError, urllib.error.URLError) as exc:
        if tmp.exists():
            tmp.unlink()
        return False, f"Failed downloading libouncevk.a from {url}: {exc}"
    actual = sha256_file(tmp)
    if actual != expected:
        tmp.unlink()
        return False, f"Downloaded libouncevk.a SHA-256 mismatch: expected {expected}, got {actual}"
    tmp.replace(dest)
    return True, f"libouncevk.a downloaded and verified ({actual[:12]}): {dest}"


def build_relifter(dest: Path, run=subprocess.run) -> tuple[bool, str]:
    if shutil.which("go") is None:
        return False, f"Go 1.27.1 or newer is required; cannot build the relifter."
    output = dest / ("ps4-recomp.exe" if os.name == "nt" else "ps4-recomp")
    output.parent.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    result = run(["go", "build", "-o", str(output), "./cmd/ps4-recomp"], cwd=str(dest), env=env, capture_output=True, text=True)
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
    parser.add_argument("--ouncevk-lib", type=Path, default=None, help="Local path to prebuilt libouncevk.a (verified by SHA-256)")
    args = parser.parse_args(argv)

    config = load_config()
    dependency = config["ps4recomp"]
    dest = (args.dest or REPO_ROOT / dependency["default_path"]).resolve()
    ouncevk_cfg = config.get("libouncevk")
    ouncevk_override = args.ouncevk_lib or (Path(os.environ["OUNCEVK_LIB"]) if os.environ.get("OUNCEVK_LIB") else None)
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
    if not args.check_only and isinstance(ouncevk_cfg, dict):
        ouncevk_dest = REPO_ROOT / ouncevk_cfg["default_path"]
        ok_vk, msg_vk = install_libouncevk(ouncevk_dest, ouncevk_cfg, source_path=ouncevk_override)
        messages.append(msg_vk)
        if not ok_vk:
            failed.append(msg_vk)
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
