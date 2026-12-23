#!/usr/bin/env python3
"""Generic single-view Game-to-NRO Wizard (Draft B) for orbis-ounce.

Reads a per-game build-config.json (e.g. from orbis-ounce-mele) and provides:
  - A compact Windows tkinter/ttk GUI (default: English, live EN/ES toggle).
  - Profiles can require dependencies such as Pillow for icon conversion.
  - End-to-end corpus / build_nro.py execution when toolchain & build dir are set.
  - A headless --cli / --check-only mode for WSL, CI, and automation.

No proprietary game files, logos, or keys are bundled.
"""

from __future__ import annotations

import argparse
import hashlib
import shlex
import json
import struct
import shutil
import subprocess
import sys
import tempfile
import threading
import os
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable


I18N: dict[str, dict[str, str]] = {
    "en": {
        "folders": "Folders",
        "output_dir": "Output folder",
        "build_dir": "WSL build dir (auto — optional override)",
        "browse": "Browse…",
        "folder_btn": "Folder…",
        "elf_btn": "Pick .elf…",
        "metadata": "NRO Metadata",
        "title": "Title:",
        "author": "Author:",
        "version": "Version:",
        "logo": "Logo:",
        "logo_auto": "auto",
        "logo_manual": "manual",
        "logo_extracted": "extracted",
        "logo_missing": "not found",
        "exec_none": "Executable: (not selected)",
        "exec_prefix": "Executable:",
        "steps": "Build Progress (8 Stages)",
        "prereqs": "Prerequisites Checklist",
        "prereq_dump": "Game dump (ELF SHA-256 + required folders)",
        "prereq_py_pillow": "Python + Pillow",
        "prereq_go": "Go 1.27.1+",
        "prereq_devkita64": "devkitA64 (aarch64-none-elf-gcc)",
        "prereq_elf2nro": "elf2nro",
        "prereq_nacptool": "nacptool",
        "prereq_ps4recomp": "PS4Recomp (cf1c15da)",
        "prereq_libouncevk": "libouncevk.a (o2o-63a8982 · 5c140618…)",
        "prereq_wsl": "WSL2 (run: wsl --install if missing)" if sys.platform == "win32" else "Native Linux",
        "wsl_missing_hint": "[warn] WSL2 not found on Windows. Run 'wsl --install' in an elevated PowerShell and reboot.",
        "prereq_summary_ok": "All {ready}/{total} prerequisites ready — click Generate NRO to build.",
        "prereq_summary_miss": "{ready}/{total} ready · {miss} missing: {names}",
        "prereq_dump_pending": "select dump",
        "step_0": "1. Dump validation & Icon/NACP extraction (10%)",
        "step_1": "2. PS4Recomp lift (ps4-recomp build) (25%)",
        "step_2": "3. Generate frozen_aux (9 files) (35%)",
        "step_3": "4. Assemble lifted corpus (55%)",
        "step_4": "5. Compile noncorpus + libvideocore-source.a (75%)",
        "step_5": "6. Providers (profiler, libgcc, libouncevk) (85%)",
        "step_6": "7. Link (compose.py) & package elf2nro (95%)",
        "step_7": "8. Verify NRO (check_nro.py --require-icon) (100%)",
        "check_btn": "Check dump",
        "gen_btn": "Generate NRO",
        "ready": "Ready — complete checklist above to build.",
        "dump_missing_warn": "Select the dump folder or an .elf/eboot.bin first.",
        "dump_valid": "Dump validated — click Generate NRO to start.",
        "dump_invalid": "Dump is missing required files. Check the log.",
        "check_done": "Validation complete.",
        "prep_done": "Complete — NRO verified. Review the SD copy guide in the log.",
        "err_check": "Build/validation failed. Check the log.",
        "lang_label": "UI:",
        "sd_header": "=== WHAT TO COPY TO YOUR SWITCH 2 SD CARD ===",
        "intro_1": "orbis-ounce wizard ready",
        "intro_2": "Complete the prerequisites checklist above, then click Generate NRO.",
        "pick_dump_title": "Select dump root folder",
        "pick_out_title": "Select output folder",
        "pick_elf_title": "Select PS4 executable (.elf / eboot.bin)",
        "pick_build_title": "Select build directory",
        "s1_run": "[1/8] Validating dump & extracting Icon/NACP…",
        "s2_run": "[2/8] Running PS4Recomp lift…",
        "s3_run": "[3/8] Generating frozen_aux (9 files)…",
        "s4_run": "[4/8] Assembling lifted corpus…",
        "s5_run": "[5/8] Compiling noncorpus + libvideocore-source.a…",
        "s6_run": "[6/8] Verifying providers (profiler, libgcc, libouncevk)…",
        "s7_run": "[7/8] Linking (compose.py) & packaging elf2nro…",
        "s8_run": "[8/8] Verifying NRO (check_nro.py --require-icon)…",
        "s5_skip": "[err] build_nro.py -> no --build-dir provided; no NRO was generated",
        "corpus_hint": "[info] corpus step  -> run PS4Recomp + scripts/assemble-lift.ps1 if corpus objects are not yet built",
        "no_dump": "[info] dump         -> not selected (check-only)",
        "nacp_missing": "[warn] nacptool not found; skipping .nacp generation",
        "detected_games": "Detected games",
        "detect_games": "Detect Games",
        "corpus_step": "Run PS4Recomp corpus step",
        "setup_deps": "Setup Dependencies",
        "cancel": "Cancel",
        "select_dump_scan": "Select a dump folder to scan",
        "no_games_detected": "No games detected",
        "no_executable_found": "No PS4 executable was found in this folder.",
        "no_additional_notes": "No additional notes.",
        "generic_note": "Generic PS4 executable: {path}",
        "build_cancelled": "Build cancelled.",
        "export_log": "Export build log",
        "choose_sd_root": "Choose SD card root",
        "open_output": "Open Output",
        "prepare_sd": "Prepare SD Structure",
        "status_supported": "Supported",
        "status_experimental": "Experimental",
        "status_not_supported": "Not yet supported",
        "status_unknown": "Unknown",
    },
    "es": {
        "detected_games": "Juegos detectados",
        "detect_games": "Detectar juegos",
        "corpus_step": "Ejecutar paso de corpus de PS4Recomp",
        "setup_deps": "Instalar dependencias",
        "cancel": "Cancelar",
        "select_dump_scan": "Selecciona una carpeta de dump para analizar",
        "no_games_detected": "No se detectaron juegos",
        "no_executable_found": "No se encontró ningún ejecutable de PS4 en esta carpeta.",
        "no_additional_notes": "Sin notas adicionales.",
        "generic_note": "Ejecutable genérico de PS4: {path}",
        "build_cancelled": "Compilación cancelada.",
        "export_log": "Exportar registro de compilación",
        "choose_sd_root": "Seleccionar la raíz de la tarjeta SD",
        "open_output": "Abrir carpeta de salida",
        "prepare_sd": "Preparar estructura de la SD",
        "status_supported": "Compatible",
        "status_experimental": "Experimental",
        "status_not_supported": "Aún no compatible",
        "status_unknown": "Desconocido",
        "folders": "Carpetas",
        "output_dir": "Carpeta de salida",
        "build_dir": "Carpeta build WSL (auto — opcional)",
        "browse": "Examinar…",
        "folder_btn": "Carpeta…",
        "elf_btn": "Elegir .elf…",
        "metadata": "Metadatos del NRO",
        "title": "Título:",
        "author": "Autor:",
        "version": "Versión:",
        "logo": "Logo:",
        "logo_auto": "auto",
        "logo_manual": "manual",
        "logo_extracted": "extraído",
        "logo_missing": "no encontrado",
        "exec_none": "Ejecutable: (sin seleccionar)",
        "exec_prefix": "Ejecutable:",
        "steps": "Progreso de compilación (8 pasos)",
        "prereqs": "Lista de requisitos",
        "prereq_dump": "Dump del juego (ELF SHA-256 + carpetas)",
        "prereq_py_pillow": "Python + Pillow",
        "prereq_go": "Go 1.27.1+",
        "prereq_devkita64": "devkitA64 (aarch64-none-elf-gcc)",
        "prereq_elf2nro": "elf2nro",
        "prereq_nacptool": "nacptool",
        "prereq_ps4recomp": "PS4Recomp (cf1c15da)",
        "prereq_libouncevk": "libouncevk.a (o2o-63a8982 · 5c140618…)",
        "prereq_wsl": "WSL2 (ejecuta: wsl --install si falta)" if sys.platform == "win32" else "Linux nativo",
        "wsl_missing_hint": "[warn] No se encontró WSL2 en Windows. Ejecuta 'wsl --install' en PowerShell como administrador y reinicia.",
        "prereq_summary_ok": "Todos los requisitos listos ({ready}/{total}) — pulsa Generar NRO para compilar.",
        "prereq_summary_miss": "{ready}/{total} listos · {miss} faltan: {names}",
        "prereq_dump_pending": "elegir dump",
        "step_0": "1. Validar dump y extraer icono/NACP (10%)",
        "step_1": "2. Lift PS4Recomp (ps4-recomp build) (25%)",
        "step_2": "3. Generar frozen_aux (9 archivos) (35%)",
        "step_3": "4. Ensamblar corpus (55%)",
        "step_4": "5. Compilar noncorpus + libvideocore-source.a (75%)",
        "step_5": "6. Providers (profiler, libgcc, libouncevk) (85%)",
        "step_6": "7. Enlazar (compose.py) y empaquetar elf2nro (95%)",
        "step_7": "8. Verificar NRO (check_nro.py --require-icon) (100%)",
        "check_btn": "Comprobar dump",
        "gen_btn": "Generar NRO",
        "ready": "Listo — completa los requisitos anteriores para compilar.",
        "dump_missing_warn": "Selecciona primero la carpeta del dump o un .elf/eboot.bin.",
        "dump_valid": "Dump válido — pulsa Generar NRO para iniciar.",
        "dump_invalid": "El dump no cumple los requisitos. Revisa el registro.",
        "check_done": "Comprobación completada.",
        "prep_done": "Completado — NRO verificado. Revisa la guía SD en el registro.",
        "err_check": "Error en la compilación/comprobación. Revisa el registro.",
        "lang_label": "Idioma:",
        "sd_header": "=== QUÉ COPIAR A LA SD DE SWITCH 2 ===",
        "intro_1": "orbis-ounce wizard listo",
        "intro_2": "Completa la lista de requisitos de arriba y luego pulsa Generar NRO.",
        "pick_dump_title": "Seleccionar carpeta raíz del dump",
        "pick_out_title": "Seleccionar carpeta de salida",
        "pick_elf_title": "Seleccionar ejecutable PS4 (.elf / eboot.bin)",
        "pick_build_title": "Seleccionar carpeta build",
        "s1_run": "[1/8] Validando dump y extrayendo icono/NACP…",
        "s2_run": "[2/8] Ejecutando lift PS4Recomp…",
        "s3_run": "[3/8] Generando frozen_aux (9 archivos)…",
        "s4_run": "[4/8] Ensamblando corpus…",
        "s5_run": "[5/8] Compilando noncorpus + libvideocore-source.a…",
        "s6_run": "[6/8] Verificando providers (profiler, libgcc, libouncevk)…",
        "s7_run": "[7/8] Enlazando (compose.py) y empaquetando elf2nro…",
        "s8_run": "[8/8] Verificando NRO (check_nro.py --require-icon)…",
        "s5_skip": "[err] build_nro.py -> falta --build-dir; no se generó ningún NRO",
        "corpus_hint": "[info] corpus step  -> ejecuta PS4Recomp + scripts/assemble-lift.ps1 si el corpus aún no está compilado",
        "no_dump": "[info] dump         -> no seleccionado (solo comprobación)",
        "nacp_missing": "[warn] nacptool no disponible; se omite generación de .nacp",
    },
}


