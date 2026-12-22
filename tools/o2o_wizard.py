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
import shutil
import subprocess
import sys
import tempfile
import threading
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable


I18N: dict[str, dict[str, str]] = {
    "en": {
        "folders": "Folders",
        "output_dir": "Output folder",
        "build_dir": "WSL build dir (required to generate NRO)",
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
        "steps": "Build Steps",
        "step_0": "1. Valid dump (ELF + required folders)",
        "step_1": "2. 256×256 logo extracted from dump",
        "step_2": "3. Toolchain (devkitA64 · elf2nro · nacptool · PS4Recomp)",
        "step_3": "4. NACP metadata (title, author, version)",
        "step_4": "5. Build NRO (build_nro.py) & SD copy guide",
        "check_btn": "Check dump",
        "gen_btn": "Generate NRO",
        "ready": "Ready to validate and build the NRO.",
        "dump_missing_warn": "Select the dump folder or an .elf/eboot.bin first.",
        "dump_valid": "Dump is valid. Ready to generate NRO.",
        "dump_invalid": "Dump is missing required files. Check the log.",
        "check_done": "Validation complete.",
        "prep_done": "Complete. Review the SD copy guide in the log.",
        "err_check": "Validation failed. Check the log.",
        "lang_label": "UI:",
        "sd_header": "=== WHAT TO COPY TO YOUR SWITCH 2 SD CARD ===",
        "intro_1": "orbis-ounce wizard ready",
        "intro_2": "Select your PS4 dump root or .elf file (logo previews immediately).",
        "pick_dump_title": "Select dump root folder",
        "pick_out_title": "Select output folder",
        "pick_elf_title": "Select PS4 executable (.elf / eboot.bin)",
        "pick_build_title": "Select build directory",
        "s1_run": "[1/5] Validating dump folder…",
        "s2_run": "[2/5] Extracting game logo…",
        "s3_run": "[3/5] Checking toolchain…",
        "s4_run": "[4/5] Generating NACP metadata…",
        "s5_run": "[5/5] Running build_nro.py & SD copy guide…",
        "s5_skip": "[err] build_nro.py -> no --build-dir provided; no NRO was generated",
        "corpus_hint": "[info] corpus step  -> run PS4Recomp + scripts/assemble-lift.ps1 if corpus objects are not yet built",
        "no_dump": "[info] dump         -> not selected (check-only)",
        "nacp_missing": "[warn] nacptool not found; skipping .nacp generation",
    },
    "es": {
        "folders": "Carpetas",
        "output_dir": "Carpeta de salida",
        "build_dir": "Carpeta build WSL (necesaria para generar el NRO)",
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
        "steps": "Pasos del proceso",
        "step_0": "1. Dump válido (ELF + carpetas)",
        "step_1": "2. Logo 256×256 extraído del dump",
        "step_2": "3. Toolchain (devkitA64 · elf2nro · nacptool · PS4Recomp)",
        "step_3": "4. Metadatos NACP (título, autor, versión)",
        "step_4": "5. Compilar NRO (build_nro.py) y guía SD",
        "check_btn": "Comprobar dump",
        "gen_btn": "Generar NRO",
        "ready": "Listo para comprobar y generar el NRO.",
        "dump_missing_warn": "Selecciona primero la carpeta del dump o un .elf/eboot.bin.",
        "dump_valid": "Dump válido. Listo para generar NRO.",
        "dump_invalid": "El dump no cumple los requisitos. Revisa el registro.",
        "check_done": "Comprobación completada.",
        "prep_done": "Completado. Revisa la guía SD en el registro.",
        "err_check": "Error en la comprobación. Revisa el registro.",
        "lang_label": "Idioma:",
        "sd_header": "=== QUÉ COPIAR A LA SD DE SWITCH 2 ===",
        "intro_1": "orbis-ounce wizard listo",
        "intro_2": "Selecciona la raíz del dump o el archivo .elf (el logo se mostrará al instante).",
        "pick_dump_title": "Seleccionar carpeta raíz del dump",
        "pick_out_title": "Seleccionar carpeta de salida",
        "pick_elf_title": "Seleccionar ejecutable PS4 (.elf / eboot.bin)",
        "pick_build_title": "Seleccionar carpeta build",
        "s1_run": "[1/5] Validando carpeta de dump…",
        "s2_run": "[2/5] Extrayendo logo del juego…",
        "s3_run": "[3/5] Comprobando toolchain…",
        "s4_run": "[4/5] Generando metadatos NACP…",
        "s5_run": "[5/5] Ejecutando build_nro.py y guía SD…",
        "s5_skip": "[err] build_nro.py -> falta --build-dir; no se generó ningún NRO",
        "corpus_hint": "[info] corpus step  -> ejecuta PS4Recomp + scripts/assemble-lift.ps1 si el corpus aún no está compilado",
        "no_dump": "[info] dump         -> no seleccionado (solo comprobación)",
        "nacp_missing": "[warn] nacptool no disponible; se omite generación de .nacp",
    },
}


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
        dump_elf_sha256=cfg.get("dump_elf_sha256"),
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


