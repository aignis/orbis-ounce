#!/usr/bin/env python3
"""Generic single-view Game-to-NRO Wizard (Draft B) for orbis-ounce.

Reads a per-game build-config.json (e.g. from orbis-ounce-mele) and provides:
  - A compact Windows tkinter/ttk GUI (zero mandatory third-party deps).
  - A headless --cli / --check-only mode for WSL, CI, and automation.

No proprietary game files, logos, or keys are bundled.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import threading
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable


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
    dump_required_paths: list[str] = field(default_factory=list)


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
    # Heuristic: if config lives under <repo>/games/<name>/build-config.json,
    # repo root is two levels up; otherwise parent dir.
    game_root = cp.parent
    if game_root.parent.name == "games":
        game_root = game_root.parent.parent
    o2o_rel = cfg.get("orbis_ounce_submodule", "deps/orbis-ounce")
    o2o_dir = (game_root / o2o_rel).resolve()
    if not o2o_dir.is_dir():
        o2o_dir = Path(__file__).resolve().parent.parent

    pm = cfg.get("patch_manifest")
    ie = cfg.get("icon_extractor")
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
        dump_required_paths=list(cfg.get("dump_required_paths", [])),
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
    s = str(p.resolve())
    if sys.platform != "win32":
        return s
    if len(s) >= 3 and s[1:3] == ":\\":
        return f"/mnt/{s[0].lower()}/" + s[3:].replace("\\", "/")
    return s.replace("\\", "/")


def validate_dump(profile: GameProfile, dump_dir: Path) -> tuple[bool, list[str]]:
    if not dump_dir.is_dir():
        return False, [f"No existe la carpeta de dump: {dump_dir}"]
    missing: list[str] = []
    for rel in profile.dump_required_paths:
        if not (dump_dir / rel).exists():
            missing.append(rel)
    if missing:
        return False, [f"Faltan entradas esperadas en el dump: {', '.join(missing)}"]
    return True, []


def build_nacp(profile: GameProfile, out_nacp: Path, log: Callable[[str], None]) -> bool:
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
        log("[warn] nacptool no disponible; se omite generación de .nacp")
        return False
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        log(f"[err] nacptool fallo (rc={r.returncode}): {(r.stderr or r.stdout).strip()}")
        return False
    log(f"[ok] build_nacp   -> {out_nacp.name} (author={profile.author}, version={profile.version})")
    return True


def run_pipeline(
    profile: GameProfile,
    dump_dir: Path | None,
    out_dir: Path,
    *,
    check_only: bool = False,
    log: Callable[[str], None] = print,
    progress: Callable[[int, str], None] | None = None,
) -> int:
    def step(pct: int, msg: str) -> None:
        if progress:
            progress(pct, msg)

    out_dir.mkdir(parents=True, exist_ok=True)
    step(10, "[1/5] Comprobando perfil y metadatos…")
    log(f"[ok] profile      -> {profile.game} ({profile.title}) v{profile.version} by {profile.author}")

    step(25, "[2/5] Comprobando toolchain…")
    tc = detect_toolchain()
    summary = "  ".join(f"{k}={'OK' if v else 'MISS'}" for k, v in tc.items())
    log(f"[{'ok' if all(tc.values()) else 'warn'}] toolchain    -> {summary}")

    if dump_dir is not None:
        step(40, "[3/5] Validando carpeta de dump…")
        ok, errs = validate_dump(profile, dump_dir)
        if not ok:
            for e in errs:
                log(f"[err] dump         -> {e}")
            return 1
        log(f"[ok] dump         -> {dump_dir}")
    else:
        log("[info] dump         -> no seleccionado (solo comprobación)")

    icon_out = out_dir / f"{profile.game}_icon_256.jpg"
    if not check_only and dump_dir is not None and profile.icon_extractor and profile.icon_extractor.is_file():
        step(55, "[3/5] Extrayendo logo del juego…")
        r = subprocess.run(
            [sys.executable, str(profile.icon_extractor), "--dump", str(dump_dir), "--out", str(icon_out)],
            capture_output=True, text=True,
        )
        if r.returncode == 0 and icon_out.is_file():
            log(f"[ok] extract_icon -> {icon_out.name}")
        else:
            log(f"[warn] extract_icon -> {(r.stderr or r.stdout).strip() or 'icono no encontrado en el dump'}")

    nacp_out = out_dir / f"{profile.game}-{profile.version}.nacp"
    if not check_only:
        step(75, "[4/5] Generando metadatos NACP…")
        build_nacp(profile, nacp_out, log)

    step(95, "[5/5] Verificando pasos de enlazado NRO…")
    if profile.patch_manifest:
        log(f"[ok] patches      -> {profile.patch_manifest.name}")
    nro_name = f"O2O-{profile.game_tag}-v{profile.version}.nro"
    log(f"[info] target NRO  -> {out_dir / nro_name}")
    if check_only:
        step(100, "Comprobación completada.")
        return 0

    log("[info] Siguiente paso de compilación: pasar --corpus / --providers a build/build_nro.py")
    log(f"[ok] wizard_ready -> {out_dir}")
    step(100, "Preparación completada.")
    return 0


def launch_gui(profile: GameProfile, initial_dump: str = "", initial_out: str = "") -> int:
    import tkinter as tk
    from tkinter import filedialog, ttk

    root = tk.Tk()
    root.title(f"orbis-ounce Builder · Profile: {profile.game_tag}")
    root.geometry("690x430")
    root.minsize(620, 390)

    style = ttk.Style(root)
    try:
        style.theme_use("vista" if sys.platform == "win32" else "clam")
    except tk.TclError:
        pass

    pad = {"padx": 12, "pady": 6}
    main = ttk.Frame(root, padding=14)
    main.pack(fill="both", expand=True)

    # Top row: folders (left) + metadata card (right)
    top = ttk.Frame(main)
    top.pack(fill="x", pady=(0, 10))
    top.columnconfigure(0, weight=1)

    folders = ttk.LabelFrame(top, text="Carpetas", padding=10)
    folders.grid(row=0, column=0, sticky="nsew", padx=(0, 10))
    folders.columnconfigure(0, weight=1)

    dump_var = tk.StringVar(value=initial_dump)
    out_var = tk.StringVar(value=initial_out or str(profile.game_root / "out" / "wizard"))

    ttk.Label(folders, text="Dump del juego (PS4)").grid(row=0, column=0, columnspan=2, sticky="w")
    ttk.Entry(folders, textvariable=dump_var).grid(row=1, column=0, sticky="ew", pady=(2, 8))
    ttk.Button(
        folders, text="Examinar…",
        command=lambda: (p := filedialog.askdirectory(title="Seleccionar carpeta de dump")) and dump_var.set(p),
    ).grid(row=1, column=1, padx=(6, 0), pady=(2, 8))

    ttk.Label(folders, text="Carpeta de salida").grid(row=2, column=0, columnspan=2, sticky="w")
    ttk.Entry(folders, textvariable=out_var).grid(row=3, column=0, sticky="ew", pady=(2, 0))
    ttk.Button(
        folders, text="Examinar…",
        command=lambda: (p := filedialog.askdirectory(title="Seleccionar carpeta de salida")) and out_var.set(p),
    ).grid(row=3, column=1, padx=(6, 0), pady=(2, 0))

    meta = ttk.LabelFrame(top, text="Metadatos del NRO", padding=10)
    meta.grid(row=0, column=1, sticky="nsew")

    icon_canvas = tk.Canvas(meta, width=64, height=64, highlightthickness=1, highlightbackground="#888")
    icon_canvas.grid(row=0, column=0, rowspan=4, padx=(0, 10))
    icon_canvas.create_rectangle(2, 2, 62, 62, outline="#999", dash=(3, 2))
    icon_canvas.create_text(32, 32, text="ICON\n256×256", font=("Consolas", 8), fill="#666", justify="center")

    ttk.Label(meta, text="Título:").grid(row=0, column=1, sticky="w")
    ttk.Label(meta, text=profile.title, font=("Consolas", 9, "bold")).grid(row=0, column=2, sticky="w", padx=(6, 0))
    ttk.Label(meta, text="Autor:").grid(row=1, column=1, sticky="w")
    ttk.Label(meta, text=profile.author, font=("Consolas", 9)).grid(row=1, column=2, sticky="w", padx=(6, 0))
    ttk.Label(meta, text="Versión:").grid(row=2, column=1, sticky="w")
    ttk.Label(meta, text=profile.version, font=("Consolas", 9)).grid(row=2, column=2, sticky="w", padx=(6, 0))
    ttk.Label(meta, text="Logo:").grid(row=3, column=1, sticky="w")
    ttk.Label(meta, text="auto" if profile.icon_extractor else "manual", font=("Consolas", 9)).grid(row=3, column=2, sticky="w", padx=(6, 0))

    # Action + progress bar
    action_row = ttk.Frame(main)
    action_row.pack(fill="x", pady=(0, 8))
    action_row.columnconfigure(0, weight=1)

    status_var = tk.StringVar(value="Listo para comprobar y preparar el NRO.")
    ttk.Label(action_row, textvariable=status_var).grid(row=0, column=0, sticky="w", pady=(0, 4))
    pbar = ttk.Progressbar(action_row, mode="determinate", maximum=100)
    pbar.grid(row=1, column=0, sticky="ew", padx=(0, 10))

    log_box = tk.Text(main, height=11, font=("Consolas", 9), wrap="word", state="disabled")
    log_box.pack(fill="both", expand=True)

    def append_log(line: str) -> None:
        def _do() -> None:
            log_box.configure(state="normal")
            log_box.insert("end", line + "\n")
            log_box.see("end")
            log_box.configure(state="disabled")
        root.after(0, _do)

    def set_progress(pct: int, msg: str) -> None:
        root.after(0, lambda: (pbar.configure(value=pct), status_var.set(msg)))

    def on_generate() -> None:
        gen_btn.configure(state="disabled")
        dump_text = dump_var.get().strip()
        out_text = out_var.get().strip()
        dump_path = Path(dump_text) if dump_text else None
        out_path = Path(out_text) if out_text else (profile.game_root / "out" / "wizard")

        def worker() -> None:
            try:
                rc = run_pipeline(
                    profile,
                    dump_path,
                    out_path,
                    check_only=(dump_path is None),
                    log=append_log,
                    progress=set_progress,
                )
                if rc != 0:
                    set_progress(0, "Error en la comprobación. Revisa el registro.")
            finally:
                root.after(0, lambda: gen_btn.configure(state="normal"))

        threading.Thread(target=worker, daemon=True).start()

    gen_btn = ttk.Button(action_row, text="Generar NRO", command=on_generate)
    gen_btn.grid(row=0, column=1, rowspan=2, sticky="ns")

    append_log(f"orbis-ounce wizard listo · perfil={profile.game} v{profile.version} ({profile.author})")
    append_log("Selecciona la carpeta del dump de PS4 y pulsa 'Generar NRO'.")
    root.mainloop()
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--config", type=Path, required=True, help="Path to game build-config.json")
    ap.add_argument("--dump", type=Path, default=None, help="Path to user's PS4 dump folder")
    ap.add_argument("--out", type=Path, default=None, help="Output directory")
    ap.add_argument("--cli", action="store_true", help="Run without GUI")
    ap.add_argument("--check-only", action="store_true", help="Validate profile/toolchain/dump without generating files")
    args = ap.parse_args(argv)

    profile = load_profile(args.config)
    if args.cli or args.check_only:
        out_dir = args.out or (profile.game_root / "out" / "wizard")
        return run_pipeline(profile, args.dump, out_dir, check_only=args.check_only)
    return launch_gui(
        profile,
        initial_dump=str(args.dump) if args.dump else "",
        initial_out=str(args.out) if args.out else "",
    )


if __name__ == "__main__":
    raise SystemExit(main())