@dataclass
class DetectedGame:
    id: str
    name: str
    title_id: str | None
    version: str | None
    elf_path: Path
    size_bytes: int
    sha256: str | None
    has_icon: bool
    status: str
    notes: str = ""
    notes_en: str = ""
    notes_es: str = ""
    build_config: Path | None = None


def read_sfo(path: Path) -> dict[str, str]:
    """Read the string fields used by the wizard from a PS4 param.sfo."""
    try:
        data = path.read_bytes()
        if len(data) < 20 or data[:4] != b"\x00PSF":
            return {}
        _, _, key_start, data_start, count = struct.unpack_from("<4sIIII", data, 0)
        result: dict[str, str] = {}
        for i in range(count):
            pos = 20 + i * 16
            if pos + 16 > len(data):
                break
            key_off, fmt, length, _max_len, value_off = struct.unpack_from("<HHIII", data, pos)
            key_pos, value_pos = key_start + key_off, data_start + value_off
            if key_pos >= len(data) or value_pos + length > len(data):
                continue
            key_end = data.find(b"\0", key_pos)
            if key_end < 0:
                continue
            key = data[key_pos:key_end].decode("utf-8", "replace")
            if fmt in (0x0004, 0x0204):
                value = data[value_pos:value_pos + length].split(b"\0", 1)[0].decode("utf-8", "replace").strip()
                if key and value:
                    result[key] = value
        return result
    except (OSError, ValueError, ImportError, struct.error):
        return {}


def _file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def detect_games(dump_root: Path, catalog_path: Path | None = None, profile: "GameProfile | None" = None) -> list[DetectedGame]:
    """Detect entries from a game catalog, or generic PS4 executables."""
    root = Path(dump_root)
    if not root.is_dir():
        return []
    sfo = read_sfo(root / "sce_sys" / "param.sfo")
    title_id = sfo.get("TITLE_ID")
    version = sfo.get("APP_VER") or sfo.get("VERSION")
    has_icon = (root / "sce_sys" / "icon0.png").is_file()
    found: list[DetectedGame] = []
    if catalog_path is not None:
        catalog_file = Path(catalog_path).resolve()
        catalog = json.loads(catalog_file.read_text(encoding="utf-8-sig"))
        if catalog.get("schema") != 1 or not isinstance(catalog.get("entries"), list):
            raise ValueError(f"Unsupported catalog schema: {catalog_file}")
        for entry in catalog["entries"]:
            rel = entry.get("elf_relpath")
            if not rel:
                continue
            path = root / rel
            if not path.is_file():
                continue
            digest = _file_sha256(path)
            status = str(entry.get("status", "Unknown"))
            expected = entry.get("expected_sha256")
            notes_en = str(entry.get("notes_en", ""))
            notes_es = str(entry.get("notes_es", ""))
            if expected and digest.lower() != str(expected).lower():
                status = "Unknown"
                notes_en = "Executable SHA-256 did not match the catalog reference."
                notes_es = "El SHA-256 del ejecutable no coincide con la referencia del catálogo."
            build_config = entry.get("build_config")
            found.append(DetectedGame(
                str(entry.get("id", path.stem)), str(entry.get("name", path.stem)), title_id, version,
                path, path.stat().st_size, digest, has_icon, status,
                notes_en if notes_en else notes_es, notes_en, notes_es,
                (catalog_file.parent / build_config).resolve() if build_config else None,
            ))
        return found
    candidates = ([root / "eboot.bin"] if (root / "eboot.bin").is_file() else []) + sorted(root.rglob("*.elf"))
    seen: set[Path] = set()
    for path in candidates:
        if path in seen or not path.is_file():
            continue
        seen.add(path)
        rel = path.relative_to(root).as_posix()
        digest = _file_sha256(path)
        status = "Supported" if profile and profile.dump_elf_sha256 and digest.lower() == profile.dump_elf_sha256.lower() else "Unknown"
        found.append(DetectedGame(f"ps4-{len(found) + 1}", sfo.get("TITLE") or path.stem, title_id, version, path, path.stat().st_size, digest, has_icon, status, f"Generic PS4 executable: {rel}"))
    return found


def format_detected_games(games: list[DetectedGame], as_json: bool = False) -> str:
    if as_json:
        return json.dumps([{
            "id": g.id, "name": g.name, "title_id": g.title_id, "version": g.version,
            "elf_path": str(g.elf_path), "size_bytes": g.size_bytes, "sha256": g.sha256,
            "has_icon": g.has_icon, "status": g.status, "notes": g.notes,
        } for g in games], indent=2)
    if not games:
        return "No games detected."
    lines = [f"{'GAME':<22} {'STATUS':<20} {'TITLE ID':<14} {'SIZE':>10}  EXECUTABLE"]
    for g in games:
        lines.append(f"{g.name:<22} {g.status:<20} {(g.title_id or '-'): <14} {g.size_bytes:>10}  {g.elf_path}")
    return "\n".join(lines)


@dataclass
class GameProfile:
    config_path: Path
    game_root: Path
    game: str
    game_tag: str
    title: str
    author: str
    version: str
    corpus_count: int | None
    orbis_ounce_dir: Path
    patch_manifest: Path | None
    icon_extractor: Path | None
    dump_hint_en: str = "PS4 dump root folder (containing eboot.bin / .elf)"
    dump_hint_es: str = "Carpeta raíz del dump de PS4 (donde está eboot.bin / .elf)"
    dump_required_paths: list[str] = field(default_factory=list)
    dump_elf_candidates: list[str] = field(default_factory=list)
    dump_elf_sha256: str | None = None
    sd_copy_instructions_en: list[str] = field(default_factory=list)
    sd_copy_instructions_es: list[str] = field(default_factory=list)

    def dump_hint(self, lang: str) -> str:
        return self.dump_hint_es if lang == "es" else self.dump_hint_en

    def sd_instructions(self, lang: str) -> list[str]:
        if lang == "es" and self.sd_copy_instructions_es:
            return self.sd_copy_instructions_es
        if self.sd_copy_instructions_en:
            return self.sd_copy_instructions_en
        return self.sd_copy_instructions_es


def _read_version(cfg: dict, game_root: Path) -> str:
    vf = cfg.get("version_file")
    if vf:
        vp = game_root / vf
        if vp.is_file():
            val = vp.read_text(encoding="utf-8-sig").strip()
            if val:
                return val
    return str(cfg.get("version", "0.1.0"))


def load_profile(config_path: Path) -> GameProfile:
    cp = config_path.resolve()
    cfg = json.loads(cp.read_text(encoding="utf-8-sig"))
    game_root = cp.parent
    if game_root.parent.name == "games":
        game_root = game_root.parent.parent
    o2o_rel = cfg.get("orbis_ounce_submodule", "deps/orbis-ounce")
    o2o_dir = (game_root / o2o_rel).resolve()
    if not o2o_dir.is_dir():
        o2o_dir = Path(__file__).resolve().parent.parent

    pm = cfg.get("patch_manifest")
    ie = cfg.get("icon_extractor")
    default_hint_en = "PS4 dump root folder (containing eboot.bin / .elf)"
    default_hint_es = str(cfg.get("dump_hint", "Carpeta raíz del dump de PS4 (donde está eboot.bin / .elf)"))
    return GameProfile(
        config_path=cp,
        game_root=game_root,
        game=str(cfg.get("game", "game")),
        game_tag=str(cfg.get("game_tag", "O2O")),
        title=str(cfg.get("title", cfg.get("game", "orbis-ounce app"))),
        author=str(cfg.get("author", "unknown")),
        version=_read_version(cfg, game_root),
        corpus_count=cfg.get("corpus_count"),
        orbis_ounce_dir=o2o_dir,
        patch_manifest=(game_root / pm).resolve() if pm else None,
        icon_extractor=(game_root / ie).resolve() if ie else None,
        dump_hint_en=str(cfg.get("dump_hint_en", default_hint_en)),
        dump_hint_es=default_hint_es,
        dump_required_paths=list(cfg.get("dump_required_paths", [])),
        dump_elf_candidates=list(cfg.get("dump_elf_candidates", ["eboot.bin", "Image0/eboot.bin"])),
        dump_elf_sha256=cfg.get("expected_sha256", cfg.get("dump_elf_sha256")),
        sd_copy_instructions_en=list(cfg.get("sd_copy_instructions_en", [])),
        sd_copy_instructions_es=list(cfg.get("sd_copy_instructions", [])),
    )


