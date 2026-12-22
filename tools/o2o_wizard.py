#!/usr/bin/env python3
"""Generic single-view Game-to-NRO Wizard (Draft B) for orbis-ounce.

Reads a per-game build-config.json (e.g. from orbis-ounce-mele) and provides:
  - A compact Windows tkinter/ttk GUI (zero mandatory third-party deps;
    uses Pillow for live icon preview/resizing when installed).
  - A headless --cli / --check-only mode for WSL, CI, and automation.

No proprietary game files, logos, or keys are bundled.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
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
    dump_hint: str = "Carpeta raíz del dump de PS4 (donde está eboot.bin / .elf)"
    dump_required_paths: list[str] = field(default_factory=list)
    dump_elf_candidates: list[str] = field(default_factory=list)
    sd_copy_instructions: list[str] = field(default_factory=list)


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
        dump_hint=str(cfg.get("dump_hint", "Carpeta raíz del dump de PS4 (donde está eboot.bin / .elf)")),
        dump_required_paths=list(cfg.get("dump_required_paths", [])),
        dump_elf_candidates=list(cfg.get("dump_elf_candidates", ["eboot.bin", "Image0/eboot.bin"])),
        sd_copy_instructions=list(cfg.get("sd_copy_instructions", [])),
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


def resolve_dump_root_from_elf(profile: GameProfile, elf_path: Path) -> Path:
    """When user picks e.g. <root>/ME1/LTCG-BioGame.elf, return <root>."""
    p = elf_path.resolve()
    parent = p.parent
    # If parent matches a required subfolder name (e.g. ME1), step up to dump root
    if parent.name in profile.dump_required_paths and parent.parent != parent:
        return parent.parent
    # Also step up if grandparent contains any required path or sce_sys/icon0.png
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
    for pattern in ("*.elf", "eboot.bin"):
        for depth_glob in (pattern, f"*/{pattern}", f"*/*/{pattern}"):
            matches = sorted(dump_dir.glob(depth_glob))
            if matches:
                return matches[0]
    return None


def validate_dump(profile: GameProfile, dump_dir: Path) -> tuple[bool, list[str], list[str], Path | None]:
    if not dump_dir.is_dir():
        return False, [], [f"No existe la carpeta de dump: {dump_dir}"], None
    info: list[str] = []
    issues: list[str] = []
    elf = find_dump_elf(profile, dump_dir)
    if elf is not None:
        size_mb = elf.stat().st_size / (1024 * 1024)
        info.append(f"Ejecutable detectado: {elf.relative_to(dump_dir)} ({size_mb:.1f} MB)")
    else:
        issues.append("No se encontró ningún eboot.bin ni .elf (profundidad <= 2)")
    missing: list[str] = []
    for rel in profile.dump_required_paths:
        if (dump_dir / rel).exists():
            info.append(f"Carpeta requerida OK: {rel}")
        else:
            missing.append(rel)
    if missing:
        issues.append(f"Faltan entradas esperadas en el dump: {', '.join(missing)}")
    return len(issues) == 0, info, issues, elf


def extract_icon(profile: GameProfile, dump_dir: Path, out_path: Path) -> tuple[bool, str]:
    if not (profile.icon_extractor and profile.icon_extractor.is_file()):
        return False, "sin extractor de icono configurado"
    r = subprocess.run(
        [sys.executable, str(profile.icon_extractor), "--dump", str(dump_dir), "--out", str(out_path)],
        capture_output=True, text=True,
    )
    if r.returncode == 0 and out_path.is_file():
        return True, (r.stdout or "").strip() or str(out_path)
    return False, (r.stderr or r.stdout).strip() or "icono no encontrado en el dump"


def format_sd_instructions(profile: GameProfile, out_dir: Path, nro_name: str) -> list[str]:
    ctx = {
        "nro_name": nro_name,
        "nro_path": str(out_dir / nro_name),
        "version": profile.version,
        "game_tag": profile.game_tag,
    }
    if profile.sd_copy_instructions:
        return [line.format(**ctx) for line in profile.sd_copy_instructions]
    return [
        f"1. Copia {nro_name} a sdmc:/switch/{nro_name}",
        f"2. Copia los datos del juego a la carpeta SD configurada para {profile.game_tag}.",
    ]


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
    step_cb: Callable[[int, str], None] | None = None,
    icon_cb: Callable[[Path], None] | None = None,
) -> int:
    def step(pct: int, msg: str) -> None:
        if progress:
            progress(pct, msg)

    def mark(idx: int, state: str) -> None:
        if step_cb:
            step_cb(idx, state)

    out_dir.mkdir(parents=True, exist_ok=True)
    nro_name = f"O2O-{profile.game_tag}-v{profile.version}.nro"

    # Step 0: Dump validation
    mark(0, "run")
    if dump_dir is not None:
        step(15, "[1/5] Validando carpeta de dump…")
        ok, info_lines, errs, _elf = validate_dump(profile, dump_dir)
        for line in info_lines:
            log(f"[ok] dump         -> {line}")
        if not ok:
            mark(0, "err")
            for e in errs:
                log(f"[err] dump         -> {e}")
            return 1
        mark(0, "ok")
        log(f"[ok] dump         -> válido ({dump_dir})")
    else:
        mark(0, "warn")
        log("[info] dump         -> no seleccionado (solo comprobación)")

    # Step 1: Icon extraction (runs right after dump validation)
    icon_out = out_dir / f"{profile.game}_icon_256.jpg"
    if not check_only and dump_dir is not None:
        mark(1, "run")
        step(35, "[2/5] Extrayendo logo del juego…")
        ok_icon, msg = extract_icon(profile, dump_dir, icon_out)
        if ok_icon:
            mark(1, "ok")
            log(f"[ok] extract_icon -> {icon_out.name}")
            if icon_cb:
                icon_cb(icon_out)
        else:
            mark(1, "warn")
            log(f"[warn] extract_icon -> {msg}")
    else:
        mark(1, "warn" if check_only else "idle")

    # Step 2: Toolchain
    mark(2, "run")
    step(55, "[3/5] Comprobando toolchain…")
    tc = detect_toolchain()
    summary = "  ".join(f"{k}={'OK' if v else 'MISS'}" for k, v in tc.items())
    all_tc = all(tc.values())
    mark(2, "ok" if all_tc else "warn")
    log(f"[{'ok' if all_tc else 'warn'}] toolchain    -> {summary}")

    # Step 3: NACP metadata
    nacp_out = out_dir / f"{profile.game}-{profile.version}.nacp"
    if not check_only:
        mark(3, "run")
        step(75, "[4/5] Generando metadatos NACP…")
        if build_nacp(profile, nacp_out, log):
            mark(3, "ok")
        else:
            mark(3, "warn")
    else:
        mark(3, "warn")

    # Step 4: Link plan & exact SD copy instructions
    mark(4, "run")
    step(95, "[5/5] Preparando enlazado y guía de copia a SD…")
    if profile.patch_manifest:
        log(f"[ok] patches      -> {profile.patch_manifest.name}")
    log(f"[info] target NRO  -> {out_dir / nro_name}")
    if not check_only:
        log("[info] Siguiente paso de compilación: pasar --corpus / --providers a build/build_nro.py")
    log("")
    log("=== QUÉ COPIAR A LA SD DE SWITCH 2 ===")
    for line in format_sd_instructions(profile, out_dir, nro_name):
        log(f"  {line}")
    mark(4, "ok")
    step(100, "Comprobación completada." if check_only else "Preparación completada. Revisa la guía SD en el registro.")
    return 0


def launch_gui(profile: GameProfile, initial_dump: str = "", initial_out: str = "") -> int:
    import tkinter as tk
    from tkinter import filedialog, ttk

    root = tk.Tk()
    root.title(f"orbis-ounce Builder · Profile: {profile.game_tag}")
    root.geometry("780x580")
    root.minsize(700, 520)

    style = ttk.Style(root)
    try:
        style.theme_use("vista" if sys.platform == "win32" else "clam")
    except tk.TclError:
        pass

    main = ttk.Frame(root, padding=14)
    main.pack(fill="both", expand=True)

    # Top row: folders (left) + metadata & live logo preview (right)
    top = ttk.Frame(main)
    top.pack(fill="x", pady=(0, 8))
    top.columnconfigure(0, weight=1)

    folders = ttk.LabelFrame(top, text="Carpetas", padding=10)
    folders.grid(row=0, column=0, sticky="nsew", padx=(0, 10))
    folders.columnconfigure(0, weight=1)

    dump_var = tk.StringVar(value=initial_dump)
    out_var = tk.StringVar(value=initial_out or str(profile.game_root / "out" / "wizard"))
    elf_var = tk.StringVar(value="Ejecutable: (sin seleccionar)")

    ttk.Label(folders, text=profile.dump_hint).grid(row=0, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=dump_var).grid(row=1, column=0, sticky="ew", pady=(2, 4))
    ttk.Label(folders, textvariable=elf_var, font=("Consolas", 8), foreground="#555").grid(
        row=2, column=0, columnspan=3, sticky="w", pady=(0, 6)
    )

    ttk.Label(folders, text="Carpeta de salida").grid(row=3, column=0, columnspan=3, sticky="w")
    ttk.Entry(folders, textvariable=out_var).grid(row=4, column=0, sticky="ew", pady=(2, 0))
    ttk.Button(
        folders, text="Examinar…",
        command=lambda: (p := filedialog.askdirectory(title="Seleccionar carpeta de salida")) and out_var.set(p),
    ).grid(row=4, column=1, columnspan=2, sticky="ew", padx=(6, 0), pady=(2, 0))

    meta = ttk.LabelFrame(top, text="Metadatos del NRO", padding=10)
    meta.grid(row=0, column=1, sticky="nsew")

    icon_canvas = tk.Canvas(meta, width=72, height=72, highlightthickness=1, highlightbackground="#888")
    icon_canvas.grid(row=0, column=0, rowspan=4, padx=(0, 10))
    icon_state: dict[str, object] = {"photo": None}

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
                logo_status_var.set("extraído")
                return
            except Exception:
                pass
            try:
                if img_path.suffix.lower() == ".png":
                    photo = tk.PhotoImage(file=str(img_path))
                    icon_canvas.delete("all")
                    icon_state["photo"] = photo
                    icon_canvas.create_image(36, 36, image=photo)
                    logo_status_var.set("extraído")
            except Exception:
                logo_status_var.set("listo")
        root.after(0, _apply)

    draw_icon_placeholder()
    logo_status_var = tk.StringVar(value="auto" if profile.icon_extractor else "manual")

    ttk.Label(meta, text="Título:").grid(row=0, column=1, sticky="w")
    ttk.Label(meta, text=profile.title, font=("Consolas", 9, "bold")).grid(row=0, column=2, sticky="w", padx=(6, 0))
    ttk.Label(meta, text="Autor:").grid(row=1, column=1, sticky="w")
    ttk.Label(meta, text=profile.author, font=("Consolas", 9)).grid(row=1, column=2, sticky="w", padx=(6, 0))
    ttk.Label(meta, text="Versión:").grid(row=2, column=1, sticky="w")
    ttk.Label(meta, text=profile.version, font=("Consolas", 9)).grid(row=2, column=2, sticky="w", padx=(6, 0))
    ttk.Label(meta, text="Logo:").grid(row=3, column=1, sticky="w")
    ttk.Label(meta, textvariable=logo_status_var, font=("Consolas", 9)).grid(row=3, column=2, sticky="w", padx=(6, 0))

    # Explicit 5-step checklist panel
    steps_frame = ttk.LabelFrame(main, text="Pasos del proceso", padding=(10, 6))
    steps_frame.pack(fill="x", pady=(0, 8))
    step_titles = [
        "1. Dump válido (ELF + carpetas)",
        "2. Logo 256×256 extraído del dump",
        "3. Toolchain (devkitA64 · elf2nro · nacptool · PS4Recomp)",
        "4. Metadatos NACP (título, autor, versión)",
        "5. Preparación NRO y guía de copia a la SD",
    ]
    step_vars: list[tk.StringVar] = []
    step_labels: list[ttk.Label] = []
    STEP_PREFIX = {"idle": "[ ]", "run": "[..]", "ok": "[✓]", "warn": "[!]", "err": "[✗]"}
    STEP_COLOR = {"idle": "#555", "run": "#1d4ed8", "ok": "#15803d", "warn": "#b45309", "err": "#b91c1c"}

    for i, t in enumerate(step_titles):
        v = tk.StringVar(value=f"{STEP_PREFIX['idle']} {t}")
        lbl = ttk.Label(steps_frame, textvariable=v, font=("Consolas", 9), foreground=STEP_COLOR["idle"])
        lbl.grid(row=i, column=0, sticky="w", pady=1)
        step_vars.append(v)
        step_labels.append(lbl)

    def set_step(idx: int, state: str) -> None:
        def _do() -> None:
            if 0 <= idx < len(step_titles):
                step_vars[idx].set(f"{STEP_PREFIX.get(state, '[ ]')} {step_titles[idx]}")
                step_labels[idx].configure(foreground=STEP_COLOR.get(state, "#555"))
        root.after(0, _do)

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
            append_log("[warn] Selecciona primero la carpeta del dump o un .elf/eboot.bin.")
            return
        dump_path = Path(dump_text)
        ok, info_lines, errs, elf = validate_dump(profile, dump_path)
        append_log(f"--- Comprobación de dump: {dump_path} ---")
        for line in info_lines:
            append_log(f"[ok] {line}")
        for e in errs:
            append_log(f"[err] {e}")
        if elf is not None:
            elf_var.set(f"Ejecutable: {elf.relative_to(dump_path)}")
        else:
            elf_var.set("Ejecutable: (no encontrado)")
        set_step(0, "ok" if ok else "err")

        # Immediately extract & show logo preview when dump is selected
        if profile.icon_extractor and profile.icon_extractor.is_file():
            preview_dir.mkdir(parents=True, exist_ok=True)
            prev_icon = preview_dir / f"{profile.game}_preview.png"
            ok_icon, msg = extract_icon(profile, dump_path, prev_icon)
            if ok_icon:
                show_icon_image(prev_icon)
                set_step(1, "ok")
                append_log(f"[ok] Logo detectado y previsualizado ({prev_icon.name})")
            else:
                draw_icon_placeholder()
                logo_status_var.set("no encontrado")
                set_step(1, "warn")
                append_log(f"[warn] Logo: {msg}")

        if ok:
            status_var.set("Dump válido. Listo para generar NRO.")
            pbar.configure(value=40)
        else:
            status_var.set("El dump no cumple los requisitos. Revisa el registro.")
            pbar.configure(value=0)

    def pick_dump_dir() -> None:
        p = filedialog.askdirectory(title="Seleccionar carpeta raíz del dump")
        if p:
            dump_var.set(p)
            on_check_dump()

    def pick_elf_file() -> None:
        p = filedialog.askopenfilename(
            title="Seleccionar ejecutable PS4 (.elf / eboot.bin)",
            filetypes=[("PS4 Executable", "*.elf eboot.bin"), ("Todos los archivos", "*.*")],
        )
        if p:
            resolved = resolve_dump_root_from_elf(profile, Path(p))
            dump_var.set(str(resolved))
            on_check_dump()

    ttk.Button(folders, text="Carpeta…", command=pick_dump_dir).grid(row=1, column=1, padx=(6, 0), pady=(2, 4))
    ttk.Button(folders, text="Elegir .elf…", command=pick_elf_file).grid(row=1, column=2, padx=(4, 0), pady=(2, 4))

    def on_generate() -> None:
        gen_btn.configure(state="disabled")
        chk_btn.configure(state="disabled")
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
                    step_cb=set_step,
                    icon_cb=show_icon_image,
                )
                if rc != 0:
                    set_progress(0, "Error en la comprobación. Revisa el registro.")
            finally:
                root.after(0, lambda: (gen_btn.configure(state="normal"), chk_btn.configure(state="normal")))

        threading.Thread(target=worker, daemon=True).start()

    chk_btn = ttk.Button(action_row, text="Comprobar dump", command=on_check_dump)
    chk_btn.grid(row=0, column=1, rowspan=2, sticky="ns", padx=(0, 6))
    gen_btn = ttk.Button(action_row, text="Generar NRO", command=on_generate)
    gen_btn.grid(row=0, column=2, rowspan=2, sticky="ns")

    append_log(f"orbis-ounce wizard listo · perfil={profile.game} v{profile.version} ({profile.author})")
    append_log("Selecciona la carpeta raíz del dump o el archivo .elf (el logo se mostrará al instante).")
    if initial_dump:
        root.after(150, on_check_dump)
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