def detect_toolchain() -> dict[str, bool]:
    return {
        "devkitA64": shutil.which("aarch64-none-elf-gcc") is not None
        or _wsl_has("/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc"),
        "elf2nro": shutil.which("elf2nro") is not None
        or _wsl_has("/opt/devkitpro/tools/bin/elf2nro"),
        "nacptool": shutil.which("nacptool") is not None
        or _wsl_has("/opt/devkitpro/tools/bin/nacptool"),
        "PS4Recomp": shutil.which("ps4-recomp") is not None
        or Path(r"C:\src\PS4Recomp\ps4-recomp.exe").exists(),
    }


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

    if sys.platform == "win32":
        if not shutil.which("wsl"):
            log("[err] WSL is required on Windows to run build_nro.py")
            return 1, run_out
        quoted = shlex.join(args)
        cmd = ["wsl", "bash", "-lc", f"export DEVKITPRO=/opt/devkitpro DEVKITA64=/opt/devkitpro/devkitA64 && {quoted}"]
    else:
        cmd = args

    log(f"[..] build_nro.py -> {' '.join(args[:6])} …")
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    assert proc.stdout is not None
    for line in proc.stdout:
        line = line.rstrip()
        if line:
            log(f"     {line}")
    return proc.wait(), run_out


def run_corpus_ps4recomp(elf_path: Path, lift_out: Path, log: Callable[[str], None]) -> int:
    recomp = shutil.which("ps4-recomp") or (
        r"C:\src\PS4Recomp\ps4-recomp.exe" if Path(r"C:\src\PS4Recomp\ps4-recomp.exe").exists() else None
    )
    if not recomp:
        log("[err] PS4Recomp not found; cannot generate corpus automatically")
        return 1
    lift_out.mkdir(parents=True, exist_ok=True)
    cmd = [recomp, "build", str(elf_path), "-o", str(lift_out), "-compile=false"]
    log(f"[..] PS4Recomp    -> {' '.join(cmd)}")
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    assert proc.stdout is not None
    for line in proc.stdout:
        line = line.rstrip()
        if line:
            log(f"     {line}")
    return proc.wait()