def _wsl_has(path: str) -> bool:
    if sys.platform != "win32":
        return Path(path).exists() or shutil.which(Path(path).name) is not None
    if shutil.which("wsl") is None:
        return False
    try:
        r = subprocess.run(
            ["wsl", "bash", "-lc", f"[ -x '{path}' ] && echo OK"],
            capture_output=True, text=True, timeout=10,
        )
        return r.returncode == 0 and "OK" in r.stdout
    except Exception:
        return False


def find_ps4recomp(profile: "GameProfile | None" = None) -> Path | None:
    """Find PS4Recomp without relying on machine-specific install paths."""
    env_path = os.environ.get("PS4RECOMP")
    roots: list[Path] = []
    if env_path:
        candidate = Path(env_path).expanduser()
        if candidate.is_file():
            return candidate
        if candidate.is_dir():
            roots.append(candidate)
    for name in ("ps4-recomp", "ps4-recomp.exe", "ps4recomp", "ps4recomp.exe"):
        found = shutil.which(name)
        if found:
            return Path(found)
    roots.append(Path(__file__).resolve().parent.parent / "deps" / "PS4Recomp")
    if profile is not None:
        roots.append(profile.config_path.resolve().parent / ".." / ".." / "deps" / "PS4Recomp")
    for root in roots:
        root = root.resolve()
        if root.is_dir():
            for candidate in (
                root / "ps4-recomp",
                root / "ps4-recomp.exe",
                root / "ps4recomp",
                root / "ps4recomp.exe",
                root / "bin" / "ps4-recomp",
                root / "bin" / "ps4-recomp.exe",
            ):
                if candidate.is_file():
                    return candidate
    return None


def _find_libouncevk(profile: "GameProfile | None" = None) -> bool:
    expected = "5c1406181c27b6abc25d54c26acc05edd13ade85d721557f148623bdb012e6bb"
    deps_file = Path(__file__).resolve().with_name("deps.json")
    if deps_file.is_file():
        try:
            vk_cfg = json.loads(deps_file.read_text(encoding="utf-8")).get("libouncevk", {})
            if vk_cfg.get("sha256"):
                expected = str(vk_cfg["sha256"]).lower()
        except (OSError, ValueError):
            pass
    candidates: list[Path] = []
    env_vk = os.environ.get("OUNCEVK_LIB")
    if env_vk:
        candidates.append(Path(env_vk).expanduser())
    if profile is not None:
        candidates.append(profile.orbis_ounce_dir / "providers" / "libouncevk.a")
    candidates.append(Path(__file__).resolve().parent.parent / "providers" / "libouncevk.a")
    for cand in candidates:
        if cand.is_file() and _file_sha256(cand).lower() == expected:
            return True
    return False


def detect_toolchain(profile: "GameProfile | None" = None) -> dict[str, bool]:
    try:
        import PIL  # noqa: F401
        pillow = True
    except ImportError:
        pillow = False
    return {
        "devkitA64": shutil.which("aarch64-none-elf-gcc") is not None
        or _wsl_has("/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc"),
        "elf2nro": shutil.which("elf2nro") is not None
        or _wsl_has("/opt/devkitpro/tools/bin/elf2nro"),
        "nacptool": shutil.which("nacptool") is not None
        or _wsl_has("/opt/devkitpro/tools/bin/nacptool"),
        "PS4Recomp": find_ps4recomp(profile) is not None,
        "libouncevk": _find_libouncevk(profile),
        "Python": sys.executable is not None,
        "Pillow": pillow,
        "Go": shutil.which("go") is not None,
        "WSL": sys.platform != "win32" or shutil.which("wsl") is not None,
    }


def detect_default_build_dir(profile: GameProfile) -> str:
    """Return <WSL $HOME>/o2o-build/<game_tag> on Windows, or ~/o2o-build/<game_tag> on Linux."""
    suffix = f"o2o-build/{profile.game_tag}"
    if sys.platform == "win32" and shutil.which("wsl") is not None:
        try:
            r = subprocess.run(
                ["wsl", "bash", "-lc", "echo $HOME"],
                capture_output=True, text=True, timeout=10,
            )
            home = (r.stdout or "").strip()
            if r.returncode == 0 and home.startswith("/"):
                return f"{home.rstrip('/')}/{suffix}"
        except (OSError, subprocess.SubprocessError):
            pass
    return str(Path.home() / "o2o-build" / profile.game_tag)


def _to_wsl_path(p: Path) -> str:
    s = str(p)
    if sys.platform != "win32":
        return s
    if p.root and not p.drive:
        return p.as_posix()
    s = str(p.resolve())
    if len(s) >= 3 and s[1:3] == ":\\":
        return f"/mnt/{s[0].lower()}/" + s[3:].replace("\\", "/")
    return s.replace("\\", "/")


def resolve_dump_root_from_elf(profile: GameProfile, elf_path: Path) -> Path:
    p = elf_path.resolve()
    parent = p.parent
    if parent.name in profile.dump_required_paths and parent.parent != parent:
        return parent.parent
    gp = parent.parent
    if gp != parent and (
        any((gp / rel).exists() for rel in profile.dump_required_paths)
        or (gp / "sce_sys" / "icon0.png").is_file()
    ):
        return gp
    return parent


def find_dump_elf(profile: GameProfile, dump_dir: Path) -> Path | None:
    if not dump_dir.is_dir():
        return None
    for rel in profile.dump_elf_candidates:
        cand = dump_dir / rel
        if cand.is_file():
            return cand
    if profile.dump_elf_sha256:
        return None
    for pattern in ("*.elf", "eboot.bin"):
        for depth_glob in (pattern, f"*/{pattern}", f"*/*/{pattern}"):
            matches = sorted(dump_dir.glob(depth_glob))
            if matches:
                return matches[0]
    return None


def validate_dump(profile: GameProfile, dump_dir: Path, lang: str = "en") -> tuple[bool, list[str], list[str], Path | None]:
    if not dump_dir.is_dir():
        msg = f"Dump folder does not exist: {dump_dir}" if lang == "en" else f"No existe la carpeta de dump: {dump_dir}"
        return False, [], [msg], None
    info: list[str] = []
    issues: list[str] = []
    elf = find_dump_elf(profile, dump_dir)
    if elf is not None:
        size_mb = elf.stat().st_size / (1024 * 1024)
        lbl = "Executable found" if lang == "en" else "Ejecutable detectado"
        info.append(f"{lbl}: {elf.relative_to(dump_dir)} ({size_mb:.1f} MB)")
        if profile.dump_elf_sha256:
            digest = hashlib.sha256(elf.read_bytes()).hexdigest()
            if digest.lower() != profile.dump_elf_sha256.lower():
                issues.append(f"Executable SHA-256 mismatch: expected {profile.dump_elf_sha256}, got {digest}")
            else:
                info.append(f"Executable SHA-256 verified: {digest}")
    elif profile.dump_elf_sha256:
        expected = ", ".join(profile.dump_elf_candidates)
        issues.append(("Missing executable: " if lang == "en" else "Falta el ejecutable: ") + expected)
    else:
        issues.append(
            "No eboot.bin or .elf found (depth <= 2)"
            if lang == "en"
            else "No se encontró ningún eboot.bin ni .elf (profundidad <= 2)"
        )
    missing: list[str] = []
    for rel in profile.dump_required_paths:
        required = dump_dir / rel
        if required.is_dir() and any(required.iterdir()):
            lbl = "Required folder OK" if lang == "en" else "Carpeta requerida OK"
            info.append(f"{lbl}: {rel}")
        else:
            missing.append(rel)
    if missing:
        msg = (
            f"Missing required dump entries: {', '.join(missing)}"
            if lang == "en"
            else f"Faltan entradas esperadas en el dump: {', '.join(missing)}"
        )
        issues.append(msg)
    return len(issues) == 0, info, issues, elf


def extract_icon(profile: GameProfile, dump_dir: Path, out_path: Path) -> tuple[bool, str]:
    if not (profile.icon_extractor and profile.icon_extractor.is_file()):
        return False, "no icon extractor configured"
    r = subprocess.run(
        [sys.executable, str(profile.icon_extractor), "--dump", str(dump_dir), "--out", str(out_path)],
        capture_output=True, text=True,
    )
    if r.returncode == 0 and out_path.is_file():
        return True, (r.stdout or "").strip() or str(out_path)
    return False, (r.stderr or r.stdout).strip() or "icon not found in dump"


def format_sd_instructions(profile: GameProfile, out_dir: Path, nro_name: str, lang: str = "en") -> list[str]:
    ctx = {
        "nro_name": nro_name,
        "nro_path": str(out_dir / nro_name),
        "version": profile.version,
        "game_tag": profile.game_tag,
    }
    lines = profile.sd_instructions(lang)
    if lines:
        return [line.format(**ctx) for line in lines]
    if lang == "es":
        return [
            f"1. Copia {nro_name} a sdmc:/switch/{nro_name}",
            f"2. Copia los datos del juego a la carpeta SD configurada para {profile.game_tag}.",
        ]
    return [
        f"1. Copy {nro_name} to sdmc:/switch/{nro_name}",
        f"2. Copy your game data into the SD folder configured for {profile.game_tag}.",
    ]


