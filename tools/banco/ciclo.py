"""Orquestador de un solo comando para validar una candidata en banco (preflight -> build -> gate -> P [-> C])."""

from __future__ import annotations

import argparse
import ftplib
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, Callable

BANCO_DIR = Path(__file__).resolve().parent
REPO_ROOT = BANCO_DIR.parent.parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import informe
import tanda


DEFAULT_MIN_FREE_GB = 25.0
DEFAULT_ABORT_WORSE_MS = 1.0
REMOTE_RUNS_ROOT = tanda.REMOTE_RUNS_ROOT
REMOTE_SWITCH_ROOT = "/switch"


class CicloStepError(RuntimeError):
    """Error controlado que detiene el ciclo en el primer fallo."""

    def __init__(self, step: str, reason: str) -> None:
        self.step = step
        self.reason = reason
        super().__init__(f"[{step}] {reason}")


def _to_wsl_path(path: Path) -> str:
    """Convierte una ruta Windows (p. ej. V:\\...) a ruta WSL (/mnt/<drive>/...)."""
    resolved = str(path.resolve())
    if len(resolved) >= 2 and resolved[1] == ":":
        drive = resolved[0].lower()
        rest = resolved[2:].replace("\\", "/")
        return f"/mnt/{drive}{rest}"
    return resolved.replace("\\", "/")