def run_pipeline(
    profile: GameProfile,
    dump_dir: Path | None,
    out_dir: Path,
    *,
    lang: str = "en",
    build_dir: Path | None = None,
    run_corpus: bool = False,
    check_only: bool = False,
    log: Callable[[str], None] = print,
    progress: Callable[[int, str], None] | None = None,
    step_cb: Callable[[int, str], None] | None = None,
    icon_cb: Callable[[Path], None] | None = None,
) -> int:
    t = I18N.get(lang, I18N["en"])

    def step(pct: int, msg: str) -> None:
        if progress:
            progress(pct, msg)

    def mark(idx: int, state: str) -> None:
        if step_cb:
            step_cb(idx, state)

    if not check_only and build_dir is None:
        mark(4, "err")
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

    # Step 0: Dump validation
    mark(0, "run")
    if dump_dir is not None:
        step(15, t["s1_run"])
        ok, info_lines, errs, elf_path = validate_dump(profile, dump_dir, lang=lang)
        for line in info_lines:
            log(f"[ok] dump         -> {line}")
        if not ok:
            mark(0, "err")
            for e in errs:
                log(f"[err] dump         -> {e}")
            return 1
        mark(0, "ok")
        log(f"[ok] dump         -> {dump_dir}")
    else:
        mark(0, "warn")
        log(t["no_dump"])

    # Step 1: Icon extraction (right after dump check)
    icon_out = out_dir / f"{profile.game}_icon_256.jpg"
    if not check_only and dump_dir is not None:
        mark(1, "run")
        step(35, t["s2_run"])
        ok_icon, msg = extract_icon(profile, dump_dir, icon_out)
        if ok_icon:
            mark(1, "ok")
            log(f"[ok] extract_icon -> {icon_out.name}")
            if icon_cb:
                icon_cb(icon_out)
        else:
            mark(1, "err")
            log(f"[err] extract_icon -> {msg}")
            return 1
    else:
        mark(1, "warn" if check_only else "idle")

    # Step 2: Toolchain
    mark(2, "run")
    step(55, t["s3_run"])
    tc = detect_toolchain()
    summary = "  ".join(f"{k}={'OK' if v else 'MISS'}" for k, v in tc.items())
    all_tc = all(tc.values())
    mark(2, "ok" if all_tc else "warn")
    log(f"[{'ok' if all_tc else 'warn'}] toolchain    -> {summary}")

    # Step 3: NACP metadata
    nacp_out = out_dir / f"{profile.game}-{profile.version}.nacp"
    if not check_only:
        mark(3, "run")
        step(70, t["s4_run"])
        if build_nacp(profile, nacp_out, lang, log):
            mark(3, "ok")
        else:
            mark(3, "err")
            return 1
    else:
        mark(3, "warn")

    # Step 4: Optional corpus + build_nro.py execution + SD copy guide
    mark(4, "run")
    step(85, t["s5_run"])
    if profile.patch_manifest:
        log(f"[ok] patches      -> {profile.patch_manifest.name}")
    log(f"[info] target NRO  -> {out_dir / nro_name}")

    build_rc = 0
    if not check_only and run_corpus and elf_path is not None:
        c_rc = run_corpus_ps4recomp(elf_path, out_dir / "lift", log)
        if c_rc != 0:
            mark(4, "err")
            return c_rc
    elif not check_only:
        log(t["corpus_hint"])

    if not check_only and build_dir is not None:
        if sys.platform != "win32" and not build_dir.is_dir():
            mark(4, "err")
            log(f"[err] build_nro.py -> build directory does not exist: {build_dir}")
            return 1
        build_rc, run_out = run_build_nro(
            profile, build_dir, out_dir, nacp_out,
            icon_out if icon_out.is_file() else None, log,
        )
        if build_rc != 0:
            mark(4, "err")
            log(f"[err] build_nro.py failed (rc={build_rc})")
            return build_rc
        candidates = sorted(run_out.rglob("*.nro")) if run_out.is_dir() else []
        if not candidates:
            mark(4, "err")
            log(f"[err] build_nro.py -> exited successfully but produced no NRO in this run: {run_out}")
            return 1
        if len(candidates) != 1:
            mark(4, "err")
            log(f"[err] build_nro.py -> expected one NRO in this run, found {len(candidates)}")
            return 1
        nro_path = out_dir / nro_name
        checker = profile.orbis_ounce_dir / "scripts" / "check_nro.py"
        if not checker.is_file():
            mark(4, "err")
            log(f"[err] check_nro.py not found at {checker}")
            return 1
        check = subprocess.run([sys.executable, str(checker), "--require-icon", "--version", profile.version, "--title", profile.title, "--author", profile.author, str(candidates[0])], capture_output=True, text=True)
        log((check.stdout or "").rstrip())
        if check.returncode != 0:
            mark(4, "err")
            log(f"[err] final NRO verification failed: {(check.stderr or '').strip()}")
            return check.returncode
        staged = run_out / (nro_name + ".partial")
        shutil.copy2(candidates[0], staged)
        staged.replace(nro_path)
    if check_only:
        mark(4, "idle")
        step(100, t["check_done"])
        return 0

    log("")
    log(t["sd_header"])
    for line in format_sd_instructions(profile, out_dir, nro_name, lang=lang):
        log(f"  {line}")
    mark(4, "ok")
    step(100, t["check_done"] if check_only else t["prep_done"])
    return 0