def prepare_sd_structure(profile: GameProfile, folder: Path, nro_path: Path | None = None) -> Path:
    """Prepare a user-selected SD layout without writing into the dump."""
    target = folder / "switch" / f"O2O-{profile.game_tag}"
    target.mkdir(parents=True, exist_ok=True)
    if nro_path is not None and nro_path.is_file():
        (folder / "switch").mkdir(parents=True, exist_ok=True)
        shutil.copy2(nro_path, folder / "switch" / nro_path.name)
    (target / "SD_SETUP.txt").write_text(
        f"orbis-ounce SD structure for {profile.title} ({profile.game_tag})\n"
        "Place game data here only if your game profile instructions require it.\n",
        encoding="utf-8",
    )
    return target


def build_nacp(profile: GameProfile, out_nacp: Path, lang: str, log: Callable[[str], None]) -> bool:
    out_nacp.parent.mkdir(parents=True, exist_ok=True)
    if shutil.which("nacptool"):
        cmd = ["nacptool", "--create", profile.title, profile.author, profile.version, str(out_nacp)]
    elif sys.platform == "win32" and shutil.which("wsl"):
        cmd = [
            "wsl", "bash", "-lc",
            f"/opt/devkitpro/tools/bin/nacptool --create "
            f"'{profile.title}' '{profile.author}' '{profile.version}' '{_to_wsl_path(out_nacp)}'",
        ]
    else:
        log(I18N[lang]["nacp_missing"])
        return False
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        log(f"[err] nacptool failed (rc={r.returncode}): {(r.stderr or r.stdout).strip()}")
        return False
    log(f"[ok] build_nacp   -> {out_nacp.name} (author={profile.author}, version={profile.version})")
    return True


def run_build_nro(
    profile: GameProfile,
    build_dir: Path,
    out_dir: Path,
    nacp_path: Path,
    icon_path: Path | None,
    log: Callable[[str], None],
    corpus_override: Path | None = None,
    frozen_aux_dir: Path | None = None,
    cancel_event: threading.Event | None = None,
) -> tuple[int, Path]:
    run_out = out_dir / f"build-{profile.game}-v{profile.version}"
    build_script = profile.orbis_ounce_dir / "build" / "build_nro.py"
    if not build_script.is_file():
        log(f"[err] build_nro.py not found at {build_script}")
        return 1, run_out
    if run_out.exists():
        # build_nro.py requires a fresh output directory per attempt
        import time
        run_out = out_dir / f"build-{profile.game}-v{profile.version}-{time.time_ns()}"

    args = [
        "python3",
        _to_wsl_path(build_script),
        "--repo", _to_wsl_path(profile.orbis_ounce_dir),
        "--build", _to_wsl_path(build_dir),
        "--output", _to_wsl_path(run_out),
        "--task", f"O2O-{profile.game_tag}",
        "--allow-branch", "--commit", "HEAD",
    ]
    if profile.patch_manifest and profile.patch_manifest.is_file():
        args += ["--patches", _to_wsl_path(profile.patch_manifest)]
    if nacp_path.is_file():
        args += ["--nacp", _to_wsl_path(nacp_path)]
    if icon_path and icon_path.is_file():
        args += ["--icon", _to_wsl_path(icon_path)]
    if corpus_override is not None:
        args += ["--corpus-override", _to_wsl_path(corpus_override)]
        args += ["--corpus-override-root", _to_wsl_path(corpus_override.parent)]
    if frozen_aux_dir is not None:
        args += ["--frozen-aux-dir", _to_wsl_path(frozen_aux_dir)]

    if sys.platform == "win32":
        if not shutil.which("wsl"):
            log("[err] WSL is required on Windows to run build_nro.py")
            return 1, run_out
        quoted = shlex.join(args)
        cmd = ["wsl", "bash", "-lc", f"export DEVKITPRO=/opt/devkitpro DEVKITA64=/opt/devkitpro/devkitA64 && {quoted}"]
    else:
        cmd = args

    log(f"[..] build_nro.py -> {' '.join(args[:6])} …")
    return _stream_process(cmd, log, cancel_event), run_out


def _stream_process(cmd: list[str], log: Callable[[str], None], cancel_event: threading.Event | None = None) -> int:
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    while True:
        if cancel_event is not None and cancel_event.is_set():
            if sys.platform == "win32":
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True, text=True)
            else:
                proc.terminate()
            try:
                output, _ = proc.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                output, _ = proc.communicate()
            for line in (output or "").splitlines():
                log(f"     {line}")
            log("[warn] Build cancelled.")
            return 130
        try:
            output, _ = proc.communicate(timeout=0.25)
            for line in (output or "").splitlines():
                log(f"     {line}")
            return proc.returncode or 0
        except subprocess.TimeoutExpired as pending:
            output = pending.output or ""
            if isinstance(output, bytes):
                output = output.decode(errors="replace")
            if output:
                for line in output.splitlines():
                    log(f"     {line}")


def run_corpus_ps4recomp(
    elf_path: Path,
    lift_out: Path,
    log: Callable[[str], None],
    cancel_event: threading.Event | None = None,
    profile: "GameProfile | None" = None,
) -> int:
    recomp = find_ps4recomp(profile)
    if not recomp or not recomp.is_file():
        log("[err] PS4Recomp not found; cannot generate corpus automatically")
        return 1
    lift_out.mkdir(parents=True, exist_ok=True)
    cmd = [str(recomp), "build", str(elf_path), "-o", str(lift_out), "-compile=false"]
    log(f"[..] PS4Recomp    -> {' '.join(cmd)}")
    return _stream_process(cmd, log, cancel_event)


def generate_corpus_override(lift_dir: Path, manifest: Path, log: Callable[[str], None], cancel_event: threading.Event | None = None) -> int:
    """Convert and assemble PS4Recomp output, then create the compose.py manifest."""
    script = Path(__file__).resolve().with_name("gen_corpus_override.py")
    args = ["python3", _to_wsl_path(script), "--lift-dir", _to_wsl_path(lift_dir),
            "--out", _to_wsl_path(manifest), "--assemble", "--compiler", "aarch64-none-elf-gcc"]
    if sys.platform == "win32":
        if not shutil.which("wsl"):
            log("[err] WSL is required to assemble the AArch64 corpus")
            return 1
        cmd = ["wsl", "bash", "-lc", shlex.join(args)]
    else:
        cmd = args
    log(f"[..] corpus      -> {' '.join(args)}")
    return _stream_process(cmd, log, cancel_event)


def generate_frozen_aux(
    elf_path: Path,
    lift_dir: Path,
    game_root: Path,
    out_dir: Path,
    log: Callable[[str], None],
    cancel_event: threading.Event | None = None,
) -> int:
    """Generate runtime/switch/frozen_aux/* artifacts from the user dump and lift output."""
    script = Path(__file__).resolve().with_name("gen_frozen_aux.py")
    cmd = [
        sys.executable,
        str(script),
        "--elf", str(elf_path),
        "--lift-dir", str(lift_dir),
        "--game-root", str(game_root),
        "--out", str(out_dir),
    ]
    log(f"[..] frozen_aux  -> {' '.join(cmd)}")
    return _stream_process(cmd, log, cancel_event)