def _default_cmd_runner(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    """Ejecuta un comando local o en WSL si estamos en Windows."""
    return subprocess.run(
        cmd,
        cwd=str(cwd) if cwd is not None else None,
        text=True,
        capture_output=True,
        check=False,
    )


def _wsl_wrap(cmd: list[str]) -> list[str]:
    """Envuelve un comando Python Linux en `wsl -d Ubuntu --` cuando corre en Windows."""
    if os.name == "nt":
        return ["wsl", "-d", "Ubuntu", "--", *cmd]
    return cmd


def _scene_and_camera_from_meta(meta: dict[str, Any]) -> tuple[str, str]:
    """Infiere escena ('normandy'|'eden') y camara ('fija'|'paseo'|'eden-pan') desde tanda-meta.json."""
    savedata = str(meta.get("savedata_dir") or "").lower()
    eden_pan = bool(meta.get("eden_pan"))
    walk_runs = list(meta.get("walk_runs") or [])
    if "eden" in savedata or eden_pan:
        scene = "eden"
    else:
        scene = "normandy"
    if eden_pan:
        camera = "eden-pan"
    elif walk_runs:
        camera = "paseo"
    else:
        camera = "fija"
    return scene, camera


def _resolve_nro_from_batch(batch_json_path: Path, variant_name: str | None) -> Path | None:
    """Localiza el fichero .nro de una variante a partir de batch.json / delivery.json."""
    if not batch_json_path.is_file():
        return None
    try:
        batch = json.loads(batch_json_path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return None
    variants = batch.get("variants") or {}
    entry = variants.get(variant_name) if variant_name and variant_name in variants else None
    if entry is None and variants:
        entry = next(iter(variants.values()))
    if isinstance(entry, dict):
        for key in ("nro", "output_nro", "path"):
            cand = entry.get(key)
            if cand and Path(cand).is_file():
                return Path(cand)
    out_dir = batch_json_path.parent
    if variant_name:
        delivery = out_dir / variant_name / "delivery.json"
        if delivery.is_file():
            try:
                deliv = json.loads(delivery.read_text(encoding="utf-8-sig"))
                for key in ("nro", "output_nro", "path"):
                    cand = deliv.get(key)
                    if cand and Path(cand).is_file():
                        return Path(cand)
            except (OSError, ValueError):
                pass
    for nro in sorted(out_dir.rglob("*.nro")):
        if "T5321" in nro.name.upper():
            return nro
    return None


def find_latest_valid_t5321_control(
    out_root: Path,
    scene: str,
    camera: str,
    control_override: Path | None = None,
) -> dict[str, Any]:
    """Busca y valida el ultimo control T5321 valido de la misma escena y camara."""
    if control_override is not None and not control_override.is_file():
        raise CicloStepError("preflight", f"Control NRO indicado no existe: {control_override}")

    if not out_root.is_dir():
        raise CicloStepError("preflight", f"Directorio de tandas no encontrado: {out_root}")

    candidates: list[Path] = []
    for d in out_root.iterdir():
        if d.is_dir() and (d / "tanda-meta.json").is_file() and (d / "resultado.json").is_file():
            candidates.append(d)
    candidates.sort(key=lambda p: (p / "resultado.json").stat().st_mtime, reverse=True)

    for tanda_dir in candidates:
        try:
            meta = json.loads((tanda_dir / "tanda-meta.json").read_text(encoding="utf-8-sig"))
            res = json.loads((tanda_dir / "resultado.json").read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            continue

        t_scene, t_camera = _scene_and_camera_from_meta(meta)
        if t_scene != scene or t_camera != camera:
            continue

        ctrl_nro = next(
            (n for n in (meta.get("nros") or []) if n.get("is_control") and "T5321" in str(n.get("name", "")).upper()),
            None,
        )
        if ctrl_nro is None:
            continue

        ctrl_bid = ctrl_nro.get("build_id")
        ctrl_var = next(
            (
                v for v in (res.get("variants") or [])
                if (ctrl_bid and v.get("build_id") == ctrl_bid) or v.get("variant") == ctrl_nro.get("name")
            ),
            None,
        )
        if not ctrl_var or int(ctrl_var.get("valid_passes") or 0) < 1:
            continue

        ms_ref = ctrl_var.get("aligned_mean_ms_pub")
        if ms_ref is None:
            ms_ref = ctrl_var.get("mean_ms_pub")
        if ms_ref is None:
            continue

        if control_override is not None:
            nro_path = control_override
        else:
            batch_info = ctrl_nro.get("batch") or {}
            batch_json = Path(batch_info["batch_json"]) if batch_info.get("batch_json") else None
            nro_path = _resolve_nro_from_batch(batch_json, batch_info.get("variant_name")) if batch_json else None
            if nro_path is None:
                continue

        return {
            "tanda_dir": str(tanda_dir),
            "tanda_name": tanda_dir.name,
            "nro_path": nro_path,
            "name": ctrl_nro.get("name"),
            "build_id": ctrl_bid,
            "ms_pub": float(ms_ref),
            "scene": t_scene,
            "camera": t_camera,
        }

    raise CicloStepError(
        "preflight",
        f"No se encontro ningun control T5321 valido para escena={scene} camara={camera} en {out_root}",
    )


def check_console_free(
    host: str,
    port: int,
    timeout: float,
    sw2_mod: Any | None = None,
) -> dict[str, Any]:
    """Comprueba que la consola tiene FTP accesible, /me1/runs/ sin runs pendientes y /switch/ accesible."""
    sw2 = sw2_mod or tanda.load_sw2_ftp()
    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            try:
                switch_entries = list(sw2.list_entries(ftp, REMOTE_SWITCH_ROOT))
            except (ftplib.Error, OSError, EOFError) as exc:
                raise CicloStepError("preflight", f"FTP {REMOTE_SWITCH_ROOT} inaccesible: {exc}") from exc

            pending_runs: list[str] = []
            try:
                build_entries = list(sw2.directory_entries(ftp, REMOTE_RUNS_ROOT))
            except ftplib.error_perm:
                build_entries = []
            for b_entry in build_entries:
                if not b_entry.get("directory") or not b_entry.get("name"):
                    continue
                b_name = b_entry["name"]
                b_path = f"{REMOTE_RUNS_ROOT}/{b_name}"
                try:
                    run_entries = list(sw2.directory_entries(ftp, b_path))
                except ftplib.error_perm:
                    run_entries = []
                for r_entry in run_entries:
                    if r_entry.get("directory") and r_entry.get("name"):
                        pending_runs.append(f"{b_name}/{r_entry['name']}")
            if pending_runs:
                raise CicloStepError(
                    "preflight",
                    f"Hay runs pendientes en {REMOTE_RUNS_ROOT}/: {', '.join(pending_runs[:5])}",
                )
            return {"switch_entries": len(switch_entries), "pending_runs": 0}
    except CicloStepError:
        raise
    except (ftplib.Error, OSError, EOFError) as exc:
        raise CicloStepError("preflight", f"FTP inaccesible en {host}:{port}: {exc}") from exc


def run_preflight(
    *,
    repo: Path,
    out_root: Path,
    scene: str,
    camera: str,
    savedata_dir: Path | None,
    control_override: Path | None,
    host: str,
    port: int,
    timeout: float,
    min_free_gb: float = DEFAULT_MIN_FREE_GB,
    skip_build: bool = False,
    sw2_mod: Any | None = None,
) -> dict[str, Any]:
    """Ejecuta todas las comprobaciones previas antes de compilar."""
    if not repo.is_dir():
        raise CicloStepError("preflight", f"Repositorio no encontrado: {repo}")
    if not skip_build:
        build_nro_py = repo / "build" / "build_nro.py"
        gate_nro_py = repo / "tools" / "gate_nro.py"
        if not build_nro_py.is_file():
            raise CicloStepError("preflight", f"Falta build_nro.py en {build_nro_py}")
        if not gate_nro_py.is_file():
            raise CicloStepError("preflight", f"Falta gate_nro.py en {gate_nro_py}")

    eden_flag = scene == "eden"
    try:
        resolved_save = tanda._resolve_scene_savedata_dir(savedata_dir, eden_pan=eden_flag)
        save_files = tanda._local_savedata_manifest(resolved_save)
    except (FileNotFoundError, ValueError, OSError) as exc:
        raise CicloStepError("preflight", f"Savedata invalido: {exc}") from exc

    usage_target = out_root if out_root.exists() else repo
    free_bytes = shutil.disk_usage(usage_target).free
    free_gb = free_bytes / (1024 ** 3)
    if free_gb < min_free_gb:
        raise CicloStepError(
            "preflight",
            f"Espacio insuficiente en {usage_target}: {free_gb:.1f} GiB < {min_free_gb:.1f} GiB",
        )

    console_info = check_console_free(host, port, timeout, sw2_mod=sw2_mod)
    ctrl_info = find_latest_valid_t5321_control(out_root, scene, camera, control_override=control_override)
    return {
        "savedata_dir": str(resolved_save),
        "savedata_files": len(save_files),
        "free_gb": round(free_gb, 2),
        "console": console_info,
        "control_ref": {**ctrl_info, "nro_path": str(ctrl_info["nro_path"])},
    }


def parse_build_result(build_out_dir: Path, variant: str) -> dict[str, int]:
    """Extrae objetos recompilados y reutilizados de <build_out>/<variant>/build-result.json."""
    br_path = build_out_dir / variant / "build-result.json"
    if not br_path.is_file():
        raise CicloStepError("build", f"No se encontro {br_path}")
    try:
        data = json.loads(br_path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError) as exc:
        raise CicloStepError("build", f"build-result.json ilegible en {br_path}: {exc}") from exc
    compiled = data.get("compiled")
    reused = data.get("reused")
    if not isinstance(compiled, list) or not isinstance(reused, int):
        raise CicloStepError("build", f"Formato invalido en {br_path}")
    return {"recompiled": len(compiled), "reused": reused}


def _find_built_nro(build_out_dir: Path, variant: str) -> Path:
    """Localiza el NRO generado por build_nro.py para la variante."""
    deliv_path = build_out_dir / variant / "delivery.json"
    if deliv_path.is_file():
        try:
            deliv = json.loads(deliv_path.read_text(encoding="utf-8-sig"))
            for key in ("nro", "output_nro", "path"):
                cand = deliv.get(key)
                if cand and Path(cand).is_file():
                    return Path(cand)
        except (OSError, ValueError):
            pass
    nros = sorted((build_out_dir / variant).glob("*.nro"))
    if nros:
        return nros[0]
    raise CicloStepError("build", f"No se encontro ningun .nro generado en {build_out_dir / variant}")


def run_build_step(
    *,
    repo: Path,
    commit: str,
    variant: str,
    task: str,
    build_out_dir: Path,
    allow_branch: bool = True,
    runner: Callable[..., subprocess.CompletedProcess[str]] = _default_cmd_runner,
) -> dict[str, Any]:
    """Ejecuta build/build_nro.py y parsea build-result.json."""
    cmd = _wsl_wrap([
        "python3",
        f"{_to_wsl_path(repo)}/build/build_nro.py",
        "--repo", _to_wsl_path(repo),
        "--commit", commit,
        "--variants", variant,
        "--task", task,
        "--output", _to_wsl_path(build_out_dir),
        *(["--allow-branch"] if allow_branch else []),
    ])
    res = runner(cmd, cwd=repo)
    if res.returncode != 0:
        detail = (res.stderr or res.stdout or "").strip().splitlines()
        msg = detail[-1] if detail else f"returncode={res.returncode}"
        raise CicloStepError("build", f"build_nro.py fallo: {msg}")
    counts = parse_build_result(build_out_dir, variant)
    nro_path = _find_built_nro(build_out_dir, variant)
    return {**counts, "nro_path": nro_path}


def run_gate_step(
    *,
    repo: Path,
    nro_path: Path,
    gate_trace: str,
    gate_guest: bool,
    gate_out_dir: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = _default_cmd_runner,
) -> dict[str, Any]:
    """Ejecuta tools/gate_nro.py sobre el NRO compilado."""
    cmd = _wsl_wrap([
        "python3",
        f"{_to_wsl_path(repo)}/tools/gate_nro.py",
        _to_wsl_path(nro_path),
        "--trace", gate_trace,
        "--out", _to_wsl_path(gate_out_dir),
        *(["--guest"] if gate_guest else []),
    ])
    res = runner(cmd, cwd=repo)
    if res.returncode != 0:
        detail = (res.stderr or res.stdout or "").strip().splitlines()
        msg = detail[-1] if detail else f"returncode={res.returncode}"
        raise CicloStepError("gate", f"gate_nro.py fallo: {msg}")
    return {"status": "PASS", "out": str(gate_out_dir)}


def _extract_pass_metrics(
    out_dir: Path,
    meta: dict[str, Any],
    build_id: str,
    session_id: str | None,
) -> dict[str, Any]:
    """Extrae ms alineada, draws/f y si arranco para una pasada recogida."""
    if not session_id:
        return {"arranca": False, "ms_alineada": None, "draws_f": None}
    run_dir = out_dir / build_id / session_id
    rm = tanda.analyze_single_run(run_dir, forced_hang=build_id in (meta.get("hung_builds") or []))
    aligned = tanda.compute_fps_aligned_window(run_dir / "fps.jsonl")
    ms_val = aligned.get("ms_pub") if aligned.get("ms_pub") is not None else rm.ms_pub
    win = {"frame_start_exact": 0, "frame_end_exact": rm.frames or 0}
    draws_info = informe._extract_draw_stats(run_dir, win)
    draws_f = draws_info.get("draws_per_pub")
    if draws_f is None and (run_dir / "t8-telemetry.log").is_file():
        tot_f, tot_d = 0, 0
        for line in (run_dir / "t8-telemetry.log").read_text(encoding="utf-8", errors="replace").splitlines():
            if m := informe._DRAW_BATCH_RE.match(line):
                f_cnt, d_cnt = map(int, m.groups())
                if f_cnt > 0:
                    tot_f += f_cnt
                    tot_d += d_cnt
        if tot_f > 0:
            draws_f = round(tot_d / tot_f, 2)
    return {
        "arranca": bool(rm.arranca and ms_val is not None),
        "ms_alineada": round(float(ms_val), 3) if ms_val is not None else None,
        "draws_f": draws_f,
        "reason": rm.reason,
    }


def format_summary_line(
    *,
    tanda_name: str,
    ms_alineada: float | None,
    draws_f: float | None,
    diff_ms: float | None,
    cuelgue: bool,
    status_tag: str,
) -> str:
    """Formatea la linea resumen unica exigida por T5529."""
    ms_s = f"{ms_alineada:.3f}" if ms_alineada is not None else "n/a"
    draws_s = f"{draws_f:.2f}" if draws_f is not None else "n/a"
    diff_s = f"{diff_ms:+.3f}ms" if diff_ms is not None else "n/a"
    hang_s = "SI" if cuelgue else "NO"
    return (
        f"CICLO {tanda_name} {status_tag} | ms_alineada={ms_s} | draws/f={draws_s} | "
        f"diff={diff_s} | cuelgue={hang_s}"
    )


def run_ciclo(args: argparse.Namespace, *, runner: Callable[..., subprocess.CompletedProcess[str]] = _default_cmd_runner) -> int:
    """Ejecuta el ciclo completo parando en el primer fallo."""
    steps_duration_s: dict[str, float] = {}
    out_dir = args.out_root / args.tanda
    if out_dir.exists():
        raise CicloStepError("preflight", f"La carpeta de ciclo ya existe: {out_dir}")

    t0 = time.monotonic()
    preflight = run_preflight(
        repo=args.repo,
        out_root=args.out_root,
        scene=args.escena,
        camera=args.camara,
        savedata_dir=args.savedata_dir,
        control_override=args.control,
        host=args.host,
        port=args.port,
        timeout=args.timeout,
        min_free_gb=args.min_free_gb,
        skip_build=args.nro is not None,
    )
    steps_duration_s["preflight"] = round(time.monotonic() - t0, 3)

    ctrl_ref = preflight["control_ref"]
    ctrl_nro = Path(ctrl_ref["nro_path"])
    ctrl_ref_ms = float(ctrl_ref["ms_pub"])

    if args.nro is not None:
        cand_nro = args.nro
        if not cand_nro.is_file():
            raise CicloStepError("preflight", f"NRO candidato no existe: {cand_nro}")
        build_info = {"recompiled": 0, "reused": 0, "skipped": True}
        steps_duration_s["build"] = 0.0
        steps_duration_s["gate"] = 0.0
    else:
        build_out_dir = args.build_out or (args.repo / "out" / f"ciclo-{args.tanda}-build")
        t_b = time.monotonic()
        b_res = run_build_step(
            repo=args.repo,
            commit=args.commit,
            variant=args.variants,
            task=args.task,
            build_out_dir=build_out_dir,
            allow_branch=True,
            runner=runner,
        )
        steps_duration_s["build"] = round(time.monotonic() - t_b, 3)
        cand_nro = b_res["nro_path"]
        build_info = {"recompiled": b_res["recompiled"], "reused": b_res["reused"]}

        t_g = time.monotonic()
        run_gate_step(
            repo=args.repo,
            nro_path=cand_nro,
            gate_trace=args.gate_trace,
            gate_guest=args.gate_guest,
            gate_out_dir=out_dir / "gate",
            runner=runner,
        )
        steps_duration_s["gate"] = round(time.monotonic() - t_g, 3)

    # Preparar tanda con P y C (se lanza P primero y C condicional en la misma tanda).
    specs = tanda.resolve_orden_specs(cand_nro, ctrl_nro, ["P", "C"])
    cand_spec = next(s for s in specs if not s.is_control)
    ctrl_spec = next(s for s in specs if s.is_control)
    p_remote = f"/switch/{cand_spec.remote_name}"
    c_remote = f"/switch/{ctrl_spec.remote_name}"

    savedata_path = Path(preflight["savedata_dir"])
    eden_pan = args.camara == "eden-pan"
    walk_runs = [1] if args.camara == "paseo" else []

    t_p = time.monotonic()
    meta = tanda.preparar(
        tanda_name=args.tanda,
        specs=specs,
        modo="tanda",
        reps=1,
        out_dir=out_dir,
        host=args.host,
        port=args.port,
        timeout=args.timeout,
        send_go_flag=False,
        backup_save=True,
        restore_save=True,
        savedata_dir=savedata_path,
        walk_runs=walk_runs,
        eden_pan=eden_pan,
        orden=["P"],
    )
    meta["lista"] = [p_remote]
    (out_dir / "tanda-meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")

    wait_p = tanda.ejecutar_con_restore(
        meta=meta,
        specs=specs,
        out_dir=out_dir,
        host=args.host,
        port=args.port,
        timeout=args.timeout,
        use_plugin_recover=True,
    )
    tanda.recoger(meta=meta, specs=[cand_spec], out_dir=out_dir, host=args.host, port=args.port, timeout=args.timeout, archivar=True)
    steps_duration_s["tanda_p"] = round(time.monotonic() - t_p, 3)

    p_sessions = [s for r in (meta.get("run_sessions") or []) if r.get("remote") == p_remote for s in r.get("sessions", [])]
    p_sid = p_sessions[-1] if p_sessions else None
    p_metrics = _extract_pass_metrics(out_dir, meta, cand_spec.build_id, p_sid)
    p_hung = (not wait_p.get("finished")) or (not p_metrics["arranca"]) or (cand_spec.build_id in (meta.get("hung_builds") or []))
    p_ms = p_metrics["ms_alineada"]
    p_diff_ref = round(p_ms - ctrl_ref_ms, 3) if p_ms is not None else None

    abort_after_p = p_hung or (p_diff_ref is not None and p_diff_ref > DEFAULT_ABORT_WORSE_MS)

    verdict_rc = 1
    if not abort_after_p:
        t_c = time.monotonic()
        meta["orden"] = ["P", "C"]
        meta["lista"] = [p_remote, c_remote]
        # Ejecutar solo la segunda pasada (C) en la misma tanda.
        c_meta = {**meta, "lista": [c_remote], "orden": ["C"]}
        wait_c = tanda.ejecutar_con_restore(
            meta=c_meta,
            specs=specs,
            out_dir=out_dir,
            host=args.host,
            port=args.port,
            timeout=args.timeout,
            use_plugin_recover=True,
        )
        meta["run_sessions"] = (meta.get("run_sessions") or []) + [
            {**r, "run_index": 2} for r in (c_meta.get("run_sessions") or [])
        ]
        meta["hung_builds"] = sorted(set(meta.get("hung_builds") or []) | set(c_meta.get("hung_builds") or []))
        meta["recovered_builds"] = sorted(set(meta.get("recovered_builds") or []) | set(c_meta.get("recovered_builds") or []))
        meta["recoveries"] = (meta.get("recoveries") or []) + (c_meta.get("recoveries") or [])
        (out_dir / "tanda-meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")

        tanda.recoger(meta=meta, specs=[ctrl_spec], out_dir=out_dir, host=args.host, port=args.port, timeout=args.timeout, archivar=True)
        steps_duration_s["tanda_c"] = round(time.monotonic() - t_c, 3)

        _, _, verdict_rc = tanda.judge_directory(out_dir, meta=meta)
        rep, _, _ = informe.generate_report(out_dir, meta=meta)
        res_summary, _, _ = tanda.summarize_tanda_results(out_dir, meta=meta)
        c_hung = (not wait_c.get("finished")) or (ctrl_spec.build_id in (meta.get("hung_builds") or []))
        by_var = {v["variant"]: v for v in res_summary.get("variants", [])}
        p_var = by_var.get(cand_spec.remote_name, {})
        c_var = by_var.get(ctrl_spec.remote_name, {})
        ms_final = p_var.get("aligned_mean_ms_pub") if p_var.get("aligned_mean_ms_pub") is not None else p_ms
        c_ms = c_var.get("aligned_mean_ms_pub")
        diff_final = round(ms_final - c_ms, 3) if (ms_final is not None and c_ms is not None) else p_diff_ref
        draws_final = p_metrics.get("draws_f")
        for n in rep.get("nros", []):
            if n.get("build_id") == cand_spec.build_id and n.get("draws_per_pub") is not None:
                draws_final = n["draws_per_pub"]
        cuelgue_final = p_hung or c_hung
        status_tag = "OK" if verdict_rc == 0 else "REVISAR"
    else:
        steps_duration_s["tanda_c"] = 0.0
        ms_final = p_ms
        diff_final = p_diff_ref
        draws_final = p_metrics.get("draws_f")
        cuelgue_final = p_hung
        status_tag = "ABORTADO_TRAS_P"
        res_summary = {"passes": [], "variants": [], "unexpected_runs": []}

    resultado_payload = {
        **res_summary,
        "ciclo": {
            "tanda": args.tanda,
            "escena": args.escena,
            "camara": args.camara,
            "steps_duration_s": steps_duration_s,
            "build": build_info,
            "control_ref": ctrl_ref,
            "ms_alineada": ms_final,
            "draws_f": draws_final,
            "diff_ms": diff_final,
            "cuelgue": cuelgue_final,
            "abortado_tras_p": abort_after_p,
            "pc_completo": not abort_after_p,
            "status": status_tag,
        },
    }
    (out_dir / "resultado.json").write_text(json.dumps(resultado_payload, indent=2) + "\n", encoding="utf-8")
    print(
        format_summary_line(
            tanda_name=args.tanda,
            ms_alineada=ms_final,
            draws_f=draws_final,
            diff_ms=diff_final,
            cuelgue=cuelgue_final,
            status_tag=status_tag,
        )
    )
    return 0 if (not abort_after_p and not cuelgue_final) else 1


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="ciclo.py", description="Ciclo completo: preflight -> build -> gate -> P [-> C]")
    p.add_argument("--tanda", required=True, help="Nombre del ciclo/tanda en out/banco/<tanda>")
    p.add_argument("--commit", default="HEAD", help="Commit a compilar con build_nro.py")
    p.add_argument("--variants", default="control", help="Variante de config.json para build_nro.py")
    p.add_argument("--task", default="T5529", help="Identificador de tarea para build_nro.py")
    p.add_argument("--nro", type=Path, default=None, help="NRO ya compilado (omite build_nro y gate)")
    p.add_argument("--escena", choices=("normandy", "eden"), default="normandy")
    p.add_argument("--camara", choices=("fija", "paseo", "eden-pan"), default="fija")
    p.add_argument("--savedata-dir", type=Path, default=None)
    p.add_argument("--control", type=Path, default=None, help="Ruta explicita al control T5321")
    p.add_argument("--gate-trace", choices=("on", "off"), default="off")
    p.add_argument("--gate-guest", action="store_true")
    p.add_argument("--repo", type=Path, default=REPO_ROOT)
    p.add_argument("--out-root", type=Path, default=REPO_ROOT / "out" / "banco")
    p.add_argument("--build-out", type=Path, default=None)
    p.add_argument("--host", default=os.environ.get("SW2_FTP_HOST", ""))
    p.add_argument("--port", type=int, default=5000)
    p.add_argument("--timeout", type=float, default=10.0)
    p.add_argument("--min-free-gb", type=float, default=DEFAULT_MIN_FREE_GB)
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return run_ciclo(args)
    except CicloStepError as exc:
        print(f"CICLO_FALLO paso={exc.step} motivo={exc.reason}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