def launch_gui(
    profile: GameProfile,
    initial_dump: str = "",
    initial_out: str = "",
    initial_build_dir: str = "",
    initial_lang: str = "en",
) -> int:
    import tkinter as tk
    from tkinter import filedialog, ttk

    lang_var = tk.StringVar(value=initial_lang if initial_lang in I18N else "en")
    step_states = ["idle"] * 5
    icon_state: dict[str, object] = {"photo": None, "status_key": "logo_auto" if profile.icon_extractor else "logo_manual"}

    def tr(key: str) -> str:
        return I18N[lang_var.get()][key]

    root = tk.Tk()
    root.title(f"orbis-ounce Builder · Profile: {profile.game_tag}")
    root.geometry("800x620")
    root.minsize(720, 560)

    style = ttk.Style(root)
    try:
        style.theme_use("vista" if sys.platform == "win32" else "clam")
    except tk.TclError:
        pass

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
    out_var = tk.StringVar(value=initial_out or str(profile.game_root / "out" / "wizard"))
    build_var = tk.StringVar(value=initial_build_dir)
    elf_rel_var: dict[str, str] = {"rel": ""}
    elf_var = tk.StringVar(value=tr("exec_none"))

    dump_hint_lbl = ttk.Label(folders, text=profile.dump_hint(lang_var.get()))
    dump_hint_lbl.grid(row=0, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=dump_var).grid(row=1, column=0, sticky="ew", pady=(2, 4))
    ttk.Label(folders, textvariable=elf_var, font=("Consolas", 8), foreground="#555").grid(
        row=2, column=0, columnspan=3, sticky="w", pady=(0, 6)
    )

    out_lbl = ttk.Label(folders, text=tr("output_dir"))
    out_lbl.grid(row=3, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=out_var).grid(row=4, column=0, sticky="ew", pady=(2, 6))
    out_btn = ttk.Button(
        folders, text=tr("browse"),
        command=lambda: (p := filedialog.askdirectory(title=tr("pick_out_title"))) and out_var.set(p),
    )
    out_btn.grid(row=4, column=1, columnspan=2, sticky="ew", padx=(6, 0), pady=(2, 6))

    build_lbl = ttk.Label(folders, text=tr("build_dir"))
    build_lbl.grid(row=5, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=build_var).grid(row=6, column=0, sticky="ew", pady=(2, 0))
    build_btn = ttk.Button(
        folders, text=tr("browse"),
        command=lambda: (p := filedialog.askdirectory(title=tr("pick_build_title"))) and build_var.set(p),
    )
    build_btn.grid(row=6, column=1, columnspan=2, sticky="ew", padx=(6, 0), pady=(2, 0))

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
    ttk.Label(meta, text=profile.title, font=("Consolas", 9, "bold")).grid(row=0, column=2, sticky="w", padx=(6, 0))
    author_lbl = ttk.Label(meta, text=tr("author"))
    author_lbl.grid(row=1, column=1, sticky="w")
    ttk.Label(meta, text=profile.author, font=("Consolas", 9)).grid(row=1, column=2, sticky="w", padx=(6, 0))
    ver_lbl = ttk.Label(meta, text=tr("version"))
    ver_lbl.grid(row=2, column=1, sticky="w")
    ttk.Label(meta, text=profile.version, font=("Consolas", 9)).grid(row=2, column=2, sticky="w", padx=(6, 0))
    logo_lbl = ttk.Label(meta, text=tr("logo"))
    logo_lbl.grid(row=3, column=1, sticky="w")
    ttk.Label(meta, textvariable=logo_status_var, font=("Consolas", 9)).grid(row=3, column=2, sticky="w", padx=(6, 0))

    # 5-step checklist
    steps_frame = ttk.LabelFrame(main, text=tr("steps"), padding=(10, 6))
    steps_frame.pack(fill="x", pady=(0, 8))
    step_vars: list[tk.StringVar] = []
    step_labels: list[ttk.Label] = []
    STEP_PREFIX = {"idle": "[ ]", "run": "[..]", "ok": "[✓]", "warn": "[!]", "err": "[✗]"}
    STEP_COLOR = {"idle": "#555", "run": "#1d4ed8", "ok": "#15803d", "warn": "#b45309", "err": "#b91c1c"}

    for i in range(5):
        v = tk.StringVar(value=f"{STEP_PREFIX['idle']} {tr(f'step_{i}')}")
        lbl = ttk.Label(steps_frame, textvariable=v, font=("Consolas", 9), foreground=STEP_COLOR["idle"])
        lbl.grid(row=i, column=0, sticky="w", pady=1)
        step_vars.append(v)
        step_labels.append(lbl)

    def set_step(idx: int, state: str) -> None:
        def _do() -> None:
            if 0 <= idx < 5:
                step_states[idx] = state
                step_vars[idx].set(f"{STEP_PREFIX.get(state, '[ ]')} {tr(f'step_{idx}')}")
                step_labels[idx].configure(foreground=STEP_COLOR.get(state, "#555"))
        root.after(0, _do)

    # Action + progress bar
    action_row = ttk.Frame(main)
    action_row.pack(fill="x", pady=(0, 8))
    action_row.columnconfigure(0, weight=1)

    status_var = tk.StringVar(value=tr("ready"))
    ttk.Label(action_row, textvariable=status_var).grid(row=0, column=0, sticky="w", pady=(0, 4))
    pbar = ttk.Progressbar(action_row, mode="determinate", maximum=100)
    pbar.grid(row=1, column=0, sticky="ew", padx=(0, 10))

    log_box = tk.Text(main, height=11, font=("Consolas", 9), wrap="word", state="disabled")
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
        set_step(0, "ok" if ok else "err")

        if profile.icon_extractor and profile.icon_extractor.is_file():
            preview_dir.mkdir(parents=True, exist_ok=True)
            prev_icon = preview_dir / f"{profile.game}_preview.png"
            ok_icon, msg = extract_icon(profile, dump_path, prev_icon)
            if ok_icon:
                show_icon_image(prev_icon)
                set_step(1, "ok")
                append_log(f"[ok] Logo preview ready ({prev_icon.name})")
            else:
                draw_icon_placeholder()
                icon_state["status_key"] = "logo_missing"
                logo_status_var.set(tr("logo_missing"))
                set_step(1, "warn")
                append_log(f"[warn] Logo: {msg}")

        if ok:
            status_var.set(tr("dump_valid"))
            pbar.configure(value=40)
        else:
            status_var.set(tr("dump_invalid"))
            pbar.configure(value=0)

    def pick_dump_dir() -> None:
        p = filedialog.askdirectory(title=tr("pick_dump_title"))
        if p:
            dump_var.set(p)
            on_check_dump()

    def pick_elf_file() -> None:
        p = filedialog.askopenfilename(
            title=tr("pick_elf_title"),
            filetypes=[("PS4 Executable", "*.elf eboot.bin"), ("All files", "*.*")],
        )
        if p:
            dump_var.set(str(resolve_dump_root_from_elf(profile, Path(p))))
            on_check_dump()

    folder_btn = ttk.Button(folders, text=tr("folder_btn"), command=pick_dump_dir)
    folder_btn.grid(row=1, column=1, padx=(6, 0), pady=(2, 4))
    elf_btn = ttk.Button(folders, text=tr("elf_btn"), command=pick_elf_file)
    elf_btn.grid(row=1, column=2, padx=(4, 0), pady=(2, 4))

    def on_generate() -> None:
        gen_btn.configure(state="disabled")
        chk_btn.configure(state="disabled")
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
                    check_only=(dump_path is None),
                    log=append_log,
                    progress=set_progress,
                    step_cb=set_step,
                    icon_cb=show_icon_image,
                )
                if rc != 0:
                    set_progress(0, tr("err_check"))
            finally:
                root.after(0, lambda: (gen_btn.configure(state="normal"), chk_btn.configure(state="normal")))

        threading.Thread(target=worker, daemon=True).start()

    chk_btn = ttk.Button(action_row, text=tr("check_btn"), command=on_check_dump)
    chk_btn.grid(row=0, column=1, rowspan=2, sticky="ns", padx=(0, 6))
    gen_btn = ttk.Button(action_row, text=tr("gen_btn"), command=on_generate)
    gen_btn.grid(row=0, column=2, rowspan=2, sticky="ns")

    def apply_lang(*_args: object) -> None:
        lang = lang_var.get()
        lang_lbl.configure(text=tr("lang_label"))
        folders.configure(text=tr("folders"))
        dump_hint_lbl.configure(text=profile.dump_hint(lang))
        out_lbl.configure(text=tr("output_dir"))
        build_lbl.configure(text=tr("build_dir"))
        folder_btn.configure(text=tr("folder_btn"))
        elf_btn.configure(text=tr("elf_btn"))
        out_btn.configure(text=tr("browse"))
        build_btn.configure(text=tr("browse"))
        meta.configure(text=tr("metadata"))
        title_lbl.configure(text=tr("title"))
        author_lbl.configure(text=tr("author"))
        ver_lbl.configure(text=tr("version"))
        logo_lbl.configure(text=tr("logo"))
        logo_status_var.set(tr(str(icon_state["status_key"])))
        steps_frame.configure(text=tr("steps"))
        for i in range(5):
            st = step_states[i]
            step_vars[i].set(f"{STEP_PREFIX.get(st, '[ ]')} {tr(f'step_{i}')}")
        chk_btn.configure(text=tr("check_btn"))
        gen_btn.configure(text=tr("gen_btn"))
        status_var.set(tr("ready"))
        if elf_rel_var["rel"]:
            elf_var.set(f"{tr('exec_prefix')} {elf_rel_var['rel']}")
        else:
            elf_var.set(tr("exec_none"))

    lang_combo.bind("<<ComboboxSelected>>", apply_lang)

    append_log(f"{tr('intro_1')} · profile={profile.game} v{profile.version} ({profile.author})")
    append_log(tr("intro_2"))
    if initial_dump:
        root.after(150, on_check_dump)
    root.mainloop()
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--config", type=Path, required=True, help="Path to game build-config.json")
    ap.add_argument("--dump", type=Path, default=None, help="Path to user's PS4 dump folder")
    ap.add_argument("--out", type=Path, default=None, help="Output directory")
    ap.add_argument("--build-dir", type=Path, default=None, help="WSL build directory required for NRO generation")
    ap.add_argument("--run-corpus", action="store_true", help="Invoke PS4Recomp to lift the detected ELF before build_nro.py")
    ap.add_argument("--lang", choices=("en", "es"), default="en", help="UI language (default: en)")
    ap.add_argument("--cli", action="store_true", help="Run without GUI")
    ap.add_argument("--check-only", action="store_true", help="Validate profile/toolchain/dump without generating files")
    args = ap.parse_args(argv)

    profile = load_profile(args.config)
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
    )


if __name__ == "__main__":
    raise SystemExit(main())