def run_pipeline(
    profile: GameProfile,
    dump_dir: Path | None,
    out_dir: Path,
    *,
    lang: str = "en",
    build_dir: Path | None = None,
    run_corpus: bool = False,
    corpus_override: Path | None = None,
    check_only: bool = False,
    log: Callable[[str], None] = print,
    progress: Callable[[int, str], None] | None = None,
    step_cb: Callable[[int, str], None] | None = None,
    icon_cb: Callable[[Path], None] | None = None,
    cancel_event: threading.Event | None = None,
) -> int:
    t = I18N.get(lang, I18N["en"])

    def step(pct: int, msg: str) -> None:
        if progress:
            progress(pct, msg)

    def mark(idx: int, state: str) -> None:
        if step_cb:
            step_cb(idx, state)

    if not check_only and build_dir is None:
        mark(6, "err")
        log(t["s5_skip"])
        return 1
    if not check_only and dump_dir is None:
        mark(0, "err")
        log("[err] Missing dump directory" if lang == "en" else "[err] Falta la carpeta del dump")
        return 1
    if not check_only:
        out_dir.mkdir(parents=True, exist_ok=True)
    nro_name = f"O2O-{profile.game_tag}-v{profile.version}.nro"
    elf_path: Path | None = None

    # Stage 0 (10%): Dump validation & Icon/NACP extraction
    mark(0, "run")
    step(10, t["s1_run"])
    if dump_dir is not None:
        ok, info_lines, errs, elf_path = validate_dump(profile, dump_dir, lang=lang)
        for line in info_lines:
            log(f"[ok] dump         -> {line}")
        if not ok:
            mark(0, "err")
            for e in errs:
                log(f"[err] dump         -> {e}")
            return 1
        log(f"[ok] dump         -> {dump_dir}")
    else:
        log(t["no_dump"])

    icon_out = out_dir / f"{profile.game}_icon_256.jpg"
    nacp_out = out_dir / f"{profile.game}-{profile.version}.nacp"
    if not check_only and dump_dir is not None:
        ok_icon, msg = extract_icon(profile, dump_dir, icon_out)
        if ok_icon:
            log(f"[ok] extract_icon -> {icon_out.name}")
            if icon_cb:
                icon_cb(icon_out)
        else:
            mark(0, "err")
            log(f"[err] extract_icon -> {msg}")
            return 1
        if not build_nacp(profile, nacp_out, lang, log):
            mark(0, "err")
            return 1
        mark(0, "ok")
    else:
        mark(0, "ok" if dump_dir is not None else "warn")

    tc = detect_toolchain(profile)
    summary = "  ".join(f"{k}={'OK' if v else 'MISS'}" for k, v in tc.items())
    all_tc = all(tc.values())
    log(f"[{'ok' if all_tc else 'warn'}] toolchain    -> {summary}")
    if profile.patch_manifest:
        log(f"[ok] patches      -> {profile.patch_manifest.name}")
    log(f"[info] target NRO  -> {out_dir / nro_name}")

    build_rc = 0
    effective_override = corpus_override
    effective_frozen_aux: Path | None = None
    if not check_only and run_corpus and elf_path is not None:
        # Stage 1 (25%): PS4Recomp lift
        mark(1, "run")
        step(25, t["s2_run"])
        c_rc = run_corpus_ps4recomp(elf_path, out_dir / "lift", log, cancel_event, profile)
        if c_rc != 0:
            mark(1, "err")
            return c_rc
        mark(1, "ok")

        # Stage 2 (35%): Generate frozen_aux (9 files)
        mark(2, "run")
        step(35, t["s3_run"])
        generated_aux = out_dir / "frozen_aux"
        aux_rc = generate_frozen_aux(elf_path, out_dir / "lift", elf_path.parent, generated_aux, log, cancel_event)
        if aux_rc != 0:
            mark(2, "err")
            return aux_rc
        effective_frozen_aux = generated_aux
        mark(2, "ok")

        # Stage 3 (55%): Assemble lifted corpus
        mark(3, "run")
        step(55, t["s4_run"])
        generated_manifest = out_dir / "lift" / "corpus-override.json"
        if effective_override is None:
            manifest_rc = generate_corpus_override(out_dir / "lift", generated_manifest, log, cancel_event)
            if manifest_rc != 0:
                mark(3, "err")
                return manifest_rc
            effective_override = generated_manifest
        mark(3, "ok")
    elif not check_only:
        log(t["corpus_hint"])
        mark(1, "warn")
        mark(2, "warn")
        mark(3, "warn")

    if not check_only and build_dir is not None:
        # Stage 4 (75%): Compile noncorpus + libvideocore-source.a
        # Stage 5 (85%): Providers (libguest_profiler_switch.a, libgcc.a, libouncevk.a)
        # Stage 6 (95%): Link (compose.py) & package elf2nro
        mark(4, "run")
        step(75, t["s5_run"])
        build_dir.mkdir(parents=True, exist_ok=True)
        build_rc, run_out = run_build_nro(
            profile, build_dir, out_dir, nacp_out,
            icon_out if icon_out.is_file() else None, log,
            corpus_override=effective_override,
            frozen_aux_dir=effective_frozen_aux,
            cancel_event=cancel_event,
        )
        if build_rc != 0:
            mark(4, "err")
            log(f"[err] build_nro.py failed (rc={build_rc})")
            return build_rc
        mark(4, "ok")
        mark(5, "run")
        step(85, t["s6_run"])
        mark(5, "ok")
        mark(6, "run")
        step(95, t["s7_run"])
        candidates = sorted(run_out.rglob("*.nro")) if run_out.is_dir() else []
        if not candidates:
            mark(6, "err")
            log(f"[err] build_nro.py -> exited successfully but produced no NRO in this run: {run_out}")
            return 1
        if len(candidates) != 1:
            mark(6, "err")
            log(f"[err] build_nro.py -> expected one NRO in this run, found {len(candidates)}")
            return 1
        nro_path = out_dir / nro_name
        staged = run_out / (nro_name + ".partial")
        shutil.copy2(candidates[0], staged)
        staged.replace(nro_path)
        if not nro_path.is_file() or nro_path.stat().st_size == 0:
            mark(6, "err")
            log(f"[err] final NRO missing or empty: {nro_path}")
            return 1
        mark(6, "ok")

        # Stage 7 (100%): Verify NRO (check_nro.py --require-icon)
        mark(7, "run")
        step(100, t["s8_run"])
        checker = profile.orbis_ounce_dir / "scripts" / "check_nro.py"
        if checker.is_file():
            check = subprocess.run([sys.executable, str(checker), "--require-icon", "--version", profile.version, "--title", profile.title, "--author", profile.author, str(nro_path)], capture_output=True, text=True)
            log((check.stdout or "").rstrip())
            if check.returncode != 0:
                mark(7, "err")
                log(f"[err] final NRO verification failed: {(check.stderr or check.stdout or '').strip()}")
                return check.returncode or 1
        else:
            mark(7, "err")
            log(f"[err] check_nro.py not found at {checker}; cannot verify generated NRO")
            return 1
        mark(7, "ok")
        log(f"[ok] verified NRO -> {nro_path}")
    if check_only:
        step(0, t["check_done"])
        return 0

    log("")
    log(t["sd_header"])
    for line in format_sd_instructions(profile, out_dir, nro_name, lang=lang):
        log(f"  {line}")
    step(100, t["prep_done"])
    return 0


def launch_gui(
    profile: GameProfile,
    initial_dump: str = "",
    initial_out: str = "",
    initial_build_dir: str = "",
    initial_lang: str = "en",
    catalog_path: Path | None = None,
) -> int:
    import tkinter as tk
    from tkinter import filedialog, ttk

    root = tk.Tk()
    lang_var = tk.StringVar(root, value=initial_lang if initial_lang in I18N else "en")
    step_states = ["idle"] * 8
    prereq_states: dict[str, bool] = {
        "dump": False, "wsl": False, "py_pillow": False, "go": False, "devkita64": False,
        "elf2nro": False, "nacptool": False, "ps4recomp": False, "libouncevk": False,
    }
    PREREQ_KEYS = (
        ("dump", "prereq_dump"),
        ("wsl", "prereq_wsl"),
        ("py_pillow", "prereq_py_pillow"),
        ("go", "prereq_go"),
        ("devkita64", "prereq_devkita64"),
        ("elf2nro", "prereq_elf2nro"),
        ("nacptool", "prereq_nacptool"),
        ("ps4recomp", "prereq_ps4recomp"),
        ("libouncevk", "prereq_libouncevk"),
    )
    icon_state: dict[str, object] = {"photo": None, "status_key": "logo_auto" if profile.icon_extractor else "logo_manual"}

    def tr(key: str) -> str:
        return I18N[lang_var.get()][key]

    root.title(f"orbis-ounce Builder · Profile: {profile.game_tag}")
    root.geometry("1020x840")
    root.minsize(880, 720)

    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass
    style.configure(".", background="#111827", foreground="#e5e7eb", font=("Segoe UI", 9))
    style.configure("TFrame", background="#111827")
    style.configure("TLabelframe", background="#111827", foreground="#cbd5e1")
    style.configure("TLabelframe.Label", background="#111827", foreground="#67e8f9", font=("Segoe UI", 9, "bold"))
    style.configure("TLabel", background="#111827", foreground="#e5e7eb")
    style.configure("TButton", padding=(10, 6), background="#1e293b", foreground="#f8fafc", bordercolor="#334155", lightcolor="#334155", darkcolor="#0f172a", focusthickness=1, focuscolor="#22d3ee")
    style.map("TButton",
              background=[("disabled", "#0f172a"), ("pressed", "#334155"), ("active", "#334155")],
              foreground=[("disabled", "#475569"), ("!disabled", "#f8fafc")],
              bordercolor=[("focus", "#22d3ee"), ("!focus", "#334155")])
    style.configure("Accent.TButton", padding=(10, 6), background="#0891b2", foreground="#ffffff", font=("Segoe UI", 9, "bold"), bordercolor="#0e7490")
    style.map("Accent.TButton", background=[("disabled", "#0f172a"), ("pressed", "#0e7490"), ("active", "#0e7490")], foreground=[("disabled", "#475569"), ("!disabled", "#ffffff")])
    style.configure("TEntry", fieldbackground="#1e293b", foreground="#f8fafc", insertcolor="#f8fafc", bordercolor="#334155", lightcolor="#334155", darkcolor="#0f172a")
    style.map("TEntry", fieldbackground=[("readonly", "#1e293b"), ("disabled", "#0f172a")], foreground=[("disabled", "#475569"), ("!disabled", "#f8fafc")], bordercolor=[("focus", "#22d3ee"), ("!focus", "#334155")])
    style.configure("TCombobox", fieldbackground="#1e293b", background="#1e293b", foreground="#f8fafc", arrowcolor="#f8fafc", bordercolor="#334155", lightcolor="#334155", darkcolor="#0f172a")
    style.map("TCombobox", fieldbackground=[("readonly", "#1e293b"), ("disabled", "#0f172a")], foreground=[("disabled", "#475569"), ("readonly", "#f8fafc")], background=[("active", "#334155")], arrowcolor=[("disabled", "#475569"), ("!disabled", "#f8fafc")], bordercolor=[("focus", "#22d3ee"), ("!focus", "#334155")])
    root.option_add("*TCombobox*Listbox.background", "#1e293b")
    root.option_add("*TCombobox*Listbox.foreground", "#f8fafc")
    root.option_add("*TCombobox*Listbox.selectBackground", "#0891b2")
    root.option_add("*TCombobox*Listbox.selectForeground", "#ffffff")
    style.configure("TCheckbutton", background="#111827", foreground="#e5e7eb")
    style.map("TCheckbutton", background=[("active", "#111827")], foreground=[("disabled", "#475569"), ("active", "#f8fafc")], indicatorcolor=[("selected", "#0891b2"), ("pressed", "#0e7490"), ("active", "#334155"), ("!selected", "#1e293b")])
    style.configure("Horizontal.TProgressbar", troughcolor="#1e293b", background="#22d3ee", bordercolor="#1e293b", lightcolor="#22d3ee", darkcolor="#0891b2")

    main = ttk.Frame(root, padding=14)
    main.pack(fill="both", expand=True)

    # Top bar: language switch (EN / ES)
    header_row = ttk.Frame(main)
    header_row.pack(fill="x", pady=(0, 6))
    header_title = ttk.Label(header_row, text=f"orbis-ounce Builder · {profile.title} (v{profile.version})", font=("Segoe UI", 10, "bold"))
    header_title.pack(side="left")

    lang_box = ttk.Frame(header_row)
    lang_box.pack(side="right")
    lang_lbl = ttk.Label(lang_box, text=tr("lang_label"))
    lang_lbl.pack(side="left", padx=(0, 4))
    lang_combo = ttk.Combobox(lang_box, textvariable=lang_var, values=("en", "es"), width=4, state="readonly")
    lang_combo.pack(side="left")

    # Folders + Metadata row
    top = ttk.Frame(main)
    top.pack(fill="x", pady=(0, 8))
    top.columnconfigure(0, weight=1)

    folders = ttk.LabelFrame(top, text=tr("folders"), padding=10)
    folders.grid(row=0, column=0, sticky="nsew", padx=(0, 10))
    folders.columnconfigure(0, weight=1)

    dump_var = tk.StringVar(value=initial_dump)
    detected_games: list[DetectedGame] = []
    detected_labels: list[str] = []
    detected_var = tk.StringVar(value=tr("no_games_detected"))
    detect_status_var = tk.StringVar(value=tr("select_dump_scan"))
    out_var = tk.StringVar(value=initial_out or str(profile.game_root / "out" / "wizard"))
    build_var = tk.StringVar(value=initial_build_dir or detect_default_build_dir(profile))
    corpus_var = tk.BooleanVar(value=True)
    cancel_event = threading.Event()
    setup_cancel_event = threading.Event()
    setup_process: dict[str, subprocess.Popen[str] | None] = {"process": None}
    elf_rel_var: dict[str, str] = {"rel": ""}
    elf_var = tk.StringVar(value=tr("exec_none"))

    dump_hint_lbl = ttk.Label(folders, text=profile.dump_hint(lang_var.get()))
    dump_hint_lbl.grid(row=0, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=dump_var).grid(row=1, column=0, sticky="ew", pady=(2, 4))
    ttk.Label(folders, textvariable=elf_var, font=("Consolas", 8), foreground="#94a3b8").grid(
        row=2, column=0, columnspan=3, sticky="w", pady=(0, 6)
    )
    detected_lbl = ttk.Label(folders, text=tr("detected_games"))
    detected_lbl.grid(row=3, column=0, sticky="w")
    detected_combo = ttk.Combobox(folders, textvariable=detected_var, values=(), state="readonly", width=38)
    detected_combo.grid(row=4, column=0, sticky="ew", pady=(2, 2))
    detect_status_lbl = tk.Label(folders, textvariable=detect_status_var, wraplength=280, padx=7, pady=3, relief="flat", anchor="w", bg="#1f2937", fg="#e5e7eb")
    detect_status_lbl.grid(row=5, column=0, columnspan=3, sticky="w", pady=(0, 4))

    out_lbl = ttk.Label(folders, text=tr("output_dir"))
    out_lbl.grid(row=6, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=out_var).grid(row=7, column=0, sticky="ew", pady=(2, 6))
    out_btn = ttk.Button(
        folders, text=tr("browse"),
        command=lambda: (p := filedialog.askdirectory(title=tr("pick_out_title"))) and out_var.set(p),
    )
    out_btn.grid(row=7, column=1, columnspan=2, sticky="ew", padx=(6, 0), pady=(2, 6))

    build_lbl = ttk.Label(folders, text=tr("build_dir"))
    build_lbl.grid(row=8, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=build_var).grid(row=9, column=0, sticky="ew", pady=(2, 0))
    build_btn = ttk.Button(
        folders, text=tr("browse"),
        command=lambda: (p := filedialog.askdirectory(title=tr("pick_build_title"))) and build_var.set(p),
    )
    build_btn.grid(row=9, column=1, columnspan=2, sticky="ew", padx=(6, 0), pady=(2, 0))
    corpus_check = ttk.Checkbutton(folders, text=tr("corpus_step"), variable=corpus_var)
    corpus_check.grid(row=10, column=0, columnspan=3, sticky="w", pady=(8, 0))

    meta = ttk.LabelFrame(top, text=tr("metadata"), padding=10)
    meta.grid(row=0, column=1, sticky="nsew")

    icon_canvas = tk.Canvas(meta, width=72, height=72, highlightthickness=1, highlightbackground="#888")
    icon_canvas.grid(row=0, column=0, rowspan=4, padx=(0, 10))

    def draw_icon_placeholder() -> None:
        icon_canvas.delete("all")
        icon_state["photo"] = None
        icon_canvas.create_rectangle(2, 2, 70, 70, outline="#999", dash=(3, 2))
        icon_canvas.create_text(36, 36, text="ICON\n256×256", font=("Consolas", 8), fill="#666", justify="center")

    def show_icon_image(img_path: Path) -> None:
        def _apply() -> None:
            try:
                from PIL import Image, ImageTk  # type: ignore
                with Image.open(img_path) as im:
                    im = im.convert("RGB").resize((72, 72), Image.Resampling.LANCZOS)
                    photo = ImageTk.PhotoImage(im)
                icon_canvas.delete("all")
                icon_state["photo"] = photo
                icon_canvas.create_image(0, 0, anchor="nw", image=photo)
                icon_state["status_key"] = "logo_extracted"
                logo_status_var.set(tr("logo_extracted"))
                return
            except Exception:
                pass
            try:
                if img_path.suffix.lower() == ".png":
                    photo = tk.PhotoImage(file=str(img_path))
                    icon_canvas.delete("all")
                    icon_state["photo"] = photo
                    icon_canvas.create_image(36, 36, image=photo)
                    icon_state["status_key"] = "logo_extracted"
                    logo_status_var.set(tr("logo_extracted"))
            except Exception:
                pass
        root.after(0, _apply)

    draw_icon_placeholder()
    logo_status_var = tk.StringVar(value=tr(str(icon_state["status_key"])))

    title_lbl = ttk.Label(meta, text=tr("title"))
    title_lbl.grid(row=0, column=1, sticky="w")
    title_value_var = tk.StringVar(value=profile.title)
    author_value_var = tk.StringVar(value=profile.author)
    version_value_var = tk.StringVar(value=profile.version)
    ttk.Label(meta, textvariable=title_value_var, font=("Consolas", 9, "bold")).grid(row=0, column=2, sticky="w", padx=(6, 0))
    author_lbl = ttk.Label(meta, text=tr("author"))
    author_lbl.grid(row=1, column=1, sticky="w")
    ttk.Label(meta, textvariable=author_value_var, font=("Consolas", 9)).grid(row=1, column=2, sticky="w", padx=(6, 0))
    ver_lbl = ttk.Label(meta, text=tr("version"))
    ver_lbl.grid(row=2, column=1, sticky="w")
    ttk.Label(meta, textvariable=version_value_var, font=("Consolas", 9)).grid(row=2, column=2, sticky="w", padx=(6, 0))
    logo_lbl = ttk.Label(meta, text=tr("logo"))
    logo_lbl.grid(row=3, column=1, sticky="w")
    ttk.Label(meta, textvariable=logo_status_var, font=("Consolas", 9)).grid(row=3, column=2, sticky="w", padx=(6, 0))

    # Prerequisites checklist (BEFORE starting build)
    prereq_frame = ttk.LabelFrame(main, text=tr("prereqs"), padding=(10, 6))
    prereq_frame.pack(fill="x", pady=(0, 8))
    prereq_frame.columnconfigure(0, weight=1)
    prereq_frame.columnconfigure(1, weight=1)
    STEP_PREFIX = {"idle": "[ ]", "run": "[..]", "ok": "[✓]", "warn": "[!]", "err": "[✗]"}
    STEP_COLOR = {"idle": "#94a3b8", "run": "#38bdf8", "ok": "#4ade80", "warn": "#fbbf24", "err": "#f87171"}

    prereq_vars: dict[str, tk.StringVar] = {}
    prereq_labels: dict[str, ttk.Label] = {}
    for idx, (pkey, label_key) in enumerate(PREREQ_KEYS):
        r, c = divmod(idx, 2)
        v = tk.StringVar(value=f"{STEP_PREFIX['idle']} {tr(label_key)}")
        lbl = ttk.Label(prereq_frame, textvariable=v, font=("Consolas", 9), foreground=STEP_COLOR["idle"])
        lbl.grid(row=r, column=c, sticky="w", padx=(0, 14), pady=1)
        prereq_vars[pkey] = v
        prereq_labels[pkey] = lbl
    prereq_summary_var = tk.StringVar(value="")
    prereq_summary_lbl = ttk.Label(prereq_frame, textvariable=prereq_summary_var, font=("Segoe UI", 8, "bold"), foreground="#94a3b8")
    prereq_summary_lbl.grid(row=(len(PREREQ_KEYS) + 1) // 2, column=0, columnspan=2, sticky="w", pady=(5, 0))

    def refresh_prereqs(tc_override: dict[str, bool] | None = None) -> None:
        tc = tc_override if tc_override is not None else detect_toolchain(profile)
        prereq_states["wsl"] = bool(tc.get("WSL"))
        prereq_states["py_pillow"] = bool(tc.get("Python") and tc.get("Pillow"))
        prereq_states["go"] = bool(tc.get("Go"))
        prereq_states["devkita64"] = bool(tc.get("devkitA64"))
        prereq_states["elf2nro"] = bool(tc.get("elf2nro"))
        prereq_states["nacptool"] = bool(tc.get("nacptool"))
        prereq_states["ps4recomp"] = bool(tc.get("PS4Recomp"))
        prereq_states["libouncevk"] = bool(tc.get("libouncevk"))
        ready = 0
        missing_names: list[str] = []
        for pkey, label_key in PREREQ_KEYS:
            ok_item = prereq_states[pkey]
            if ok_item:
                ready += 1
                state = "ok"
            elif pkey == "dump" and not dump_var.get().strip():
                state = "idle"
                missing_names.append(tr("prereq_dump_pending"))
            else:
                state = "err"
                missing_names.append(pkey)
            prereq_vars[pkey].set(f"{STEP_PREFIX[state]} {tr(label_key)}")
            prereq_labels[pkey].configure(foreground=STEP_COLOR[state])
        total = len(PREREQ_KEYS)
        if ready == total:
            prereq_summary_var.set(tr("prereq_summary_ok").format(ready=ready, total=total))
            prereq_summary_lbl.configure(foreground="#4ade80")
        else:
            prereq_summary_var.set(tr("prereq_summary_miss").format(ready=ready, total=total, miss=total - ready, names=", ".join(missing_names)))
            prereq_summary_lbl.configure(foreground="#fbbf24")

    # 8-stage build progress tracker (ONLY active once build starts)
    steps_frame = ttk.LabelFrame(main, text=tr("steps"), padding=(10, 6))
    steps_frame.pack(fill="x", pady=(0, 8))
    steps_frame.columnconfigure(0, weight=1)
    steps_frame.columnconfigure(1, weight=1)
    step_vars: list[tk.StringVar] = []
    step_labels: list[ttk.Label] = []

    for i in range(8):
        r, c = divmod(i, 2)
        v = tk.StringVar(value=f"{STEP_PREFIX['idle']} {tr(f'step_{i}')}")
        lbl = ttk.Label(steps_frame, textvariable=v, font=("Consolas", 9), foreground=STEP_COLOR["idle"])
        lbl.grid(row=r, column=c, sticky="w", padx=(0, 14), pady=1)
        step_vars.append(v)
        step_labels.append(lbl)

    def set_step(idx: int, state: str) -> None:
        def _do() -> None:
            if 0 <= idx < 8:
                step_states[idx] = state
                step_vars[idx].set(f"{STEP_PREFIX.get(state, '[ ]')} {tr(f'step_{idx}')}")
                step_labels[idx].configure(foreground=STEP_COLOR.get(state, "#94a3b8"))
        root.after(0, _do)

    # Action + progress bar (starts strictly at 0% idle)
    action_row = ttk.Frame(main)
    action_row.pack(fill="x", pady=(0, 8))
    action_row.columnconfigure(0, weight=1)

    status_var = tk.StringVar(value=tr("ready"))
    ttk.Label(action_row, textvariable=status_var).grid(row=0, column=0, sticky="w", pady=(0, 4))
    pbar = ttk.Progressbar(action_row, mode="determinate", maximum=100, value=0)
    pbar.grid(row=1, column=0, sticky="ew", padx=(0, 10))

    log_box = tk.Text(main, height=11, font=("Consolas", 9), wrap="word", state="disabled", bg="#0b1220", fg="#cbd5e1", insertbackground="#e5e7eb", relief="flat", padx=10, pady=8)
    log_box.pack(fill="both", expand=True)

    preview_dir = Path(tempfile.gettempdir()) / "o2o-wizard-preview"

    def append_log(line: str) -> None:
        def _do() -> None:
            log_box.configure(state="normal")
            log_box.insert("end", line + "\n")
            log_box.see("end")
            log_box.configure(state="disabled")
        root.after(0, _do)

    def set_progress(pct: int, msg: str) -> None:
        root.after(0, lambda: (pbar.configure(value=pct), status_var.set(msg)))

    def on_check_dump() -> None:
        dump_text = dump_var.get().strip()
        if not dump_text:
            append_log(f"[warn] {tr('dump_missing_warn')}")
            return
        dump_path = Path(dump_text)
        ok, info_lines, errs, elf = validate_dump(profile, dump_path, lang=lang_var.get())
        append_log(f"--- {tr('check_btn')}: {dump_path} ---")
        for line in info_lines:
            append_log(f"[ok] {line}")
        for e in errs:
            append_log(f"[err] {e}")
        if elf is not None:
            elf_rel_var["rel"] = str(elf.relative_to(dump_path))
            elf_var.set(f"{tr('exec_prefix')} {elf_rel_var['rel']}")
        else:
            elf_rel_var["rel"] = ""
            elf_var.set(tr("exec_none"))
        prereq_states["dump"] = bool(ok)
        refresh_prereqs()

        if profile.icon_extractor and profile.icon_extractor.is_file():
            preview_dir.mkdir(parents=True, exist_ok=True)
            prev_icon = preview_dir / f"{profile.game}_preview.png"
            ok_icon, msg = extract_icon(profile, dump_path, prev_icon)
            if ok_icon:
                show_icon_image(prev_icon)
                append_log(f"[ok] Logo preview ready ({prev_icon.name})")
            else:
                draw_icon_placeholder()
                icon_state["status_key"] = "logo_missing"
                logo_status_var.set(tr("logo_missing"))
                append_log(f"[warn] Logo: {msg}")

        # Keep build progress bar strictly at 0% until Generate NRO is pressed.
        pbar.configure(value=0)
        status_var.set(tr("dump_valid") if ok else tr("dump_invalid"))

    def pick_dump_dir() -> None:
        p = filedialog.askdirectory(title=tr("pick_dump_title"))
        if p:
            dump_var.set(p)
            on_detect_games()
            on_check_dump()

    def pick_elf_file() -> None:
        p = filedialog.askopenfilename(
            title=tr("pick_elf_title"),
            filetypes=[("PS4 Executable", "*.elf eboot.bin"), ("All files", "*.*")],
        )
        if p:
            dump_var.set(str(resolve_dump_root_from_elf(profile, Path(p))))
            on_detect_games()
            on_check_dump()

    folder_btn = ttk.Button(folders, text=tr("folder_btn"), command=pick_dump_dir)
    folder_btn.grid(row=1, column=1, padx=(6, 0), pady=(2, 4))
    elf_btn = ttk.Button(folders, text=tr("elf_btn"), command=pick_elf_file)
    elf_btn.grid(row=1, column=2, padx=(4, 0), pady=(2, 4))

    def on_generate() -> None:
        cancel_event.clear()
        gen_btn.configure(state="disabled")
        chk_btn.configure(state="disabled")
        cancel_btn.configure(state="normal")
        dump_text = dump_var.get().strip()
        out_text = out_var.get().strip()
        build_text = build_var.get().strip()
        dump_path = Path(dump_text) if dump_text else None
        out_path = Path(out_text) if out_text else (profile.game_root / "out" / "wizard")
        build_path = Path(build_text) if build_text else None
        cur_lang = lang_var.get()

        def worker() -> None:
            try:
                rc = run_pipeline(
                    profile,
                    dump_path,
                    out_path,
                    lang=cur_lang,
                    build_dir=build_path,
                    run_corpus=corpus_var.get(),
                    check_only=(dump_path is None),
                    log=append_log,
                    progress=set_progress,
                    step_cb=set_step,
                    icon_cb=show_icon_image,
                    cancel_event=cancel_event,
                )
                if rc != 0:
                    set_progress(0, tr("build_cancelled") if rc == 130 else tr("err_check"))
            finally:
                root.after(0, lambda: (gen_btn.configure(state="normal"), chk_btn.configure(state="normal"), cancel_btn.configure(state="disabled")))

        threading.Thread(target=worker, daemon=True).start()

    def cancel_current() -> None:
        cancel_event.set()
        setup_cancel_event.set()
        process = setup_process["process"]
        if process is not None and process.poll() is None:
            try:
                process.terminate()
            except OSError:
                pass

    def on_setup_deps() -> None:
        setup_cancel_event.clear()
        setup_btn.configure(state="disabled")
        cancel_btn.configure(state="normal")
        append_log(f"--- {tr('setup_deps')} ---")

        def worker() -> None:
            rc = 1
            try:
                command = [sys.executable, str(Path(__file__).resolve().with_name("setup_deps.py")), "--lang", lang_var.get()]
                process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
                setup_process["process"] = process
                assert process.stdout is not None
                for line in process.stdout:
                    if setup_cancel_event.is_set():
                        if process.poll() is None:
                            process.terminate()
                        break
                    append_log(line.rstrip())
                try:
                    rc = process.wait(timeout=3 if setup_cancel_event.is_set() else None)
                except subprocess.TimeoutExpired:
                    process.kill()
                    rc = process.wait()
                append_log("[info] Dependency setup cancelled." if setup_cancel_event.is_set() else ("[ok] Dependency setup finished." if rc == 0 else f"[err] Dependency setup exited with code {rc}."))
            except (OSError, subprocess.SubprocessError) as exc:
                append_log(f"[err] Dependency setup could not start: {exc}")
            finally:
                setup_process["process"] = None
                toolchain = detect_toolchain(profile)
                root.after(0, lambda: (
                    refresh_prereqs(toolchain),
                    setup_btn.configure(state="normal"),
                    cancel_btn.configure(state="disabled"),
                ))
                for name, available in toolchain.items():
                    append_log(f"[{'ok' if available else 'missing'}] Toolchain: {name}")
                if sys.platform == "win32" and not toolchain.get("WSL", False):
                    append_log(tr("wsl_missing_hint"))

        threading.Thread(target=worker, daemon=True).start()

    chk_btn = ttk.Button(action_row, text=tr("check_btn"), command=on_check_dump)
    chk_btn.grid(row=0, column=1, rowspan=2, sticky="ns", padx=(0, 6))
    gen_btn = ttk.Button(action_row, text=tr("gen_btn"), command=on_generate)
    gen_btn.grid(row=0, column=2, rowspan=2, sticky="ns")
    gen_btn.configure(style="Accent.TButton")
    setup_btn = ttk.Button(action_row, text=tr("setup_deps"), command=on_setup_deps)
    setup_btn.grid(row=0, column=3, rowspan=2, sticky="ns", padx=(6, 0))
    cancel_btn = ttk.Button(action_row, text=tr("cancel"), command=cancel_current, state="disabled")
    cancel_btn.grid(row=0, column=4, rowspan=2, sticky="ns", padx=(6, 0))

    def select_detected_game(*_args: object) -> None:
        idx = detected_combo.current()
        if idx < 0 or idx >= len(detected_games):
            return
        game = detected_games[idx]
        title_value_var.set(game.name)
        author_value_var.set(profile.author)
        version_value_var.set(game.version or profile.version)
        status_key = {"Supported": "status_supported", "Experimental": "status_experimental", "Not yet supported": "status_not_supported", "Unknown": "status_unknown"}.get(game.status, "status_unknown")
        status_text = tr(status_key)
        note = (game.notes_es if lang_var.get() == "es" else game.notes_en) or game.notes
        if not note:
            note = tr("generic_note").format(path=game.elf_path.name)
        header_title.configure(text=f"orbis-ounce Builder · {game.name} · {status_text}")
        detect_status_var.set(f"{status_text}  ·  {note}")
        detect_status_lbl.configure(
            foreground={"Supported": "#dcfce7", "Experimental": "#fef3c7", "Not yet supported": "#fee2e2", "Unknown": "#e2e8f0"}.get(game.status, "#e2e8f0"),
            background={"Supported": "#166534", "Experimental": "#92400e", "Not yet supported": "#991b1b", "Unknown": "#334155"}.get(game.status, "#334155"),
        )
        gen_btn.configure(state="normal" if game.status == "Supported" else "disabled")

    detected_combo.bind("<<ComboboxSelected>>", select_detected_game)

    def on_detect_games() -> None:
        nonlocal detected_games, detected_labels
        dump_text = dump_var.get().strip()
        detected_games = detect_games(Path(dump_text), catalog_path, profile) if dump_text else []
        status_keys = {"Supported": "status_supported", "Experimental": "status_experimental", "Not yet supported": "status_not_supported", "Unknown": "status_unknown"}
        detected_labels = [f"{g.name}  ·  {tr(status_keys.get(g.status, 'status_unknown'))}" for g in detected_games]
        detected_combo.configure(values=detected_labels)
        if detected_games:
            supported_idx = next((i for i, game in enumerate(detected_games) if game.status == "Supported"), 0)
            detected_combo.current(supported_idx)
            select_detected_game()
        else:
            detected_var.set(tr("no_games_detected"))
            detect_status_var.set(tr("no_executable_found"))
            detect_status_lbl.configure(foreground="#cbd5e1", background="#334155")
            title_value_var.set(profile.title)
            author_value_var.set(profile.author)
            version_value_var.set(profile.version)
            header_title.configure(text=f"orbis-ounce Builder · {profile.title} (v{profile.version})")
            gen_btn.configure(state="normal")

    detect_btn = ttk.Button(folders, text=tr("detect_games"), command=on_detect_games)
    detect_btn.grid(row=4, column=1, columnspan=2, sticky="ew", padx=(6, 0), pady=(2, 2))

    def open_output() -> None:
        p = Path(out_var.get().strip() or str(profile.game_root / "out" / "wizard"))
        p.mkdir(parents=True, exist_ok=True)
        if sys.platform == "win32": os.startfile(str(p))  # type: ignore[attr-defined]
        elif sys.platform == "darwin": subprocess.Popen(["open", str(p)])
        else: subprocess.Popen(["xdg-open", str(p)])

    def export_log() -> None:
        p = filedialog.asksaveasfilename(title="Export build log", defaultextension=".log", filetypes=[("Log/text", "*.log *.txt")])
        if p:
            log_box.configure(state="normal")
            Path(p).write_text(log_box.get("1.0", "end-1c"), encoding="utf-8")
            log_box.configure(state="disabled")

    def prepare_sd() -> None:
        folder = filedialog.askdirectory(title=tr("choose_sd_root"))
        if folder:
            nro = Path(out_var.get()) / f"O2O-{profile.game_tag}-v{profile.version}.nro"
            prepared = prepare_sd_structure(profile, Path(folder), nro if nro.is_file() else None)
            append_log(f"[ok] SD structure prepared -> {prepared}")

    extra_row = ttk.Frame(main)
    extra_row.pack(fill="x", pady=(6, 0))
    ttk.Button(extra_row, text=tr("open_output"), command=open_output).pack(side="left", padx=(0, 6))
    ttk.Button(extra_row, text=tr("export_log"), command=export_log).pack(side="left", padx=(0, 6))
    ttk.Button(extra_row, text=tr("prepare_sd"), command=prepare_sd).pack(side="left")

    def apply_lang(*_args: object) -> None:
        lang = lang_var.get()
        lang_lbl.configure(text=tr("lang_label"))
        folders.configure(text=tr("folders"))
        dump_hint_lbl.configure(text=profile.dump_hint(lang))
        out_lbl.configure(text=tr("output_dir"))
        build_lbl.configure(text=tr("build_dir"))
        folder_btn.configure(text=tr("folder_btn"))
        elf_btn.configure(text=tr("elf_btn"))
        detected_lbl.configure(text=tr("detected_games"))
        detect_btn.configure(text=tr("detect_games"))
        corpus_check.configure(text=tr("corpus_step"))
        cancel_btn.configure(text=tr("cancel"))
        out_btn.configure(text=tr("browse"))
        build_btn.configure(text=tr("browse"))
        meta.configure(text=tr("metadata"))
        title_lbl.configure(text=tr("title"))
        author_lbl.configure(text=tr("author"))
        ver_lbl.configure(text=tr("version"))
        logo_lbl.configure(text=tr("logo"))
        logo_status_var.set(tr(str(icon_state["status_key"])))
        prereq_frame.configure(text=tr("prereqs"))
        refresh_prereqs()
        steps_frame.configure(text=tr("steps"))
        for i in range(8):
            st = step_states[i]
            step_vars[i].set(f"{STEP_PREFIX.get(st, '[ ]')} {tr(f'step_{i}')}")
        chk_btn.configure(text=tr("check_btn"))
        gen_btn.configure(text=tr("gen_btn"))
        setup_btn.configure(text=tr("setup_deps"))
        status_var.set(tr("ready"))
        on_detect_games()
        if elf_rel_var["rel"]:
            elf_var.set(f"{tr('exec_prefix')} {elf_rel_var['rel']}")
        else:
            elf_var.set(tr("exec_none"))

    lang_combo.bind("<<ComboboxSelected>>", apply_lang)

    append_log(f"{tr('intro_1')} · profile={profile.game} v{profile.version} ({profile.author})")
    append_log(tr("intro_2"))
    refresh_prereqs()
    if initial_dump:
        on_detect_games()
        root.after(150, on_check_dump)
    root.mainloop()
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--config", type=Path, required=False, help="Path to game build-config.json")
    ap.add_argument("--catalog", type=Path, required=False, help="Path to game catalog.json")
    ap.add_argument("--detect", type=Path, default=None, metavar="DUMP_ROOT", help="Detect games in a PS4 dump folder and exit")
    ap.add_argument("--json", action="store_true", help="Print detection results as JSON (with --detect)")
    ap.add_argument("--dump", type=Path, default=None, help="Path to user's PS4 dump folder")
    ap.add_argument("--out", type=Path, default=None, help="Output directory")
    ap.add_argument("--build-dir", type=Path, default=None, help="WSL build directory required for NRO generation")
    ap.add_argument("--run-corpus", action="store_true", help="Invoke PS4Recomp and pass its corpus-override.json to build_nro.py")
    ap.add_argument("--setup-deps", action="store_true", help="Set up the pinned PS4Recomp dependency and check host prerequisites")
    ap.add_argument("--build-relifter", action="store_true", help="Build PS4Recomp's Go relifter (with --setup-deps)")
    ap.add_argument("--lang", choices=("en", "es"), default="en", help="UI language (default: en)")
    ap.add_argument("--cli", action="store_true", help="Run without GUI")
    ap.add_argument("--check-only", action="store_true", help="Validate profile/toolchain/dump without generating files")
    args = ap.parse_args(argv)

    if args.setup_deps:
        command = [sys.executable, str(Path(__file__).resolve().with_name("setup_deps.py")), "--lang", args.lang]
        if args.build_relifter:
            command.append("--build-relifter")
        return subprocess.call(command)

    if args.detect is not None:
        profile = load_profile(args.config) if args.config else None
        print(format_detected_games(detect_games(args.detect, args.catalog, profile), as_json=args.json))
        return 0
    config_path = args.config
    if config_path is None and args.catalog is not None:
        catalog = json.loads(args.catalog.read_text(encoding="utf-8-sig"))
        supported = next((entry for entry in catalog.get("entries", []) if entry.get("status") == "Supported" and entry.get("build_config")), None)
        if supported:
            config_path = args.catalog.resolve().parent / supported["build_config"]
    if config_path is None:
        ap.error("--config is required unless --detect is used")

    profile = load_profile(config_path)
    if args.cli or args.check_only:
        out_dir = args.out or (profile.game_root / "out" / "wizard")
        return run_pipeline(
            profile, args.dump, out_dir,
            lang=args.lang,
            build_dir=args.build_dir,
            run_corpus=args.run_corpus,
            check_only=args.check_only,
        )
    return launch_gui(
        profile,
        initial_dump=str(args.dump) if args.dump else "",
        initial_out=str(args.out) if args.out else "",
        initial_build_dir=str(args.build_dir) if args.build_dir else "",
        initial_lang=args.lang,
        catalog_path=args.catalog,
    )


if __name__ == "__main__":
    raise SystemExit(main())
