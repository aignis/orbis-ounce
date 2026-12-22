#!/usr/bin/env python3
"""Suite autonoma de tandas en consola Switch 2 (FTP + veredicto determinista).

Reutiliza tools/sw2_ftp para subir NROs/lista, consultar progreso, recoger
runs de /me1/runs/<build_id>/ y archivar opcionalmente. Juzga arranque,
rendimiento vs control y capturas PPM P6 sin depender de IA.
"""
from __future__ import annotations

import argparse
import contextlib
import ctypes
import ftplib
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import math
import os
import posixpath
import re
import shutil
import signal
import statistics
import subprocess
import sys
import time
import traceback
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

try:
    import plugin_ctl
except ImportError:
    from tools.banco import plugin_ctl
from types import SimpleNamespace

# ---------------------------------------------------------------------------
# Umbrales fijos de veredicto (ajustar aqui; sin IA)
# ---------------------------------------------------------------------------
POLL_INTERVAL_S = 5.0
STALL_TIMEOUT_S = 180.0
STARTUP_STALL_TIMEOUT_S = 60.0     # falso arranque si active_run_dir no crece en 60 s antes de fps.jsonl
DEFAULT_TIMEOUT_NRO_S = 300.0      # techo total por run
STARTUP_MAX_S = 60.0               # frames > 0 antes de 60 s => ARRANCA
DEFAULT_REPS_TANDA = 2             # repeticiones por NRO en --modo tanda
DEFAULT_MAX_TANDA_NROS = 6         # maximo por defecto de lanzamientos en lista.txt (#944)
MIN_MS_PUB_NOISE_FLOOR = 1.0       # suelo minimo de ruido en ms/pub
NOISE_SIGMA_MULT = 2.0             # multiplicador sobre dispersion del control
FASES_WORSE_STOP_MS = 0.3          # si P - C > 0.3 ms en Normandy, parar (NO SE QUEDA)
FASES_CLEAR_IMPROVE_MS = 1.5       # mejora > 1.5 ms en ambas escenas => clara con 1 ronda
FASES_ROUND2_MIN_DELTA_MS = -1.5   # limite inferior para requerir 2a ronda (P C)
FASES_ROUND2_MAX_DELTA_MS = -0.3   # limite superior para requerir 2a ronda (P C)
PPM_CHANNEL_TOL = 8                # tolerancia por canal RGB (0..255)
PPM_MAX_MAE = 3.0                  # MAE maximo antes de REVISAR IMAGEN
PPM_MAX_DIFF_PCT = 8.0             # % maximo de pixeles > tolerancia
PPM_NEARBLACK_CHANNEL_MAX = 16     # max(R, G, B) <= 16 considerado casi negro
PPM_NEARBLACK_CELL_PX = 20         # tamano de celda (px) para manchas casi negras
PPM_MAX_CELL_NEARBLACK_DELTA_PP = 30.0  # delta maximo (+pp) por celda 20x20 antes de REVISAR_IMAGEN
PPM_BLACK_CHANNEL_MAX = 8          # RGB <= 8 considerado negro
PPM_BLACK_MIN_PCT = 98.0           # >= 98% pixeles negros => captura negra
PPM_MAGENTA_R_MIN = 140            # umbrales RGB para rosa/magenta corrupto
PPM_MAGENTA_B_MIN = 110
PPM_MAGENTA_G_MAX = 140
PPM_MAGENTA_DOMINANCE = 50         # R-G y B-G minimos para rosa/magenta
PPM_MAGENTA_MIN_PCT = 20.0         # >= 20% pixeles rosa/magenta => revisar
MEDIDO_CUELGUE_SALIDA = "MEDIDO_CUELGUE_SALIDA"
PPM_CAPTURE_SECONDS = (20, 40, 55) # instantes esperados de captura PPM P6
PPM_SLOT_ALIASES = {20: 20, 30: 20, 40: 40, 60: 40, 55: 55, 90: 55}
BATCH_GUARD_KEYS = ("draw_pipe", "fixed_cores", "shader_cache_key")
BATCH_OPTIONAL_GUARD_KEYS = ("duration_s", "overlap_diagnostic")
BATCH_INFO_ONLY_KEYS = ("base_commit", "variant_name", "variant_options")

REMOTE_TANDA_DIR = "/switch/tanda"
REMOTE_LISTA = f"{REMOTE_TANDA_DIR}/lista.txt"
REMOTE_ESTADO = f"{REMOTE_TANDA_DIR}/estado.txt"
REMOTE_RESUMEN = f"{REMOTE_TANDA_DIR}/resumen.txt"
REMOTE_GO_FLAG = f"{REMOTE_TANDA_DIR}/go.flag"
REMOTE_AUTO_FLAG = f"{REMOTE_TANDA_DIR}/auto.flag"
REMOTE_OLD_DIR = "/switch/old"
LAUNCHER_NRO_SPECS: tuple[tuple[str, int, tuple[str, ...]], ...] = (
    ("/hbmenu.nro", 239813, ("NO-BORRAR/banco/hbmenu_stub.nro",)),
    (
        "/switch/tanda_launcher.nro",
        370885,
        (
            "tools/tanda_launcher/tanda_launcher.nro",
            "NO-BORRAR/banco/TANDA-LAUNCHER.nro",
        ),
    ),
    ("/switch/hbmenu_real.nro", 11852414, ("NO-BORRAR/banco/hbmenu_real.nro.bak",)),
)
REMOTE_MANUAL_FLAG = f"{REMOTE_TANDA_DIR}/manual.flag"
MANUAL_FLAG_MAX_AGE_S = 300.0
REMOTE_WALK_FLAG = "/switch/me1-walk.enable"
REMOTE_EDEN_PAN_FLAG = "/switch/me1-eden-pan.enable"
REMOTE_SHADER_CACHE_ROOT = "/me1/t8-cache"
FATAL_HANG_GRACE_S = 15.0
EARLY_HANG_GRACE_S = 20.0          # margen corto tras WATCHDOG_DUMP/crash_report
HEARTBEAT_STOP_GRACE_S = 35.0      # margen ampliado tras event=heartbeat_stop
LAUNCH_ACK_TIMEOUT_S = 75.0        # espera maxima por LAUNCH en resumen.txt tras subir go.flag
FAST_LAUNCH_ACK_TIMEOUT_S = 10.0   # espera corta por LAUNCH cuando app=1 ro=1 sin recover previo
ESTADO_EMPTY_TIMEOUT_S = 10.0      # si estado.txt sigue vacio 10s tras go.flag, kill-app + recover-launcher
DEFAULT_MAX_RECOVER_PER_NRO = 2    # limite fijo de reintentos de recuperacion por NRO
DEFAULT_MAX_RECOVER_TOTAL = 6      # limite fijo de reintentos totales en una espera
DEFAULT_MAX_RECOVER_TIME_S = 180.0 # limite fijo acumulado en recuperaciones (s)
ACTIVE_RUN_PROBE_FILES = (
    "watchdog-threads.log",
    "terminal.log",
    "emergency.log",
    "t8-fatal.log",
    "crash_report.log",
    "crash-report.log",
    "crash_report.txt",
)
REMOTE_RUNS_ROOT = "/me1/runs"
REMOTE_RUNS_OLD_ROOT = "/me1/runs-old"
REMOTE_SAVEDATA_ROOT = "/me1/savedata"  # sdmc:/me1/savedata en runtime/switch/savedata/lift_savedata.c
USER_SAVE_SLOTS: tuple[str, ...] = ("268435457/M1.John00@03",)

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_SAVEDATA_NORMANDY_DIR = REPO_ROOT / "NO-BORRAR" / "banco" / "savedata-normandy-20261215"
DEFAULT_SAVEDATA_EDEN_DIR = REPO_ROOT / "NO-BORRAR" / "banco" / "savedata-eden-prime-20261214"
SW2_FTP_PATH = REPO_ROOT / "tools" / "sw2_ftp"
ANALYZE_RUN_PATH = REPO_ROOT / "tools" / "analyze_run.py"

_SYS_PATH_INSERTED = False
if str(REPO_ROOT / "tools") not in sys.path:
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    _SYS_PATH_INSERTED = True

import analyze_run  # noqa: E402

_SW2_FTP_MOD = None


def load_sw2_ftp():
    """Carga tools/sw2_ftp como modulo Python (sin requerir extension .py)."""
    global _SW2_FTP_MOD
    if _SW2_FTP_MOD is None:
        loader = importlib.machinery.SourceFileLoader("sw2_ftp", str(SW2_FTP_PATH))
        spec = importlib.util.spec_from_loader("sw2_ftp", loader)
        if spec is None:
            raise RuntimeError(f"No se pudo cargar {SW2_FTP_PATH}")
        mod = importlib.util.module_from_spec(spec)
        loader.exec_module(mod)
        _SW2_FTP_MOD = mod
    return _SW2_FTP_MOD


def run_sw2_ftp(cli_args: list[str], host: str, port: int, timeout: float) -> subprocess.CompletedProcess:
    """Ejecuta tools/sw2_ftp por subproceso preservando verificacion y recibos."""
    cmd = [
        sys.executable,
        str(SW2_FTP_PATH),
        "--host", host,
        "--port", str(port),
        "--timeout", str(timeout),
        *cli_args,
    ]
    proc = subprocess.run(cmd, text=True, capture_output=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        raise RuntimeError(f"sw2_ftp {' '.join(cli_args[:2])} fallo (rc={proc.returncode}): {detail}")
    return proc


_ACTIVE_TANDA_LOG_PATH: Path | None = None


class _TimestampedTee:
    """Duplica stdout/stderr a tanda.log anteponiendo marca de hora por linea."""

    def __init__(self, stream, log_file) -> None:
        self._stream = stream
        self._log_file = log_file
        self._buf = ""

    def write(self, data: str) -> int:
        written = self._stream.write(data)
        self._buf += data
        while "\n" in self._buf:
            line, self._buf = self._buf.split("\n", 1)
            ts = time.strftime("%Y-%m-%d %H:%M:%S")
            self._log_file.write(f"[{ts}] {line}\n")
        self._log_file.flush()
        return written

    def flush(self) -> None:
        self._stream.flush()
        if self._buf:
            ts = time.strftime("%Y-%m-%d %H:%M:%S")
            self._log_file.write(f"[{ts}] {self._buf}\n")
            self._buf = ""
        self._log_file.flush()

    def isatty(self) -> bool:
        return bool(getattr(self._stream, "isatty", lambda: False)())

    def __getattr__(self, name: str):
        return getattr(self._stream, name)


@contextlib.contextmanager
def tanda_log_context(log_path: Path):
    """Redirige stdout y stderr a log_path con marca de hora sin alterar la consola."""
    global _ACTIVE_TANDA_LOG_PATH
    resolved = log_path.resolve()
    if _ACTIVE_TANDA_LOG_PATH == resolved:
        yield resolved
        return
    resolved.parent.mkdir(parents=True, exist_ok=True)
    prev_active = _ACTIVE_TANDA_LOG_PATH
    orig_stdout = sys.stdout
    orig_stderr = sys.stderr
    log_file = resolved.open("a", encoding="utf-8", errors="replace")
    tee_out = _TimestampedTee(orig_stdout, log_file)
    tee_err = _TimestampedTee(orig_stderr, log_file)
    _ACTIVE_TANDA_LOG_PATH = resolved
    sys.stdout = tee_out
    sys.stderr = tee_err
    try:
        yield resolved
    finally:
        try:
            tee_out.flush()
            tee_err.flush()
        finally:
            sys.stdout = orig_stdout
            sys.stderr = orig_stderr
            _ACTIVE_TANDA_LOG_PATH = prev_active
            log_file.close()


def is_pid_alive(pid: int) -> bool:
    """Comprueba si un PID sigue vivo en el sistema operativo."""
    if not isinstance(pid, int) or pid <= 0:
        return False
    if os.name == "nt":
        PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
        STILL_ACTIVE = 259
        kernel32 = ctypes.windll.kernel32
        handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
        if not handle:
            return False
        try:
            exit_code = ctypes.c_ulong()
            if not kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
                return False
            return exit_code.value == STILL_ACTIVE
        finally:
            kernel32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False
    return True


GLOBAL_TANDA_LOCK_PATH = REPO_ROOT / ".relevo" / "tanda.lock"


def _tanda_lock_path(out_root: Path) -> Path:
    return out_root / "tanda.pid"


def _write_lock_atomic(lock_path: Path, payload: dict) -> None:
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = lock_path.with_name(f".{lock_path.name}.{os.getpid()}.tmp")
    tmp_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    os.replace(tmp_path, lock_path)


def acquire_global_tanda_lock(
    tanda_name: str,
    pid: int | None = None,
    lock_path: Path = GLOBAL_TANDA_LOCK_PATH,
) -> Path:
    """Adquiere el candado global en .relevo/tanda.lock; aborta si hay otro proceso vivo."""
    my_pid = int(pid if pid is not None else os.getpid())
    existing = _read_lock_info(lock_path)
    if existing is not None:
        existing_pid = existing.get("pid")
        if isinstance(existing_pid, int) and existing_pid != my_pid and is_pid_alive(existing_pid):
            existing_tanda = existing.get("tanda", "desconocida")
            existing_time = existing.get("started_at", "desconocida")
            raise RuntimeError(
                f"Candado global activo: ya hay otra tanda en ejecucion "
                f"(tanda={existing_tanda}, pid={existing_pid}, hora={existing_time}, lock={lock_path})"
            )
    payload = {
        "pid": my_pid,
        "tanda": tanda_name,
        "started_at": time.strftime("%Y-%m-%d %H:%M:%S"),
    }
    _write_lock_atomic(lock_path, payload)
    return lock_path


def release_global_tanda_lock(
    pid: int | None = None,
    lock_path: Path = GLOBAL_TANDA_LOCK_PATH,
) -> None:
    """Libera el candado global si pertenece al PID indicado (o actual)."""
    my_pid = int(pid if pid is not None else os.getpid())
    existing = _read_lock_info(lock_path)
    if existing is not None and existing.get("pid") not in (None, my_pid):
        return
    try:
        lock_path.unlink(missing_ok=True)
    except OSError:
        pass


def _read_lock_info(lock_path: Path) -> dict | None:
    if not lock_path.is_file():
        return None
    try:
        data = json.loads(lock_path.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def acquire_tanda_lock(
    out_root: Path,
    tanda_name: str,
    out_dir: Path,
    pid: int | None = None,
) -> Path:
    """Adquiere el bloqueo global de tanda por PID; falla si hay otra tanda viva."""
    out_root.mkdir(parents=True, exist_ok=True)
    lock_path = _tanda_lock_path(out_root)
    my_pid = int(pid if pid is not None else os.getpid())
    existing = _read_lock_info(lock_path)
    if existing is not None:
        existing_pid = existing.get("pid")
        if isinstance(existing_pid, int) and existing_pid != my_pid and is_pid_alive(existing_pid):
            existing_tanda = existing.get("tanda", "desconocida")
            raise RuntimeError(
                f"Bloqueo activo: ya hay otra tanda viva (tanda={existing_tanda}, pid={existing_pid}, lock={lock_path})"
            )
    payload = {
        "pid": my_pid,
        "tanda": tanda_name,
        "out_dir": str(out_dir),
        "started_at": time.strftime("%Y-%m-%d %H:%M:%S"),
    }
    lock_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return lock_path


def release_tanda_lock(out_root: Path, pid: int | None = None) -> None:
    """Libera el bloqueo global si pertenece al PID indicado (o actual)."""
    lock_path = _tanda_lock_path(out_root)
    my_pid = int(pid if pid is not None else os.getpid())
    existing = _read_lock_info(lock_path)
    if existing is not None and existing.get("pid") not in (None, my_pid):
        return
    try:
        lock_path.unlink(missing_ok=True)
    except OSError:
        pass


def write_tanda_state(
    out_dir: Path,
    *,
    tanda_name: str,
    pid: int,
    status: str,
    current_pass: int = 0,
    total_passes: int = 0,
    current_nro: str | None = None,
    returncode: int | None = None,
    last_pass_end_pid: int | None = None,
) -> Path:
    """Escribe el estado de progreso de la tanda en out_dir/tanda-estado.json."""
    out_dir.mkdir(parents=True, exist_ok=True)
    state_path = out_dir / "tanda-estado.json"
    payload = {
        "tanda": tanda_name,
        "pid": pid,
        "status": status,
        "current_pass": current_pass,
        "total_passes": total_passes,
        "current_nro": current_nro,
        "returncode": returncode,
        "updated_at": time.strftime("%Y-%m-%d %H:%M:%S"),
    }
    if last_pass_end_pid is not None:
        payload["last_pass_end_pid"] = last_pass_end_pid
    state_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return state_path


def read_tanda_state(out_root: Path, tanda_name: str | None = None) -> dict:
    """Consulta el estado de una tanda (pasada N de M o terminada con su resultado)."""
    lock_info = _read_lock_info(_tanda_lock_path(out_root))
    target_tanda = tanda_name
    if not target_tanda and lock_info:
        target_tanda = lock_info.get("tanda")
    if not target_tanda and out_root.is_dir():
        candidates = sorted(
            (p.parent for p in out_root.glob("*/tanda-estado.json")),
            key=lambda d: (d / "tanda-estado.json").stat().st_mtime,
            reverse=True,
        )
        if candidates:
            target_tanda = candidates[0].name
    if not target_tanda:
        raise FileNotFoundError(f"No hay tanda indicada ni estado previo en {out_root}")

    out_dir = out_root / target_tanda
    state_path = out_dir / "tanda-estado.json"
    state: dict = {}
    if state_path.is_file():
        try:
            loaded = json.loads(state_path.read_text(encoding="utf-8"))
            if isinstance(loaded, dict):
                state = loaded
        except (OSError, ValueError):
            state = {}

    pid = state.get("pid")
    if not isinstance(pid, int) and lock_info and lock_info.get("tanda") == target_tanda:
        pid = lock_info.get("pid")
    alive = isinstance(pid, int) and is_pid_alive(pid)

    res_path = out_dir / "resultado.txt"
    verdict_path = out_dir / "veredicto.txt"
    result_text = ""
    if res_path.is_file():
        result_text = res_path.read_text(encoding="utf-8", errors="replace").strip()
    elif verdict_path.is_file():
        result_text = verdict_path.read_text(encoding="utf-8", errors="replace").strip()

    cur_p = int(state.get("current_pass") or 0)
    tot_p = int(state.get("total_passes") or 0)
    cur_nro = state.get("current_nro") or ""
    status = state.get("status") or ("running" if alive else ("completed" if result_text else "unknown"))
    rc = state.get("returncode")

    if status in ("completed", "failed") or (not alive and result_text):
        rc_lbl = f"rc={rc}" if rc is not None else "rc=n/a"
        header = f"TERMINADA: tanda={target_tanda} ({rc_lbl})"
        text = f"{header}\n{result_text}\n" if result_text else f"{header}\n"
        resolved_status = "finished"
    elif alive:
        pass_lbl = f"pasada {cur_p} de {tot_p}" if tot_p > 0 else "preparando"
        nro_lbl = f" ({cur_nro})" if cur_nro else ""
        text = f"EN CURSO: tanda={target_tanda} pid={pid} {pass_lbl}{nro_lbl}\n"
        resolved_status = "running"
    else:
        pass_lbl = f"pasada {cur_p} de {tot_p}" if tot_p > 0 else "sin pasadas"
        text = f"INTERRUMPIDA: tanda={target_tanda} pid={pid} (proceso no vivo) en {pass_lbl}\n"
        resolved_status = "interrupted"

    return {
        "tanda": target_tanda,
        "status": resolved_status,
        "pid": pid,
        "alive": alive,
        "current_pass": cur_p,
        "total_passes": tot_p,
        "returncode": rc,
        "result_text": result_text,
        "text": text,
    }


def _create_detached_process_cim(cmd_line: str, cwd: Path) -> int:
    """Lanza un proceso independiente via Win32_Process.Create por CIM y devuelve su PID."""
    env = dict(os.environ)
    env["TANDA_CIM_CMD"] = cmd_line
    env["TANDA_CIM_CWD"] = str(cwd)
    ps_script = (
        "$r = Invoke-CimMethod -ClassName Win32_Process -MethodName Create "
        "-Arguments @{ CommandLine = $env:TANDA_CIM_CMD; CurrentDirectory = $env:TANDA_CIM_CWD }; "
        "if ($r.ReturnValue -ne 0) { Write-Error \"Win32_Process.Create ReturnValue=$($r.ReturnValue)\"; exit 1 }; "
        "Write-Output $r.ProcessId"
    )
    proc = subprocess.run(
        ["powershell.exe", "-NoProfile", "-Command", ps_script],
        env=env,
        text=True,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        raise RuntimeError(f"Win32_Process.Create fallo (rc={proc.returncode}): {detail}")
    lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip().isdigit()]
    if not lines:
        raise RuntimeError(f"Win32_Process.Create no devolvio ProcessId: {proc.stdout!r}")
    return int(lines[-1])


def launch_tanda_detached(
    worker_argv: list[str],
    *,
    out_root: Path,
    out_dir: Path,
    tanda_name: str,
    total_passes: int = 0,
) -> int:
    """Verifica bloqueo por PID y lanza tanda.py --worker como proceso independiente."""
    lock_path = _tanda_lock_path(out_root)
    existing = _read_lock_info(lock_path)
    if existing is not None:
        existing_pid = existing.get("pid")
        if isinstance(existing_pid, int) and is_pid_alive(existing_pid):
            existing_tanda = existing.get("tanda", "desconocida")
            raise RuntimeError(
                f"Bloqueo activo: ya hay otra tanda viva (tanda={existing_tanda}, pid={existing_pid}, lock={lock_path})"
            )
    cmd_line = subprocess.list2cmdline(
        [sys.executable, str(Path(__file__).resolve()), "--worker", *worker_argv]
    )
    if os.name == "nt":
        pid = _create_detached_process_cim(cmd_line, REPO_ROOT)
    else:
        proc = subprocess.Popen(
            [sys.executable, str(Path(__file__).resolve()), "--worker", *worker_argv],
            cwd=str(REPO_ROOT),
            start_new_session=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        pid = proc.pid
    acquire_tanda_lock(out_root, tanda_name, out_dir, pid=pid)
    write_tanda_state(
        out_dir,
        tanda_name=tanda_name,
        pid=pid,
        status="starting",
        current_pass=0,
        total_passes=total_passes,
    )
    return pid


@dataclass
class NroSpec:
    local_path: Path
    remote_name: str
    remote_path: str
    build_id: str
    sha256: str
    size: int
    is_control: bool
    batch_meta: dict | None = None


@dataclass
class RunMetrics:
    run_dir: Path
    arranca: bool
    reason: str
    ms_pub: float | None = None
    fps: float | None = None
    low1_ms: float | None = None
    frames: int | None = None
    ppms: dict[int, Path] = field(default_factory=dict)
    window: dict = field(default_factory=dict)


@dataclass
class NroVerdict:
    name: str
    build_id: str
    is_control: bool
    estado: str
    arranca: str
    ms_pub: float | None
    fps: float | None
    delta_ms: float | None
    delta_pct: float | None
    low1_ms: float | None
    imagen: str
    needs_review: bool
    capturas: str = "SIN_CAPTURAS"
    cold_cache: str | None = None


def read_nro_build_id(nro_path: Path) -> str:
    """Lee los 16 bytes de build_id en NRO+0x40 en hex minuscula."""
    data_len = nro_path.stat().st_size
    if data_len < 0x50:
        raise ValueError(f"NRO invalido (<0x50 bytes): {nro_path}")
    with nro_path.open("rb") as f:
        f.seek(0x40)
        raw = f.read(16)
    if len(raw) != 16:
        raise ValueError(f"No se pudo leer build_id en {nro_path}")
    return raw.hex()


def _coerce_opt_bool(val: object) -> bool | None:
    if isinstance(val, bool):
        return val
    if isinstance(val, str):
        up = val.strip().upper()
        if up in ("ON", "TRUE", "1"):
            return True
        if up in ("OFF", "FALSE", "0"):
            return False
    return None


def _match_variant_entry(variants: object, nro_path: Path, sha256: str) -> tuple[str | None, dict | None]:
    if not isinstance(variants, dict):
        return None, None
    sha_lo = sha256.lower()
    stem_lo = nro_path.stem.lower()
    parent_lo = nro_path.parent.name.lower()
    for vname, entry in variants.items():
        if not isinstance(entry, dict):
            continue
        if sha_lo and str(entry.get("sha256", "")).lower() == sha_lo:
            return str(vname), entry
        nro_field = entry.get("nro")
        if nro_field and Path(str(nro_field)).name == nro_path.name:
            return str(vname), entry
    for vname, entry in variants.items():
        if not isinstance(entry, dict):
            continue
        vn = str(vname).lower()
        if parent_lo == vn or f"-{vn}-" in stem_lo or stem_lo.endswith(f"-{vn}"):
            return str(vname), entry
    return None, None


def find_nro_batch_meta(nro_path: Path, sha256: str = "") -> dict | None:
    """Busca batch.json junto al NRO o su carpeta padre y extrae metadatos normalizados."""
    resolved = nro_path.resolve()
    candidates = [
        resolved.parent / "batch.json",
        resolved.parent.parent / "batch.json",
        resolved.parent.parent.parent / "batch.json",
    ]
    for cand in candidates:
        if not cand.is_file():
            continue
        try:
            raw = json.loads(cand.read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            continue
        if not isinstance(raw, dict):
            continue
        vname, ventry = _match_variant_entry(raw.get("variants"), resolved, sha256)
        vopts: dict = {}
        if isinstance(ventry, dict):
            nested = ventry.get("variant")
            vopts = dict(nested) if isinstance(nested, dict) else dict(ventry)
        draw_pipe = _coerce_opt_bool(raw.get("draw_pipe"))
        if draw_pipe is None and "draw_pipe" in vopts:
            draw_pipe = _coerce_opt_bool(vopts.get("draw_pipe"))
        fixed_cores = _coerce_opt_bool(raw.get("fixed_cores"))
        if fixed_cores is None and "fixed_cores" in vopts:
            fixed_cores = _coerce_opt_bool(vopts.get("fixed_cores"))
        overlap_diag = _coerce_opt_bool(raw.get("overlap_diagnostic"))
        if overlap_diag is None and "overlap_diagnostic" in vopts:
            overlap_diag = _coerce_opt_bool(vopts.get("overlap_diagnostic"))
        duration_s = raw.get("duration_s")
        if duration_s is None and "duration_s" in vopts:
            duration_s = vopts.get("duration_s")
        return {
            "batch_json": str(cand),
            "draw_pipe": draw_pipe,
            "fixed_cores": fixed_cores,
            "shader_cache_key": raw.get("shader_cache_key"),
            "base_commit": raw.get("base_commit"),
            "source_commit": raw.get("source_commit"),
            "overlap_diagnostic": overlap_diag,
            "duration_s": duration_s,
            "variant_name": vname or vopts.get("name"),
            "variant_options": {
                k: v
                for k, v in vopts.items()
                if k in ("present_trace", "early_flip", "overlap_diagnostic", "draw_pipe", "fixed_cores", "shader_import", "async_present")
            },
        }
    return None


def validate_batch_compatibility(
    specs: list[NroSpec],
    comparar_controles: bool = False,
) -> dict[str, dict] | None:
    """Guardia pre-lanzamiento: aborta si difieren flags de entorno/shader_cache_key; base_commit y variante solo avisan."""
    metas: list[tuple[NroSpec, dict | None]] = []
    for spec in specs:
        if spec.batch_meta is None:
            spec.batch_meta = find_nro_batch_meta(spec.local_path, spec.sha256)
        metas.append((spec, spec.batch_meta))

    with_meta = [(s, m) for s, m in metas if m is not None]
    if not with_meta:
        return None

    missing_meta = [s.remote_name for s, m in metas if m is None]
    if missing_meta:
        raise ValueError(
            "Guardia pre-lanzamiento abortada: falta batch.json en "
            + ", ".join(missing_meta)
        )

    errors: list[str] = []
    for key in BATCH_GUARD_KEYS:
        missing_vals = [s.remote_name for s, m in with_meta if m.get(key) is None or m.get(key) == ""]
        if missing_vals:
            errors.append(f"falta {key} en {', '.join(missing_vals)}")
            continue
        vals = {repr(m[key]) for _, m in with_meta}
        if len(vals) > 1:
            detail = ", ".join(f"{s.remote_name}={m[key]!r}" for s, m in with_meta)
            errors.append(f"{key} difiere ({detail})")

    for key in BATCH_OPTIONAL_GUARD_KEYS:
        if not any(m.get(key) is not None for _, m in with_meta):
            continue
        missing_vals = [s.remote_name for s, m in with_meta if m.get(key) is None or m.get(key) == ""]
        if missing_vals:
            errors.append(f"falta {key} en {', '.join(missing_vals)}")
            continue
        vals = {repr(m[key]) for _, m in with_meta}
        if len(vals) > 1:
            detail = ", ".join(f"{s.remote_name}={m[key]!r}" for s, m in with_meta)
            errors.append(f"{key} difiere ({detail})")

    if errors:
        raise ValueError("Guardia pre-lanzamiento abortada: " + "; ".join(errors))

    for key in BATCH_INFO_ONLY_KEYS:
        vals = {repr(m.get(key)) for _, m in with_meta}
        if len(vals) > 1:
            detail = ", ".join(f"{s.remote_name}={m.get(key)!r}" for s, m in with_meta)
            print(f"AVISO guardia pre-lanzamiento: {key} difiere ({detail})")

    return {s.build_id: m for s, m in with_meta}


def inspect_nros(paths: list[Path], modo: str) -> list[NroSpec]:
    """Valida rutas locales y construye la lista efectiva (humo => control x1)."""
    if not paths:
        raise ValueError("Se requiere al menos un NRO (control primero)")
    selected = paths[:1] if modo == "humo" else paths
    sw2 = load_sw2_ftp()
    specs: list[NroSpec] = []
    for idx, p in enumerate(selected):
        if not p.is_file():
            raise FileNotFoundError(f"NRO no encontrado: {p}")
        sha = sw2.sha256_file(p)
        specs.append(
            NroSpec(
                local_path=p.resolve(),
                remote_name=p.name,
                remote_path=f"/switch/{p.name}",
                build_id=read_nro_build_id(p),
                sha256=sha,
                size=p.stat().st_size,
                is_control=(idx == 0),
                batch_meta=find_nro_batch_meta(p, sha),
            )
        )
    return specs


def parse_orden_letters(orden_tokens: list[str] | None) -> list[str] | None:
    """Normaliza y valida --orden (solo letras P y C)."""
    if orden_tokens is None:
        return None
    letters: list[str] = []
    for tok in orden_tokens:
        part = tok.strip().upper()
        if not part:
            continue
        if part not in ("P", "C"):
            raise ValueError(f"Letra invalida en --orden: {tok!r}; solo se permiten 'P' y 'C'")
        letters.append(part)
    if not letters:
        raise ValueError("--orden no puede estar vacio; usa letras P y/o C (ej. --orden P C C P)")
    return letters


def resolve_orden_specs(
    p_path: Path | None,
    c_path: Path | None,
    orden_letters: list[str],
) -> list[NroSpec]:
    """Valida que --orden corresponda exactamente a --p/--c y construye NroSpecs."""
    has_p = "P" in orden_letters
    has_c = "C" in orden_letters
    if has_p and p_path is None:
        raise ValueError("--orden incluye 'P' pero falta --p")
    if has_c and c_path is None:
        raise ValueError("--orden incluye 'C' pero falta --c")
    if not has_p and p_path is not None:
        raise ValueError("Se indico --p pero --orden no incluye 'P'")
    if not has_c and c_path is not None:
        raise ValueError("Se indico --c pero --orden no incluye 'C'")

    ordered_paths: list[Path] = []
    if c_path is not None:
        ordered_paths.append(c_path)
    if p_path is not None:
        ordered_paths.append(p_path)
    return inspect_nros(ordered_paths, modo="tanda")


def validate_tanda_lista(
    lines: list[str],
    control_remote: str,
    modo: str,
    max_nros: int | None = DEFAULT_MAX_TANDA_NROS,
    sin_control_cierre: bool = False,
    allow_custom_order: bool = False,
) -> None:
    """Valida limite de NROs por defecto (<=6) y control al inicio y final (#944)."""
    if not lines:
        raise ValueError("lista.txt no puede estar vacia")
    if max_nros is not None and max_nros > 0 and len(lines) > max_nros:
        raise ValueError(
            f"La tanda tiene {len(lines)} NROs, supera el limite por defecto de {max_nros} (#944); "
            "reduce candidatos/reps o usa --max-nros"
        )
    if modo == "tanda" and not allow_custom_order:
        if lines[0] != control_remote or (not sin_control_cierre and lines[-1] != control_remote):
            raise ValueError("En --modo tanda el control debe ir al inicio y al final de lista.txt (#944)")


def build_lista_lines(
    specs: list[NroSpec],
    modo: str,
    reps: int,
    max_nros: int | None = DEFAULT_MAX_TANDA_NROS,
    comparar_controles: bool = False,
    sin_control_cierre: bool = False,
    orden: list[str] | None = None,
) -> list[str]:
    """Genera las rutas /switch/<nro> para lista.txt con control al inicio y final o --orden."""
    ctrl = specs[0].remote_path
    orden_letters = parse_orden_letters(orden)
    if orden_letters is not None:
        if comparar_controles:
            raise ValueError("--orden es incompatible con --comparar-controles")
        if modo != "tanda":
            raise ValueError("--orden requiere --modo tanda")
        has_c = "C" in orden_letters
        has_p = "P" in orden_letters
        if has_c and has_p:
            if len(specs) != 2:
                raise ValueError("--orden con C y P requiere exactamente 2 NROs (--c y --p)")
            mapping = {"C": specs[0].remote_path, "P": specs[1].remote_path}
        elif has_c:
            if len(specs) != 1:
                raise ValueError("--orden solo con C requiere 1 NRO (--c)")
            mapping = {"C": specs[0].remote_path}
        else:
            if len(specs) != 1:
                raise ValueError("--orden solo con P requiere 1 NRO (--p)")
            mapping = {"P": specs[0].remote_path}
        lines = [mapping[ch] for ch in orden_letters]
        validate_tanda_lista(
            lines,
            ctrl,
            modo,
            max_nros=max_nros,
            sin_control_cierre=True,
            allow_custom_order=True,
        )
        return lines
    if comparar_controles:
        if modo != "tanda":
            raise ValueError("--comparar-controles requiere --modo tanda")
        if len(specs) != 2:
            raise ValueError("--comparar-controles requiere exactamente 2 NROs (ctrl_a y ctrl_b)")
        ctrl_b = specs[1].remote_path
        lines = [ctrl, ctrl_b, ctrl_b, ctrl]
    elif modo == "humo":
        lines = [ctrl]
    else:
        if reps < 1:
            raise ValueError("--reps debe ser >= 1")
        cands = [s.remote_path for s in specs[1:]]
        if cands:
            lines = [ctrl] + [cand for cand in cands for _ in range(reps)]
            if not sin_control_cierre:
                lines.append(ctrl)
        else:
            lines = [ctrl] * reps
    validate_tanda_lista(lines, ctrl, modo, max_nros=max_nros, sin_control_cierre=sin_control_cierre)
    return lines


def remote_matches_nro(ftp: ftplib.FTP, spec: NroSpec) -> bool:
    """Comprueba tamano y SHA256 en /switch/ reutilizando sw2_ftp."""
    sw2 = load_sw2_ftp()
    try:
        sw2.verify_remote_sha256(ftp, spec.remote_path, spec.size, spec.sha256)
        return True
    except (OSError, EOFError, ftplib.Error, ValueError):
        return False


def list_remote_sessions(ftp: ftplib.FTP, build_id: str) -> list[str]:
    """Lista subdirectorios de sesion existentes bajo /me1/runs/<build_id>/."""
    sw2 = load_sw2_ftp()
    remote_build = f"{REMOTE_RUNS_ROOT}/{build_id}"
    try:
        entries = sw2.directory_entries(ftp, remote_build)
    except (ftplib.error_perm, OSError, EOFError, AttributeError):
        return []
    return sorted(e["name"] for e in entries if e.get("directory"))


def _list_remote_files_sizes(ftp: ftplib.FTP, remote_dir: str) -> dict[str, int | None]:
    """Lista recursivamente {ruta_remota: size} de todos los ficheros bajo remote_dir."""
    sw2 = load_sw2_ftp()
    result: dict[str, int | None] = {}
    try:
        entries = sw2.directory_entries(ftp, remote_dir)
    except ftplib.error_perm as exc:
        if str(exc).startswith("550 "):
            return result
        raise
    for entry in entries:
        child = posixpath.join(remote_dir, entry["name"])
        if entry.get("directory"):
            result.update(_list_remote_files_sizes(ftp, child))
        else:
            result[child] = entry["bytes"]
    return result


def _resolve_base_dir() -> Path:
    """Resuelve NO-BORRAR/banco/ en REPO_ROOT o en el repo principal cuando corre desde un worktree."""
    local_base = REPO_ROOT / "NO-BORRAR" / "banco"
    if local_base.is_dir():
        return local_base
    if REPO_ROOT.parent.name == "worktrees" and REPO_ROOT.parent.parent.name == ".relevo":
        main_base = REPO_ROOT.parent.parent.parent / "NO-BORRAR" / "banco"
        if main_base.is_dir():
            return main_base
    try:
        res = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "--git-common-dir"],
            capture_output=True,
            text=True,
            check=False,
        )
        if res.returncode == 0 and res.stdout.strip():
            common = Path(res.stdout.strip())
            if not common.is_absolute():
                common = (REPO_ROOT / common).resolve()
            git_base = common.parent / "NO-BORRAR" / "banco"
            if git_base.is_dir():
                return git_base
    except OSError:
        pass
    return local_base


def _resolve_scene_savedata_dir(
    savedata_dir: Path | None,
    eden_pan: bool,
    savedata_ref_dir: Path | None = None,
) -> Path:
    """Devuelve el directorio fijo de savedata segun escena o override explicito."""
    if savedata_dir is not None:
        return Path(savedata_dir).resolve()
    if eden_pan:
        return _resolve_base_dir() / DEFAULT_SAVEDATA_EDEN_DIR.name
    if savedata_ref_dir is not None:
        return Path(savedata_ref_dir).resolve()
    return _resolve_base_dir() / DEFAULT_SAVEDATA_NORMANDY_DIR.name


def _sha256_file(path: Path) -> str:
    """Calcula el SHA-256 hexadecimal de un fichero local."""
    h = hashlib.sha256()
    with path.open("rb") as fh:
        while chunk := fh.read(65536):
            h.update(chunk)
    return h.hexdigest()


def _local_savedata_manifest(ref_dir: Path) -> dict[str, tuple[Path, int, str]]:
    """Mapa rel_posix -> (local_path, size, sha256) excluyendo manifest.sha256.json."""
    if not ref_dir.is_dir():
        raise FileNotFoundError(f"Directorio de savedata no encontrado: {ref_dir}")
    entries: dict[str, tuple[Path, int, str]] = {}
    for local_f in sorted(p for p in ref_dir.rglob("*") if p.is_file() and p.name != "manifest.sha256.json"):
        rel_posix = local_f.relative_to(ref_dir).as_posix()
        entries[rel_posix] = (local_f, local_f.stat().st_size, _sha256_file(local_f))
    if not entries:
        raise ValueError(f"Directorio de savedata sin ficheros: {ref_dir}")
    return entries


def _stash_remote_savedata(
    ftp: ftplib.FTP,
    remote_root: str = REMOTE_SAVEDATA_ROOT,
) -> str | None:
    """Aparta remote_root mediante renombrado FTP (sin borrar) si existe en consola."""
    sw2 = load_sw2_ftp()
    root_clean = remote_root.rstrip("/") or "/"
    try:
        sw2.directory_entries(ftp, root_clean)
    except (ftplib.error_perm, OSError, EOFError):
        return None
    base_stash = f"{root_clean}-old-{int(time.time())}"
    stash_path = base_stash
    suffix = 1
    while True:
        try:
            sw2.directory_entries(ftp, stash_path)
            stash_path = f"{base_stash}-{suffix}"
            suffix += 1
        except (ftplib.error_perm, OSError, EOFError):
            break
    ftp.rename(root_clean, stash_path)
    return stash_path


def _compare_savedata_ref(
    ftp: ftplib.FTP,
    ref_dir: Path,
    remote_root: str = REMOTE_SAVEDATA_ROOT,
) -> list[str]:
    """Compara conjunto exacto de ficheros, tamano y SHA-256 de ref_dir contra remote_root."""
    local_map = _local_savedata_manifest(ref_dir)
    root_clean = remote_root.rstrip("/") or "/"
    remote_files = _list_remote_files_sizes(ftp, root_clean)
    remote_by_rel = {
        posixpath.relpath(rf, root_clean): (rf, sz)
        for rf, sz in remote_files.items()
    }
    mismatches: list[str] = []
    for rel in sorted(set(local_map) | set(remote_by_rel)):
        if rel not in local_map:
            mismatches.append(f"extra:{rel}")
            continue
        if rel not in remote_by_rel:
            mismatches.append(f"missing:{rel}")
            continue
        local_f, local_size, local_sha = local_map[rel]
        remote_f, remote_size = remote_by_rel[rel]
        if remote_size is None:
            raise RuntimeError(f"No se pudo verificar el tamaño remoto de {remote_f}")
        if remote_size != local_size:
            mismatches.append(f"size:{rel}:{remote_size}!={local_size}")
            continue
        buf = io.BytesIO()
        ftp.retrbinary(f"RETR {remote_f}", buf.write)
        remote_sha = hashlib.sha256(buf.getvalue()).hexdigest()
        if remote_sha != local_sha:
            mismatches.append(f"sha256:{rel}:{remote_sha[:12]}!={local_sha[:12]}")
    return mismatches


def _remote_tree_has_files(ftp: ftplib.FTP, remote_dir: str) -> bool:
    """Comprueba de forma no destructiva si existe algun fichero bajo remote_dir."""
    sw2 = load_sw2_ftp()
    try:
        entries = sw2.directory_entries(ftp, remote_dir)
    except (ftplib.error_perm, OSError, EOFError):
        return False
    for entry in entries:
        if not entry.get("directory"):
            return True
        child = posixpath.join(remote_dir, entry["name"])
        if _remote_tree_has_files(ftp, child):
            return True
    return False


def backup_savedata(
    out_dir: Path,
    host: str,
    port: int,
    timeout: float,
    remote_root: str = REMOTE_SAVEDATA_ROOT,
    backup_dir: Path | None = None,
) -> dict:
    """Hace copia de seguridad de /me1/savedata antes de la tanda sin borrar nada."""
    sw2 = load_sw2_ftp()
    if backup_dir is None:
        backup_dir = out_dir / "savedata-backup"
        if backup_dir.exists() and any(backup_dir.iterdir()):
            backup_dir = out_dir / f"savedata-backup-{int(time.time())}"

    with sw2.ftp_connect(host, port, timeout) as ftp:
        has_files = _remote_tree_has_files(ftp, remote_root)

    if not has_files:
        print(f"Savedata remoto {remote_root} vacio o inexistente; copia omitida sin cambios.")
        return {
            "status": "empty_or_missing",
            "remote": remote_root,
            "backup_dir": str(backup_dir),
            "file_count": 0,
            "total_bytes": 0,
        }

    print(f"Respaldando {remote_root} -> {backup_dir} via sw2_ftp get...")
    run_sw2_ftp(["get", remote_root, str(backup_dir)], host, port, timeout)
    manifest_path = backup_dir / "manifest.sha256.json"
    if not manifest_path.is_file():
        raise RuntimeError(f"Copia de savedata sin manifiesto: {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if not manifest.get("complete"):
        raise RuntimeError(f"Copia de savedata incompleta en {backup_dir}")
    return {
        "status": "ok",
        "remote": remote_root,
        "backup_dir": str(backup_dir),
        "file_count": int(manifest.get("file_count", 0)),
        "total_bytes": int(manifest.get("total_bytes", 0)),
        "manifest": str(manifest_path),
    }


def _collect_savedata_restore_items(backup_dir: Path, remote_root: str) -> list[tuple[Path, str]]:
    """Lista pares (local_path, remote_path) a restaurar desde backup_dir (sin manifest.sha256.json)."""
    root_clean = remote_root.rstrip("/")
    return [
        (local_f, f"{root_clean}/{local_f.relative_to(backup_dir).as_posix()}")
        for local_f in sorted(
            p for p in backup_dir.rglob("*") if p.is_file() and p.name != "manifest.sha256.json"
        )
    ]


def restore_savedata(
    backup_dir: Path,
    host: str,
    port: int,
    timeout: float,
    remote_root: str = REMOTE_SAVEDATA_ROOT,
) -> dict:
    """Restaura /me1/savedata desde ref fija apartando lo previo por renombrado y verificando SHA-256."""
    sw2 = load_sw2_ftp()
    local_map = _local_savedata_manifest(backup_dir)
    root_clean = remote_root.rstrip("/") or "/"
    with sw2.ftp_connect(host, port, timeout) as ftp:
        mismatches = _compare_savedata_ref(ftp, backup_dir, root_clean)
        if not mismatches:
            total_bytes = sum(sz for _, sz, _ in local_map.values())
            print(f"Savedata remoto {root_clean} coincide exactamente con {backup_dir} (conjunto+SHA-256).")
            return {
                "status": "ok",
                "remote": remote_root,
                "backup_dir": str(backup_dir),
                "file_count": len(local_map),
                "total_bytes": total_bytes,
                "stashed_to": None,
            }
        stashed_to = _stash_remote_savedata(ftp, root_clean)
        if stashed_to:
            print(f"Savedata previo apartado por renombrado: {root_clean} -> {stashed_to}")

    items = _collect_savedata_restore_items(backup_dir, root_clean)
    total_bytes = 0
    print(f"Restaurando {root_clean} desde {backup_dir} ({len(items)} ficheros)...")
    for local_f, remote_f in items:
        total_bytes += local_f.stat().st_size
        run_sw2_ftp(["put", str(local_f), remote_f], host, port, timeout)

    with sw2.ftp_connect(host, port, timeout) as ftp:
        post_mismatches = _compare_savedata_ref(ftp, backup_dir, root_clean)
    if post_mismatches:
        raise RuntimeError(
            f"Verificacion de savedata fallida tras restaurar desde {backup_dir}: "
            f"{', '.join(post_mismatches[:5])}"
        )
    return {
        "status": "ok",
        "remote": remote_root,
        "backup_dir": str(backup_dir),
        "file_count": len(items),
        "total_bytes": total_bytes,
        "stashed_to": stashed_to,
    }


def restore_missing_user_save_slots(
    host: str,
    port: int,
    timeout: float,
    *,
    source_dir: Path | None = None,
    slots: tuple[str, ...] = USER_SAVE_SLOTS,
    remote_root: str = REMOTE_SAVEDATA_ROOT,
) -> dict:
    """Añade en remote_root las ranuras de usuario que falten desde source_dir sin sobrescribir las existentes."""
    src_dir = (
        Path(source_dir).resolve()
        if source_dir is not None
        else (_resolve_base_dir() / DEFAULT_SAVEDATA_EDEN_DIR.name)
    )
    if not src_dir.is_dir():
        return {
            "status": "missing_source",
            "remote": remote_root,
            "source_dir": str(src_dir),
            "added": [],
            "skipped_existing": [],
            "file_count": 0,
        }

    root_clean = remote_root.rstrip("/") or "/"
    sw2 = load_sw2_ftp()
    to_upload: list[tuple[str, list[tuple[Path, str]]]] = []
    skipped_existing: list[str] = []

    with sw2.ftp_connect(host, port, timeout) as ftp:
        for slot_rel in slots:
            slot_clean = slot_rel.strip("/")
            remote_slot_dir = f"{root_clean}/{slot_clean}"
            if _remote_tree_has_files(ftp, remote_slot_dir):
                print(f"Ranura de usuario {slot_clean} ya existe en {root_clean}; se conserva sin sobrescribir.")
                skipped_existing.append(slot_clean)
                continue
            local_slot_dir = src_dir / slot_clean
            if not local_slot_dir.is_dir():
                print(f"Aviso: ranura de usuario {slot_clean} no encontrada en {src_dir}.", file=sys.stderr)
                continue
            items = _collect_savedata_restore_items(local_slot_dir, remote_slot_dir)
            if items:
                to_upload.append((slot_clean, items))

    added_slots: list[str] = []
    uploaded_files = 0
    for slot_clean, items in to_upload:
        for local_f, remote_f in items:
            run_sw2_ftp(["put", str(local_f), remote_f], host, port, timeout)
            uploaded_files += 1
        added_slots.append(slot_clean)
        print(f"Ranura de usuario {slot_clean} anadida en {root_clean} ({len(items)} ficheros desde {src_dir.name}).")

    return {
        "status": "ok",
        "remote": remote_root,
        "source_dir": str(src_dir),
        "added": added_slots,
        "skipped_existing": skipped_existing,
        "file_count": uploaded_files,
    }


def _remote_file_exists(ftp, remote_path: str) -> bool:
    """Comprueba por FTP SIZE si existe un fichero remoto."""
    if not hasattr(ftp, "size"):
        return False
    try:
        sz = ftp.size(remote_path)
    except ftplib.error_perm:
        return False
    return isinstance(sz, int)


def _ensure_go_flag_deleted(
    host: str,
    port: int,
    timeout: float,
    *,
    log_if_deleted: bool = False,
    reason: str = "",
) -> bool:
    """Borra /switch/tanda/go.flag y comprueba por FTP que ya no existe."""
    sw2 = load_sw2_ftp()
    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            if not _remote_file_exists(ftp, REMOTE_GO_FLAG):
                return False
            ftp.delete(REMOTE_GO_FLAG)
            if _remote_file_exists(ftp, REMOTE_GO_FLAG):
                raise RuntimeError(
                    f"No se pudo borrar {REMOTE_GO_FLAG}: sigue existiendo tras DELETE"
                )
    except (ftplib.Error, OSError, EOFError) as exc:
        raise RuntimeError(f"No se pudo borrar {REMOTE_GO_FLAG}: {exc}") from exc
    if log_if_deleted:
        suffix = f" ({reason})" if reason else ""
        print(f"{REMOTE_GO_FLAG} borrado{suffix}.", file=sys.stderr)
    return True


def _cleanup_go_flag_best_effort(
    host: str,
    port: int,
    timeout: float,
    *,
    reason: str = "",
) -> bool:
    """Intenta borrar /switch/tanda/go.flag si existe, registrando aviso si falla."""
    try:
        return _ensure_go_flag_deleted(
            host,
            port,
            timeout,
            log_if_deleted=True,
            reason=reason,
        )
    except RuntimeError as exc:
        print(f"Aviso: {exc}", file=sys.stderr)
        return False


def _upload_tanda_run_files(
    tmp_dir: Path,
    lista_lines: list[str],
    tanda_name: str,
    host: str,
    port: int,
    timeout: float,
    send_go_flag: bool,
    go_extra: str = "",
) -> None:
    """Sube lista.txt, estado.txt, resumen.txt y opcionalmente go.flag en una sola conexion FTP."""
    tmp_dir.mkdir(parents=True, exist_ok=True)
    uploads: list[tuple[Path, str]] = []
    if lista_lines:
        lista_local = tmp_dir / "lista.txt"
        estado_local = tmp_dir / "estado.txt"
        resumen_local = tmp_dir / "resumen.txt"
        lista_local.write_text("\n".join(lista_lines) + "\n", encoding="utf-8")
        estado_local.write_text("", encoding="utf-8")
        resumen_local.write_text("", encoding="utf-8")
        uploads.extend(
            (
                (lista_local, REMOTE_LISTA),
                (estado_local, REMOTE_ESTADO),
                (resumen_local, REMOTE_RESUMEN),
            )
        )

    go_local: Path | None = None
    if send_go_flag:
        go_local = tmp_dir / "go.flag"
        suffix = f" {go_extra}" if go_extra else ""
        go_local.write_text(f"tanda={tanda_name}{suffix}\n", encoding="utf-8")

    if not uploads and go_local is None:
        return

    sw2 = load_sw2_ftp()
    with contextlib.ExitStack() as stack:
        ftp = stack.enter_context(sw2.ftp_connect(host, port, timeout))
        for local_f, remote_f in uploads:
            with local_f.open("rb") as fh:
                ftp.storbinary(f"STOR {remote_f}", fh)
        if go_local is not None:
            first_go_try = True

            def _stor_go() -> None:
                nonlocal ftp, first_go_try
                if not first_go_try:
                    try:
                        stack.close()
                    except (ftplib.Error, OSError, EOFError):
                        pass
                    ftp = stack.enter_context(sw2.ftp_connect(host, port, timeout))
                first_go_try = False
                with go_local.open("rb") as fh:
                    ftp.storbinary(f"STOR {REMOTE_GO_FLAG}", fh)

            _retry_ftp_write(_stor_go, label=f"subida {REMOTE_GO_FLAG}")


def _resolve_launcher_ref_path(candidates: tuple[str, ...]) -> Path:
    """Resuelve la copia de referencia en PC buscando en REPO_ROOT y su raiz principal."""
    roots = [REPO_ROOT]
    if len(REPO_ROOT.parents) >= 2 and REPO_ROOT.parents[1] not in roots:
        roots.append(REPO_ROOT.parents[1])
    main_repo = Path(os.environ.get("O2O_ROOT", REPO_ROOT)).resolve()
    if main_repo not in roots:
        roots.append(main_repo)
    searched: list[str] = []
    for root in roots:
        for rel in candidates:
            cand = root / rel
            searched.append(str(cand))
            if cand.is_file():
                return cand
    raise FileNotFoundError(
        f"Copia de referencia del lanzador no encontrada; buscado en: {', '.join(searched)}"
    )


def _unique_old_archive_path(ftp: ftplib.FTP, remote_path: str) -> str:
    """Elige una ruta libre en /switch/old/ sin sobrescribir ficheros existentes."""
    base = posixpath.basename(remote_path)
    stem, suffix = posixpath.splitext(base)
    ts = int(time.time())
    for attempt in range(100):
        tag = f".replaced.{ts}" if attempt == 0 else f".replaced.{ts}_{attempt}"
        cand = f"{REMOTE_OLD_DIR}/{stem}{tag}{suffix}"
        try:
            ftp.size(cand)
        except ftplib.error_perm:
            return cand
    raise RuntimeError(f"No se pudo elegir destino unico en {REMOTE_OLD_DIR} para {remote_path}")


def _find_matching_in_old(
    ftp: ftplib.FTP,
    sw2,
    expected_size: int,
    ref_sha: str,
    preferred_name: str,
) -> str | None:
    """Busca en /switch/old/ un fichero que coincida en tamano y SHA-256."""
    try:
        entries = sw2.list_entries(ftp, REMOTE_OLD_DIR)
    except (ftplib.error_perm, OSError, EOFError):
        return None
    ordered = ([preferred_name] if preferred_name in entries else []) + [
        e for e in entries if e != preferred_name
    ]
    for name in ordered:
        cand = f"{REMOTE_OLD_DIR}/{name}"
        try:
            if sw2.ftp_size(ftp, cand) != expected_size:
                continue
            sw2.verify_remote_sha256(ftp, cand, expected_size, ref_sha)
            return cand
        except (ftplib.error_perm, OSError, EOFError, RuntimeError, ValueError):
            continue
    return None


def _is_ftp_550(exc: BaseException) -> bool:
    """Devuelve True solo si la excepcion es un error FTP 550 (fichero ausente)."""
    return isinstance(exc, ftplib.error_perm) and str(exc).lstrip().startswith("550")


_LAUNCHER_VERIFIED_TARGETS: set[tuple[str, int]] = set()


def _reset_launcher_cache() -> None:
    _LAUNCHER_VERIFIED_TARGETS.clear()


def asegurar_lanzador(
    host: str | None = None,
    port: int | None = None,
    timeout: float | None = None,
    tanda_name: str = "",
    force: bool = False,
) -> dict:
    """Verifica por FTP los 3 NRO del lanzador (tamano+SHA256) y auto.flag, reparando si faltan o difieren."""
    sw2 = load_sw2_ftp()
    host = sw2.DEFAULT_HOST if host is None else host
    port = sw2.DEFAULT_PORT if port is None else port
    timeout = sw2.DEFAULT_TIMEOUT if timeout is None else timeout

    target_key = (host, int(port))
    if not force and target_key in _LAUNCHER_VERIFIED_TARGETS:
        return {"ok": True, "repaired": [], "cached": True}

    resolved_specs: list[tuple[str, int, Path, str]] = []
    for remote_path, expected_size, candidates in LAUNCHER_NRO_SPECS:
        ref_path = _resolve_launcher_ref_path(candidates)
        ref_sha = sw2.sha256_file(ref_path)
        resolved_specs.append((remote_path, expected_size, ref_path, ref_sha))

    repaired: list[str] = []
    need_auto_flag = False

    with contextlib.ExitStack() as stack:
        ftp = stack.enter_context(sw2.ftp_connect(host, port, timeout))

        def _reconnect() -> None:
            nonlocal ftp
            try:
                stack.close()
            except (ftplib.Error, OSError, EOFError):
                pass
            ftp = stack.enter_context(sw2.ftp_connect(host, port, timeout))

        for remote_path, expected_size, ref_path, ref_sha in resolved_specs:
            remote_exists = False
            mismatch_reason = ""
            last_exc: BaseException | None = None
            for attempt in range(4):
                try:
                    sz = sw2.ftp_size(ftp, remote_path)
                    remote_exists = True
                    if sz != expected_size:
                        mismatch_reason = f"tamano {sz}!={expected_size}"
                    else:
                        sw2.verify_remote_sha256(ftp, remote_path, expected_size, ref_sha)
                        mismatch_reason = ""
                    break
                except ValueError:
                    mismatch_reason = "sha256 distinto"
                    break
                except ftplib.error_perm as exc:
                    if _is_ftp_550(exc):
                        remote_exists = False
                        mismatch_reason = "faltaba"
                        break
                    last_exc = exc
                except (OSError, EOFError, RuntimeError, ftplib.Error) as exc:
                    last_exc = exc
                if attempt >= 3:
                    raise RuntimeError(
                        f"LANZADOR_NO_COMPROBADO: error leyendo {remote_path} tras 3 reintentos: {last_exc}"
                    )
                _reconnect()

            if not mismatch_reason:
                continue

            archived_path = None
            old_match = _find_matching_in_old(
                ftp, sw2, expected_size, ref_sha, posixpath.basename(remote_path)
            )
            parent_dir = posixpath.dirname(remote_path)
            if parent_dir and parent_dir != "/":
                plugin_ctl._ensure_remote_dir(ftp, parent_dir)

            if old_match is not None:
                if remote_exists:
                    plugin_ctl._ensure_remote_dir(ftp, REMOTE_OLD_DIR)
                    archived_path = _unique_old_archive_path(ftp, remote_path)
                    ftp.rename(remote_path, archived_path)
                ftp.rename(old_match, remote_path)
                action = f"restaurado desde {old_match}"
            else:
                partial_path = f"{remote_path}.partial"
                with ref_path.open("rb") as fh:
                    ftp.storbinary(f"STOR {partial_path}", fh)
                if sw2.ftp_size(ftp, partial_path) != expected_size:
                    raise RuntimeError(f"Tamano inesperado tras subir {partial_path}")
                sw2.verify_remote_sha256(ftp, partial_path, expected_size, ref_sha)
                if remote_exists:
                    plugin_ctl._ensure_remote_dir(ftp, REMOTE_OLD_DIR)
                    archived_path = _unique_old_archive_path(ftp, remote_path)
                    ftp.rename(remote_path, archived_path)
                ftp.rename(partial_path, remote_path)
                action = f"subido desde {ref_path.name}"

            sw2.verify_remote_sha256(ftp, remote_path, expected_size, ref_sha)
            detail = (
                f"{mismatch_reason}; movido previo a {archived_path}; {action}"
                if archived_path
                else f"{mismatch_reason}; {action}"
            )
            repaired.append(f"{remote_path} ({detail})")

        last_flag_exc: BaseException | None = None
        for attempt in range(4):
            try:
                if sw2.ftp_size(ftp, REMOTE_AUTO_FLAG) <= 0:
                    need_auto_flag = True
                break
            except ftplib.error_perm as exc:
                if _is_ftp_550(exc):
                    need_auto_flag = True
                    break
                last_flag_exc = exc
            except (OSError, EOFError, RuntimeError, ftplib.Error) as exc:
                last_flag_exc = exc
            if attempt >= 3:
                raise RuntimeError(
                    f"LANZADOR_NO_COMPROBADO: error leyendo {REMOTE_AUTO_FLAG} tras 3 reintentos: {last_flag_exc}"
                )
            _reconnect()

    if need_auto_flag:
        _set_auto_flag(
            True,
            tanda_name=tanda_name or "auto",
            host=host,
            port=port,
            timeout=timeout,
        )
        with sw2.ftp_connect(host, port, timeout) as ftp:
            if sw2.ftp_size(ftp, REMOTE_AUTO_FLAG) <= 0:
                raise RuntimeError(f"Verificacion fallida tras crear {REMOTE_AUTO_FLAG}")
        repaired.append(f"{REMOTE_AUTO_FLAG} (faltaba; creado)")

    if repaired:
        print(f"LANZADOR_REPARADO: {', '.join(repaired)}")

    _LAUNCHER_VERIFIED_TARGETS.add(target_key)
    return {"ok": True, "repaired": repaired}


def _set_auto_flag(
    enabled: bool,
    *,
    tanda_name: str,
    host: str,
    port: int,
    timeout: float,
) -> None:
    """Crea o retira /switch/tanda/auto.flag en la consola para recuperacion autonoma."""
    sw2 = load_sw2_ftp()
    if enabled:
        payload = f"tanda={tanda_name}\n".encode("utf-8")
        with sw2.ftp_connect(host, port, timeout) as ftp:
            plugin_ctl._ensure_remote_dir(ftp, REMOTE_TANDA_DIR)
            ftp.storbinary(f"STOR {REMOTE_AUTO_FLAG}", io.BytesIO(payload))
        print(f"auto.flag creado en {REMOTE_AUTO_FLAG}")
        return

    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            plugin_ctl._delete_if_exists(ftp, REMOTE_AUTO_FLAG)
        print(f"auto.flag retirado de {REMOTE_AUTO_FLAG}")
    except (ftplib.Error, OSError, EOFError) as exc:
        print(f"Aviso: no se pudo retirar {REMOTE_AUTO_FLAG}: {exc}", file=sys.stderr)


def _set_walk_flag(
    enabled: bool,
    *,
    host: str,
    port: int,
    timeout: float,
) -> None:
    """Crea o retira /switch/me1-walk.enable en la consola para activar el paseo en un run."""
    sw2 = load_sw2_ftp()
    if enabled:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            plugin_ctl._ensure_remote_dir(ftp, "/switch")
            ftp.storbinary(f"STOR {REMOTE_WALK_FLAG}", io.BytesIO(b"1\n"))
        print(f"me1-walk.enable creado en {REMOTE_WALK_FLAG}")
        return

    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            plugin_ctl._delete_if_exists(ftp, REMOTE_WALK_FLAG)
        print(f"me1-walk.enable retirado de {REMOTE_WALK_FLAG}")
    except (ftplib.Error, OSError, EOFError) as exc:
        print(f"Aviso: no se pudo retirar {REMOTE_WALK_FLAG}: {exc}", file=sys.stderr)


def _set_eden_pan_flag(
    enabled: bool,
    *,
    host: str,
    port: int,
    timeout: float,
) -> None:
    """Crea o retira /switch/me1-eden-pan.enable en la consola para el guion Eden Prime."""
    sw2 = load_sw2_ftp()
    if enabled:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            plugin_ctl._ensure_remote_dir(ftp, "/switch")
            ftp.storbinary(f"STOR {REMOTE_EDEN_PAN_FLAG}", io.BytesIO(b"1\n"))
        print(f"me1-eden-pan.enable creado en {REMOTE_EDEN_PAN_FLAG}")
        return

    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            plugin_ctl._delete_if_exists(ftp, REMOTE_EDEN_PAN_FLAG)
        print(f"me1-eden-pan.enable retirado de {REMOTE_EDEN_PAN_FLAG}")
    except (ftplib.Error, OSError, EOFError) as exc:
        print(f"Aviso: no se pudo retirar {REMOTE_EDEN_PAN_FLAG}: {exc}", file=sys.stderr)


def write_variants(out_dir: Path, specs: list[NroSpec]) -> None:
    variants = {}
    for spec in specs:
        manifest = spec.local_path.parent / "configured-inputs.json"
        try:
            configured = json.loads(manifest.read_text(encoding="utf-8"))
        except FileNotFoundError:
            variants[spec.remote_name] = None
        else:
            variants[spec.remote_name] = configured.get("variant")
    (out_dir / "variantes.json").write_text(json.dumps(variants, indent=2) + "\n", encoding="utf-8")


def preparar(
    tanda_name: str,
    specs: list[NroSpec],
    modo: str,
    reps: int,
    out_dir: Path,
    host: str,
    port: int,
    timeout: float,
    max_nros: int | None = DEFAULT_MAX_TANDA_NROS,
    send_go_flag: bool = True,
    backup_save: bool = True,
    use_plugin_recover: bool = False,
    restore_save: bool = False,
    cold_vkpc_runs: list[int] | set[int] | tuple[int, ...] | None = None,
    walk_runs: list[int] | set[int] | tuple[int, ...] | None = None,
    eden_pan: bool = False,
    comparar_controles: bool = False,
    savedata_ref_dir: Path | None = None,
    savedata_dir: Path | None = None,
    sin_control_cierre: bool = False,
    orden: list[str] | None = None,
    force_defer_per_run: bool = False,
) -> dict:
    """Respalda savedata, valida guardia batch.json, verifica/sube NROs, lista.txt, estado/resumen y go.flag."""
    validate_batch_compatibility(specs, comparar_controles=comparar_controles)
    savedata_dir_path = Path(savedata_dir).resolve() if savedata_dir is not None else None
    if savedata_dir_path is not None:
        if not savedata_dir_path.is_dir():
            raise FileNotFoundError(f"Directorio --savedata-dir no encontrado: {savedata_dir_path}")
        if not _collect_savedata_restore_items(savedata_dir_path, REMOTE_SAVEDATA_ROOT):
            raise ValueError(f"Directorio --savedata-dir sin ficheros: {savedata_dir_path}")
    cold_runs = sorted(set(cold_vkpc_runs or ()))
    walk_list = sorted(set(walk_runs or ()))
    if eden_pan and walk_list:
        raise ValueError("--eden-pan es incompatible con --walk-runs")
    if cold_runs:
        _verify_cold_vkpc_source(host, port, timeout)
    sw2 = load_sw2_ftp()
    lista_lines = build_lista_lines(
        specs,
        modo,
        reps,
        max_nros=max_nros,
        comparar_controles=comparar_controles,
        sin_control_cierre=sin_control_cierre,
        orden=orden,
    )
    out_dir.mkdir(parents=True, exist_ok=True)
    write_variants(out_dir, specs)
    tmp_dir = out_dir / ".tanda-tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)

    savedata_mismatch_restored = False
    savedata_mismatch_detail: list[str] = []
    scene_save_dir = _resolve_scene_savedata_dir(savedata_dir_path, eden_pan, savedata_ref_dir)
    _local_savedata_manifest(scene_save_dir)
    if not backup_save and not restore_save and savedata_dir_path is None:
        save_backup = {"status": "skipped", "remote": REMOTE_SAVEDATA_ROOT, "file_count": 0, "total_bytes": 0}
    else:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            mismatches = _compare_savedata_ref(ftp, scene_save_dir, REMOTE_SAVEDATA_ROOT)
        if mismatches:
            savedata_mismatch_restored = True
            savedata_mismatch_detail = mismatches
        save_backup = restore_savedata(scene_save_dir, host, port, timeout)

    asegurar_lanzador(host=host, port=port, timeout=timeout, tanda_name=tanda_name, force=True)
    pre_sessions: dict[str, list[str]] = {}
    need_upload: list[NroSpec] = []
    seen_upload_pairs: set[tuple[str, str]] = set()
    with sw2.ftp_connect(host, port, timeout) as ftp:
        for spec in specs:
            pair = (str(spec.local_path), spec.remote_path)
            if pair in seen_upload_pairs:
                continue
            if remote_matches_nro(ftp, spec):
                print(f"OK remoto {spec.remote_path} (size+sha256 coinciden)")
            else:
                need_upload.append(spec)
                seen_upload_pairs.add(pair)
        for spec in specs:
            if spec.build_id not in pre_sessions:
                pre_sessions[spec.build_id] = list_remote_sessions(ftp, spec.build_id)

    for spec in need_upload:
        print(f"Subiendo {spec.local_path} -> {spec.remote_path} via sw2_ftp put...")
        run_sw2_ftp(
            ["put", str(spec.local_path), spec.remote_path],
            host, port, timeout,
        )

    # El launcher procesa su lista autonomamente. Con recover, solo recibe un run por go.flag.
    defer_per_run = send_go_flag and (
        force_defer_per_run
        or use_plugin_recover
        or (restore_save and save_backup.get("status") == "ok")
        or (savedata_dir_path is not None)
        or bool(cold_runs or walk_list or eden_pan)
    )
    if not defer_per_run:
        if send_go_flag:
            _ensure_go_flag_deleted(
                host,
                port,
                timeout,
                log_if_deleted=True,
                reason="sobrante antes de subir tanda",
            )
        _upload_tanda_run_files(tmp_dir, lista_lines, tanda_name, host, port, timeout, send_go_flag)

    meta = {
        "tanda": tanda_name,
        "modo": modo,
        "reps": 1 if modo == "humo" else reps,
        "max_nros": max_nros,
        "go_flag": send_go_flag,
        "defer_per_run": defer_per_run,
        "restore_save": bool(restore_save),
        "cold_vkpc_runs": cold_runs,
        "walk_runs": walk_list,
        "eden_pan": bool(eden_pan),
        "savedata_dir": str(savedata_dir_path) if savedata_dir_path is not None else None,
        "savedata_backup": save_backup,
        "savedata_clean": bool(save_backup.get("status") == "ok"),
        "savedata_mismatch_restored": savedata_mismatch_restored,
        "savedata_mismatch_detail": savedata_mismatch_detail,
        "orden": parse_orden_letters(orden),
        "lista": lista_lines,
        "pre_sessions": pre_sessions,
        "nros": [
            {
                "name": s.remote_name,
                "remote": s.remote_path,
                "build_id": s.build_id,
                "sha256": s.sha256,
                "size": s.size,
                "is_control": s.is_control,
                **({"batch": s.batch_meta} if s.batch_meta is not None else {}),
            }
            for s in specs
        ],
    }
    (out_dir / "tanda-meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return meta


def parse_tanda_progress(resumen_text: str, estado_text: str, expected_count: int) -> dict:
    """Interpreta resumen.txt y estado.txt para determinar avance y finalizacion."""
    del expected_count
    entries = [
        ln.strip()
        for ln in resumen_text.splitlines()
        if ln.strip() and not ln.strip().startswith("#")
    ]
    done_marker = any(
        ln.upper() == "TANDA_COMPLETADA"
        or ln.upper().startswith("TANDA_COMPLETADA ")
        for ln in entries
    )
    run_lines = [
        ln for ln in entries
        if ln.upper().startswith("DONE [")
    ]
    estado_raw_lines = [ln.strip() for ln in estado_text.splitlines() if ln.strip()]
    estado_lines = [ln.upper() for ln in estado_raw_lines]
    estado_done = any(ln == "STATUS=COMPLETED" for ln in estado_lines)
    fatal_reason: str | None = None
    for raw_ln in estado_raw_lines:
        if raw_ln.upper().startswith("STATUS="):
            val = raw_ln.split("=", 1)[1].strip()
            up = val.upper()
            if up.startswith(("CUELGUE", "CRASH", "DEVICE_LOST", "VK_ERROR_DEVICE_LOST")):
                fatal_reason = val
    if fatal_reason is None:
        for ln in entries:
            up = ln.upper()
            if up.startswith(("CUELGUE", "CRASH", "DEVICE_LOST", "VK_ERROR_DEVICE_LOST")):
                fatal_reason = ln
    completed = len(run_lines)
    finished = done_marker or estado_done
    return {
        "completed": completed,
        "finished": finished,
        "run_lines": run_lines,
        "estado": estado_text.strip(),
        "fatal_reason": fatal_reason,
    }


def _has_launch_or_running(resumen_text: str, estado_text: str) -> bool:
    """Indica si resumen.txt contiene LAUNCH o estado.txt contiene STATUS=RUNNING."""
    has_launch = any(
        ln.strip().upper().startswith("LAUNCH")
        for ln in resumen_text.splitlines()
        if ln.strip()
    )
    has_running = any(
        ln.strip().upper().startswith("STATUS=RUNNING")
        for ln in estado_text.splitlines()
        if ln.strip()
    )
    return has_launch or has_running


def _has_run_started(resumen_text: str, idx: int, found_sizes: dict[str, int] | None) -> bool:
    """Indica si la pasada idx ya inicio por LAUNCH en resumen.txt o por fps.jsonl."""
    if found_sizes is not None and "fps.jsonl" in found_sizes:
        return True
    launch_lines = [
        ln.strip().upper()
        for ln in resumen_text.splitlines()
        if ln.strip().upper().startswith("LAUNCH")
    ]
    if len(launch_lines) > idx:
        return True
    prefix = f"LAUNCH [{idx + 1}/"
    return any(ln.startswith(prefix) for ln in launch_lines)


def _fetch_remote_text(ftp: ftplib.FTP, remote_path: str) -> str:
    buf = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {remote_path}", buf.write)
    except (ftplib.error_perm, OSError, EOFError):
        return ""
    return buf.getvalue().decode("utf-8", errors="replace")


def _extract_active_run_hang_reason(filename: str, text: str) -> str | None:
    """Detecta WATCHDOG_DUMP, heartbeat_stop o crash_report en un log del run activo."""
    if not text:
        return None
    has_normal_exit = "event=_exit" in text
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        if re.search(r"\b(?:VK_ERROR_)?DEVICE_LOST\b", line, re.IGNORECASE):
            return "DEVICE_LOST"
        if "WATCHDOG_DUMP" in line:
            match = re.search(r"reason=([^\s]+)", line)
            if match and match.group(1) == "boot_no_scene_ready_90s":
                continue
            return f"WATCHDOG_DUMP reason={match.group(1)}" if match else "WATCHDOG_DUMP"
        if "event=heartbeat_stop" in line or line == "heartbeat_stop" or " heartbeat_stop" in line:
            if has_normal_exit:
                continue
            return "heartbeat_stop"
        if "LIFT_CRASH" in line:
            return "crash_report:LIFT_CRASH"
        if "LIFT_ABORT" in line:
            return "crash_report:LIFT_ABORT"
        for ev_name in ("cpu_exception", "abort_context", "cpu_fault"):
            if f"event={ev_name}" in line:
                return f"crash_report:{ev_name}"
        if "crash_report" in line:
            return "crash_report"
    lower_name = filename.lower()
    if (lower_name.startswith("crash_report") or lower_name.startswith("crash-report")) and text.strip():
        return "crash_report"
    return None


def _entry_ftp_mtime(ftp: ftplib.FTP, remote_dir: str, entry: dict) -> str:
    """Devuelve marca temporal FTP (MLSD modify o MDTM) o '' si no esta disponible."""
    modify = str(entry.get("modify") or "").strip()
    if modify:
        return modify
    name = entry.get("name")
    if not name or not hasattr(ftp, "voidcmd"):
        return ""
    try:
        resp = ftp.voidcmd(f"MDTM {remote_dir}/{name}")
    except (ftplib.Error, OSError, EOFError, AttributeError, TypeError):
        return ""
    parts = str(resp).strip().split(None, 1)
    if len(parts) == 2 and parts[0] == "213":
        return parts[1].strip()
    return ""


def _parse_manual_flag_epoch(text: str) -> float | None:
    """Extrae epoch UTC de manual.flag ('utc=<epoch>' o entero/float simple)."""
    stripped = text.strip()
    if not stripped:
        return None
    match = re.search(r"(?m)^\s*utc\s*=\s*([0-9]+(?:\.[0-9]+)?)\s*$", stripped)
    if match:
        return float(match.group(1))
    if re.fullmatch(r"[0-9]+(?:\.[0-9]+)?", stripped):
        return float(stripped)
    return None


def _parse_ftp_mdtm_epoch(mdtm_str: str) -> float | None:
    """Convierte respuesta MDTM ('YYYYMMDDHHMMSS[.sss]') a epoch UTC."""
    from datetime import datetime, timezone

    clean = mdtm_str.strip().split(".")[0]
    if len(clean) != 14 or not clean.isdigit():
        return None
    try:
        dt = datetime.strptime(clean, "%Y%m%d%H%M%S").replace(tzinfo=timezone.utc)
    except ValueError:
        return None
    return dt.timestamp()


def check_manual_flag(
    ftp: ftplib.FTP,
    now: float | None = None,
    max_age_s: float = MANUAL_FLAG_MAX_AGE_S,
) -> dict:
    """Comprueba /switch/tanda/manual.flag por FTP y evalua su edad."""
    buf = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {REMOTE_MANUAL_FLAG}", buf.write)
    except ftplib.error_perm:
        return {
            "present": False,
            "active": False,
            "expired": False,
            "age_s": None,
            "epoch": None,
            "source": None,
        }

    text = buf.getvalue().decode("utf-8", errors="replace")
    epoch = _parse_manual_flag_epoch(text)
    source = "content" if epoch is not None else None
    if epoch is None and hasattr(ftp, "voidcmd"):
        try:
            resp = ftp.voidcmd(f"MDTM {REMOTE_MANUAL_FLAG}")
            parts = str(resp).strip().split(None, 1)
            if len(parts) == 2 and parts[0] == "213":
                epoch = _parse_ftp_mdtm_epoch(parts[1])
                if epoch is not None:
                    source = "mdtm"
        except (ftplib.Error, OSError, EOFError, AttributeError, TypeError):
            pass

    now_ts = time.time() if now is None else float(now)
    if epoch is not None:
        age_s = max(0.0, now_ts - epoch)
        active = age_s <= max_age_s
        expired = not active
    else:
        age_s = None
        active = True
        expired = False

    return {
        "present": True,
        "active": active,
        "expired": expired,
        "age_s": age_s,
        "epoch": epoch,
        "source": source,
    }


def ensure_no_manual_mode(
    host: str,
    port: int,
    timeout: float,
    context: str = "tanda",
    now: float | None = None,
    max_age_s: float = MANUAL_FLAG_MAX_AGE_S,
) -> dict:
    """Aborta si manual.flag esta viva (<=300s); avisa y sigue si caduco (>300s)."""
    sw2 = load_sw2_ftp()
    with sw2.ftp_connect(host, port, timeout) as ftp:
        res = check_manual_flag(ftp, now=now, max_age_s=max_age_s)
    if res["active"]:
        age_desc = f"{res['age_s']:.0f}s" if res["age_s"] is not None else "desconocida"
        raise RuntimeError(
            f"Modo manual activo en consola ({REMOTE_MANUAL_FLAG}, edad={age_desc}); "
            f"{context} abortada sin lanzar runs."
        )
    if res["expired"]:
        print(
            f"AVISO: {REMOTE_MANUAL_FLAG} caducada "
            f"(edad={res['age_s']:.0f}s > {max_age_s:.0f}s); continuando {context}."
        )
    return res


def _list_active_sessions(sw2, ftp: ftplib.FTP, build_id: str) -> list[str]:
    """Lista subdirectorios de sesion en /me1/runs/<build_id>/ ordenados por fecha FTP."""
    remote_build = f"{REMOTE_RUNS_ROOT}/{build_id}"
    try:
        entries = sw2.directory_entries(ftp, remote_build)
    except (ftplib.error_perm, OSError, EOFError, AttributeError):
        return []
    dirs = [e for e in entries if e.get("directory") and e.get("name")]
    if not dirs:
        return []
    keyed = [(_entry_ftp_mtime(ftp, remote_build, e), idx, e["name"]) for idx, e in enumerate(dirs)]
    if any(mtime for mtime, _, _ in keyed):
        keyed.sort(key=lambda item: (item[0], item[1]))
    else:
        keyed.sort(key=lambda i: i[2])
    return [name for _, _, name in keyed]


def _inspect_active_run_hang(
    sw2,
    ftp: ftplib.FTP,
    build_id: str,
    known_sessions: set[str],
    handled_run_dirs: set[str],
    seen_sessions: set[str],
) -> tuple[str | None, str | None, dict[str, int] | None]:
    """Devuelve el run activo, su aviso temprano y los tama?os de sus archivos de progreso."""
    sessions = _list_active_sessions(sw2, ftp, build_id)
    if not sessions:
        return None, None, None
    seen_sessions.update(sessions)
    candidates = [s for s in sessions if s not in known_sessions]
    if not candidates:
        return None, None, None
    active_session = candidates[-1]
    run_dir = f"{REMOTE_RUNS_ROOT}/{build_id}/{active_session}"
    if run_dir in handled_run_dirs:
        return run_dir, None, None

    try:
        entries = {
            entry["name"]: entry["bytes"]
            for entry in sw2.directory_entries(ftp, run_dir)
            if not entry["directory"]
        }
    except (ftplib.Error, OSError, EOFError, ValueError):
        entries = None
    sizes = None
    if entries is None:
        probe_files = list(ACTIVE_RUN_PROBE_FILES)
    else:
        known_order = [name for name in ACTIVE_RUN_PROBE_FILES if name in entries]
        extra = sorted(
            name for name in entries
            if name not in known_order
            and (
                name.lower().startswith("crash_report")
                or name.lower().startswith("crash-report")
                or name.lower().startswith("watchdog")
            )
        )
        probe_files = known_order + extra
        fps_size = entries.get("fps.jsonl")
        if fps_size is not None and fps_size > 0:
            progress_files = {"fps.jsonl"}
        else:
            progress_files = set(probe_files) | {"fps.jsonl", "t8-upstream.log"}
        sizes = {name: entries[name] for name in progress_files if name in entries}
        if any(size is None for size in sizes.values()):
            sizes = None

    for fname in probe_files:
        text = _fetch_remote_text(ftp, f"{run_dir}/{fname}")
        reason = _extract_active_run_hang_reason(fname, text)
        if reason:
            return run_dir, reason, sizes
    return run_dir, None, sizes


def _run_kill_hook(kill_cmd: str, spec: NroSpec | None, tanda_name: str) -> None:
    cmd = kill_cmd.format(
        nro=spec.remote_name if spec else "",
        remote=spec.remote_path if spec else "",
        build_id=spec.build_id if spec else "",
        tanda=tanda_name,
    )
    print(f"Ejecutando --kill-cmd: {cmd}", file=sys.stderr)
    subprocess.run(cmd, shell=True, check=False)


def _wait_plugin_app_state(
    host: str,
    port: int,
    timeout: float,
    *,
    want_app: int,
    wait_s: float,
    poll_s: float,
) -> dict[str, int] | None:
    """Sondea status del plugin hasta que app == want_app o expire wait_s."""
    deadline = time.monotonic() + wait_s
    while True:
        raw = _call_plugin_with_retry(
            plugin_ctl.status,
            host=host,
            port=port,
            timeout=timeout,
            label=f"status(want_app={want_app})",
        )
        st = plugin_ctl.parse_status(raw)
        if st["app"] == want_app:
            return st
        if time.monotonic() >= deadline:
            return None
        time.sleep(poll_s)


def _wait_plugin_ro_ready(
    host: str,
    port: int,
    timeout: float,
    initial_status: dict[str, int],
    *,
    grace_s: float,
    poll_s: float,
) -> dict[str, int]:
    """Espera brevemente a que ro==1 tras arrancar la aplicacion."""
    if initial_status["app"] == 1 and initial_status["ro"] == 1:
        return initial_status
    deadline = time.monotonic() + grace_s
    cur = initial_status
    while time.monotonic() < deadline:
        time.sleep(poll_s)
        raw = _call_plugin_with_retry(
            plugin_ctl.status,
            host=host,
            port=port,
            timeout=timeout,
            label="status(ro_ready)",
        )
        cur = plugin_ctl.parse_status(raw)
        if cur["app"] != 1 or cur["ro"] == 1:
            return cur
    return cur


def _snapshot_active_run_sizes(
    sw2,
    ftp: ftplib.FTP,
    build_ids: list[str] | None = None,
    known_sessions: dict[str, set[str]] | None = None,
) -> dict[str, int]:
    """Captura tamanos de ficheros de sesiones activas (o ultimas) bajo /me1/runs/."""
    target_bids = list(dict.fromkeys(build_ids or []))
    if not target_bids:
        try:
            root_entries = sw2.directory_entries(ftp, REMOTE_RUNS_ROOT)
            target_bids = [e["name"] for e in root_entries if e.get("directory") and e.get("name")]
        except (ftplib.Error, OSError, EOFError, AttributeError):
            return {}
    sizes: dict[str, int] = {}
    for bid in target_bids:
        sessions = _list_active_sessions(sw2, ftp, bid)
        if not sessions:
            continue
        known = known_sessions.get(bid, set()) if known_sessions is not None else set()
        if known_sessions is not None:
            candidates = [s for s in sessions if s not in known]
        else:
            candidates = sessions[-1:]
        for sess in candidates:
            run_dir = f"{REMOTE_RUNS_ROOT}/{bid}/{sess}"
            try:
                entries = sw2.directory_entries(ftp, run_dir)
            except (ftplib.Error, OSError, EOFError, AttributeError):
                continue
            for entry in entries:
                if entry.get("directory"):
                    continue
                name = entry.get("name")
                bsize = entry.get("bytes")
                if name and bsize is not None:
                    sizes[f"{bid}/{sess}/{name}"] = int(bsize)
    return sizes


def _has_writing_run(
    host: str,
    port: int,
    timeout: float,
    build_ids: list[str] | None = None,
    known_sessions: dict[str, set[str]] | None = None,
    probe_s: float = 2.0,
) -> str | None:
    """Devuelve 'bid/session' si algun run en /me1/runs/ sigue escribiendo, o None."""
    sw2 = load_sw2_ftp()
    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            snap1 = _snapshot_active_run_sizes(sw2, ftp, build_ids=build_ids, known_sessions=known_sessions)
        if probe_s > 0:
            time.sleep(probe_s)
        with sw2.ftp_connect(host, port, timeout) as ftp:
            snap2 = _snapshot_active_run_sizes(sw2, ftp, build_ids=build_ids, known_sessions=known_sessions)
    except (ftplib.Error, OSError, EOFError, AttributeError, ValueError):
        return None
    for key, size2 in snap2.items():
        if key not in snap1 or size2 > snap1[key]:
            parts = key.split("/", 2)
            return f"{parts[0]}/{parts[1]}" if len(parts) >= 2 else key
    return None


def _is_retryable_ftp_write_error(exc: BaseException) -> bool:
    """Devuelve True si el fallo de escritura FTP es 550 o timeout."""
    if isinstance(exc, TimeoutError):
        return True
    if isinstance(exc, ftplib.error_perm):
        return "550" in str(exc)
    if isinstance(exc, RuntimeError):
        msg = str(exc).lower()
        return "550" in msg or "timeout" in msg or "timed out" in msg
    return False


def _retry_ftp_write(
    fn,
    *,
    label: str = "ftp",
    max_retries: int = 3,
    delay_s: float = 2.0,
):
    """Reintenta escrituras FTP (plugin_cmd/go.flag) ante 550 o timeout."""
    for attempt in range(1, max_retries + 1):
        try:
            return fn()
        except (ftplib.error_perm, TimeoutError, RuntimeError) as exc:
            if not _is_retryable_ftp_write_error(exc) or attempt >= max_retries:
                raise
            print(
                f"FTP {label} fallo transitorio ({attempt}/{max_retries}): {exc}; "
                f"reintentando en {delay_s:.1f} s.",
                file=sys.stderr,
            )
            time.sleep(delay_s)


def _call_plugin_with_retry(
    fn,
    *args,
    label: str = "plugin",
    max_retries: int = 3,
    delay_s: float = 2.0,
    **kwargs,
):
    """Reintenta llamadas FTP a plugin_cmd.txt ante fallos transitorios 550 o timeout."""
    for attempt in range(1, max_retries + 1):
        try:
            return fn(*args, **kwargs)
        except (ftplib.error_perm, TimeoutError) as exc:
            retryable = isinstance(exc, TimeoutError) or "550" in str(exc)
            if not retryable or attempt >= max_retries:
                raise
            print(
                f"Plugin kaiHEN {label} fallo transitorio ({attempt}/{max_retries}): {exc}; "
                f"reintentando en {delay_s:.1f} s.",
                file=sys.stderr,
            )
            time.sleep(delay_s)


def _check_launcher_or_run_started(
    host: str,
    port: int,
    timeout: float,
    *,
    build_ids: list[str] | None = None,
    known_sessions: dict[str, set[str]] | None = None,
) -> str | None:
    """Comprueba si el lanzador (ro=1) o una pasada nueva ya arrancaron pese a un error previo."""
    try:
        raw = _call_plugin_with_retry(
            plugin_ctl.status,
            host=host,
            port=port,
            timeout=timeout,
            label="status-comprobacion",
            max_retries=2,
            delay_s=0.5,
        )
        st = plugin_ctl.parse_status(raw)
        if st["app"] == 1 and st["ro"] == 1 and st["pid"] > 0:
            return "launcher_ro"
    except (plugin_ctl.PluginCommandError, TimeoutError, OSError, ftplib.Error, ValueError):
        pass
    if build_ids:
        try:
            writing = _has_writing_run(
                host,
                port,
                timeout,
                build_ids=build_ids,
                known_sessions=known_sessions,
                probe_s=1.0,
            )
            if writing:
                return f"writing:{writing}"
        except (OSError, ftplib.Error, ValueError):
            pass
    return None


_ORIG_LOAD_SW2_FTP = load_sw2_ftp


def _is_plugin_app_dead(host: str, port: int, timeout: float) -> bool:
    """Devuelve True si kaiHEN reporta app=0 pid=0; False si sigue viva o no hay respuesta."""
    if load_sw2_ftp is not _ORIG_LOAD_SW2_FTP and getattr(plugin_ctl.status, "__module__", "") == plugin_ctl.__name__:
        return False
    try:
        raw_status = plugin_ctl.status(host=host, port=port, timeout=timeout)
        st = plugin_ctl.parse_status(raw_status)
        return st.get("app") == 0 and st.get("pid", 0) == 0
    except (plugin_ctl.PluginCommandError, TimeoutError, OSError, ftplib.Error, ValueError, AttributeError):
        return False


def _run_plugin_recover(
    host: str,
    port: int,
    timeout: float,
    recover_seq: str = plugin_ctl.DEFAULT_RECOVER_SEQ,
    max_attempts: int = 3,
    kill_wait_s: float = 10.0,
    launch_wait_s: float = 15.0,
    ro_grace_s: float = 2.0,
    poll_interval_s: float = 0.5,
    build_ids: list[str] | None = None,
    known_sessions: dict[str, set[str]] | None = None,
    writing_probe_s: float = 2.0,
    before_recover: Callable[[], bool] | None = None,
) -> bool:
    """Consulta status, termina app si esta activa y recupera el launcher con ro=1."""
    launcher_verified = False
    launcher_force_checked = False
    in_before_recover = False
    kill_failed = False
    try:
        launcher_res = asegurar_lanzador(host=host, port=port, timeout=timeout)
        launcher_force_checked = not bool(isinstance(launcher_res, dict) and launcher_res.get("cached"))
        launcher_verified = True
        raw_status = _call_plugin_with_retry(
            plugin_ctl.status,
            host=host,
            port=port,
            timeout=timeout,
            label="status inicial",
        )
        st = plugin_ctl.parse_status(raw_status)
        print(f"Plugin kaiHEN status inicial: {raw_status}", file=sys.stderr)

        if st["app"] == 1:
            writing = _has_writing_run(
                host,
                port,
                timeout,
                build_ids=build_ids,
                known_sessions=known_sessions,
                probe_s=writing_probe_s,
            )
            if writing:
                print(
                    f"Run sigue escribiendo ({writing}); no se cierra la aplicacion.",
                    file=sys.stderr,
                )
                return False
            kill_failed = True
            kill_res = _call_plugin_with_retry(
                plugin_ctl.kill_app,
                host=host,
                port=port,
                timeout=timeout,
                label="kill-app",
            )
            print(f"Plugin kill-app: {kill_res}", file=sys.stderr)
            if _wait_plugin_app_state(
                host, port, timeout, want_app=0, wait_s=kill_wait_s, poll_s=poll_interval_s
            ) is None:
                print("Plugin recover: la aplicacion no cerro tras kill-app.", file=sys.stderr)
                return False
            kill_failed = False

        if before_recover is not None:
            in_before_recover = True
            ok_before = before_recover()
            in_before_recover = False
            if not ok_before:
                return False

        for attempt in range(1, max_attempts + 1):
            writing = _has_writing_run(
                host,
                port,
                timeout,
                build_ids=build_ids,
                known_sessions=known_sessions,
                probe_s=0.0,
            )
            if writing:
                print(
                    f"Run sigue escribiendo ({writing}); se aborta recover_launcher.",
                    file=sys.stderr,
                )
                return False
            rec_res = _call_plugin_with_retry(
                plugin_ctl.recover_launcher,
                recover_seq,
                host=host,
                port=port,
                timeout=timeout,
                label=f"recover-launcher ({attempt}/{max_attempts})",
            )
            print(f"Plugin recover-launcher ({attempt}/{max_attempts}): {rec_res}", file=sys.stderr)
            st_up = _wait_plugin_app_state(
                host, port, timeout, want_app=1, wait_s=launch_wait_s, poll_s=poll_interval_s
            )
            if st_up is None:
                print(f"Plugin recover ({attempt}/{max_attempts}): no arranco app.", file=sys.stderr)
                if not launcher_force_checked:
                    launcher_force_checked = True
                    asegurar_lanzador(host=host, port=port, timeout=timeout, force=True)
                continue

            st_ro = _wait_plugin_ro_ready(
                host, port, timeout, st_up, grace_s=ro_grace_s, poll_s=poll_interval_s
            )
            if st_ro["app"] == 1 and st_ro["ro"] == 1:
                current_raw = _call_plugin_with_retry(
                    plugin_ctl.status,
                    host=host,
                    port=port,
                    timeout=timeout,
                    label="status post-recover",
                )
                current = plugin_ctl.parse_status(current_raw)
                if not (current["app"] == 1 and current["ro"] == 1 and current["pid"] == st_ro["pid"] > 0):
                    print("Plugin recover: el lanzador no sigue activo tras arrancar.", file=sys.stderr)
                    return False
                print(
                    f"Plugin recover OK (pid={st_ro['pid']} tid=0x{st_ro['tid']:016x} ro=1).",
                    file=sys.stderr,
                )
                return True

            print(
                f"Plugin recover ({attempt}/{max_attempts}): entro sin RO (app={st_ro['app']} ro={st_ro['ro']}); cerrando...",
                file=sys.stderr,
            )
            if st_ro["app"] == 1:
                writing = _has_writing_run(
                    host,
                    port,
                    timeout,
                    build_ids=build_ids,
                    known_sessions=known_sessions,
                    probe_s=writing_probe_s,
                )
                if writing:
                    print(
                        f"Run sigue escribiendo ({writing}); no se cierra la aplicacion en reintento.",
                        file=sys.stderr,
                    )
                    return False
                kill_res = _call_plugin_with_retry(
                    plugin_ctl.kill_app,
                    host=host,
                    port=port,
                    timeout=timeout,
                    label="kill-app reintento",
                )
                print(f"Plugin kill-app reintento: {kill_res}", file=sys.stderr)
                if _wait_plugin_app_state(
                    host, port, timeout, want_app=0, wait_s=kill_wait_s, poll_s=poll_interval_s
                ) is None:
                    print("Plugin recover: la aplicacion no cerro en reintento.", file=sys.stderr)
                    return False

        print(f"Plugin recover agotado tras {max_attempts} intentos.", file=sys.stderr)
        started = _check_launcher_or_run_started(
            host, port, timeout, build_ids=build_ids, known_sessions=known_sessions
        )
        if started == "launcher_ro":
            print("Plugin recover: lanzador confirmado activo (ro=1) tras comprobacion.", file=sys.stderr)
            return True
        if started is not None:
            print(f"Plugin recover: pasada ya arrancada ({started}) tras comprobacion.", file=sys.stderr)
            return True
        _LAUNCHER_VERIFIED_TARGETS.discard((host, int(port)))
        return False
    except (
        plugin_ctl.PluginCommandError,
        TimeoutError,
        OSError,
        ftplib.Error,
        ValueError,
        RuntimeError,
    ) as exc:
        if in_before_recover:
            raise
        print(f"Plugin kaiHEN no responde o fallo en recuperacion: {exc}", file=sys.stderr)
        if launcher_verified and not kill_failed:
            started = _check_launcher_or_run_started(
                host, port, timeout, build_ids=build_ids, known_sessions=known_sessions
            )
            if started is not None:
                print(
                    f"Plugin recover: pese al fallo transitorio, se confirmo arranque ({started}).",
                    file=sys.stderr,
                )
                return True
        return False


def esperar(
    meta: dict,
    specs: list[NroSpec],
    host: str,
    port: int,
    timeout: float,
    poll_interval_s: float = POLL_INTERVAL_S,
    timeout_nro_s: float = DEFAULT_TIMEOUT_NRO_S,
    kill_cmd: str | None = None,
    use_plugin_recover: bool = False,
    recover_seq: str = plugin_ctl.DEFAULT_RECOVER_SEQ,
    early_hang_grace_s: float = EARLY_HANG_GRACE_S,
    max_recover_per_nro: int = DEFAULT_MAX_RECOVER_PER_NRO,
    max_recover_total: int = DEFAULT_MAX_RECOVER_TOTAL,
    max_recover_time_s: float = DEFAULT_MAX_RECOVER_TIME_S,
    stall_timeout_s: float = STALL_TIMEOUT_S,
    launch_ack_timeout_s: float = LAUNCH_ACK_TIMEOUT_S,
) -> dict:
    """Consulta /switch/tanda/resumen.txt y estado.txt cada poll_interval_s hasta fin o CUELGUE."""
    sw2 = load_sw2_ftp()
    lista: list[str] = meta["lista"]
    expected = len(lista)
    gated_run = use_plugin_recover and meta.get("defer_per_run")
    by_remote = {s.remote_path: s for s in specs}

    last_sig: tuple[str, str] | None = None
    last_resumen = ""
    last_estado = ""
    wait_started_at = time.monotonic()
    last_activity_at = wait_started_at
    expect_launch_ack = bool(meta.get("go_flag", True))
    launch_acked = not expect_launch_ack
    active_launch_ack_timeout_s = max(0.0, float(launch_ack_timeout_s))
    run_started_at: float | None = None if expect_launch_ack else wait_started_at
    launcher_retried = False
    active_run_dir: str | None = None
    active_sizes: dict[str, int] = {}
    fatal_seen_at: float | None = None
    fatal_logged: str | None = None
    early_hang_seen_at: float | None = None
    early_hang_reason: str | None = None
    early_hang_run_dir: str | None = None
    early_hang_logged: tuple[str, str] | None = None
    prev_active_idx: int | None = None
    prev_completed = 0
    pre_sessions = meta.get("pre_sessions", {})
    known_sessions: dict[str, set[str]] = {
        bid: set(sids) for bid, sids in pre_sessions.items()
    }
    seen_sessions: dict[str, set[str]] = {
        bid: set(sids) for bid, sids in pre_sessions.items()
    }
    handled_run_dirs: set[str] = set()
    recover_attempts_by_idx: dict[int, int] = {}
    total_recover_attempts = 0
    recover_time_spent = 0.0
    max_total_wait_s = max(timeout_nro_s * max(expected, 1), timeout_nro_s) + max_recover_time_s
    pending_hangs: dict[int, dict] = {}
    recoveries: list[dict] = []
    recovered_builds: set[str] = set()
    confirmed_hung_builds: set[str] = set()

    def _promote_recovered(prog_now: dict) -> None:
        done_count = int(prog_now.get("completed", 0))
        is_done = bool(prog_now.get("finished"))
        for p_idx in list(pending_hangs):
            if is_done or done_count > p_idx:
                ev = pending_hangs.pop(p_idx)
                ev["recovered"] = True
                recoveries.append(ev)
                if ev.get("build_id"):
                    recovered_builds.add(ev["build_id"])

    def _unresolved_hung() -> list[str]:
        return sorted(confirmed_hung_builds | {ev["build_id"] for ev in pending_hangs.values() if ev.get("build_id")})

    def _seen_sessions_map() -> dict[str, list[str]]:
        return {bid: sorted(sids) for bid, sids in seen_sessions.items() if sids}

    while True:
        found_run_dir: str | None = None
        found_early_reason: str | None = None
        found_sizes: dict[str, int] | None = None
        active_remote = ""
        try:
            with sw2.ftp_connect(host, port, timeout) as ftp:
                raw_resumen = _fetch_remote_text(ftp, REMOTE_RESUMEN)
                raw_estado = _fetch_remote_text(ftp, REMOTE_ESTADO)
                resumen = raw_resumen if raw_resumen.strip() else last_resumen
                estado = raw_estado if raw_estado.strip() else last_estado
                last_resumen = resumen
                last_estado = estado

                prog = parse_tanda_progress(resumen, estado, expected)
                idx = min(prog["completed"], max(0, expected - 1))
                if prev_active_idx is not None and idx != prev_active_idx:
                    prev_remote = lista[prev_active_idx] if lista else ""
                    prev_spec = by_remote.get(prev_remote)
                    if prev_spec is not None:
                        known_sessions.setdefault(prev_spec.build_id, set()).update(
                            seen_sessions.get(prev_spec.build_id, set())
                        )
                    run_started_at = None if expect_launch_ack else time.monotonic()
                    active_run_dir = None
                    early_hang_seen_at = None
                    early_hang_reason = None
                    early_hang_run_dir = None
                    early_hang_logged = None
                prev_active_idx = idx

                active_remote = lista[idx] if lista else ""
                active_spec = by_remote.get(active_remote)
                if (not prog["finished"] or gated_run) and active_spec is not None:
                    bid = active_spec.build_id
                    found_run_dir, found_early_reason, found_sizes = _inspect_active_run_hang(
                        sw2,
                        ftp,
                        bid,
                        known_sessions.setdefault(bid, set()),
                        handled_run_dirs,
                        seen_sessions.setdefault(bid, set()),
                    )
                    if found_run_dir is None:
                        for other_spec in specs:
                            other_bid = other_spec.build_id
                            if other_bid == bid:
                                continue
                            o_dir, o_reason, o_sizes = _inspect_active_run_hang(
                                sw2,
                                ftp,
                                other_bid,
                                known_sessions.setdefault(other_bid, set()),
                                handled_run_dirs,
                                seen_sessions.setdefault(other_bid, set()),
                            )
                            if o_dir is not None:
                                found_run_dir = o_dir
                                found_early_reason = o_reason
                                found_sizes = o_sizes
                                break
        except (ftplib.Error, OSError, EOFError) as exc:
            print(f"Aviso FTP en poll de espera: {exc}", file=sys.stderr)
            resumen = last_resumen
            estado = last_estado
            prog = parse_tanda_progress(resumen, estado, expected)
            idx = min(prog["completed"], max(0, expected - 1))

        now = time.monotonic()
        active_remote_now = lista[idx] if lista else ""
        active_spec_now = by_remote.get(active_remote_now)
        expected_bid_now = active_spec_now.build_id if active_spec_now is not None else None
        expected_has_new_run = (
            expected_bid_now is not None
            and any(
                sid not in known_sessions.get(expected_bid_now, set())
                for sid in seen_sessions.get(expected_bid_now, set())
            )
        )
        other_has_new_run = any(
            bid != expected_bid_now
            and any(sid not in known_sessions.get(bid, set()) for sid in sids)
            for bid, sids in seen_sessions.items()
        )
        if run_started_at is None:
            if gated_run and expected_bid_now is not None:
                if expected_has_new_run or other_has_new_run:
                    run_started_at = now
            elif _has_run_started(resumen, idx, found_sizes):
                run_started_at = now
        if not launch_acked:
            if (
                _has_launch_or_running(resumen, estado)
                or prog["completed"] > 0
                or prog["finished"]
            ):
                launch_acked = True
                if expect_launch_ack:
                    _cleanup_go_flag_best_effort(host, port, timeout, reason="tras LAUNCH")
            elif (
                (
                    use_plugin_recover
                    and not estado.strip()
                    and (now - wait_started_at) >= ESTADO_EMPTY_TIMEOUT_S
                )
                or (now - wait_started_at) >= active_launch_ack_timeout_s
            ):
                estado_empty_trigger = (
                    use_plugin_recover
                    and not estado.strip()
                    and (now - wait_started_at) >= ESTADO_EMPTY_TIMEOUT_S
                )
                try:
                    with sw2.ftp_connect(host, port, timeout) as ftp:
                        fresh_resumen = _fetch_remote_text(ftp, REMOTE_RESUMEN)
                        fresh_estado = _fetch_remote_text(ftp, REMOTE_ESTADO)
                    if fresh_resumen.strip():
                        resumen = fresh_resumen
                        last_resumen = resumen
                    if fresh_estado.strip():
                        estado = fresh_estado
                        last_estado = estado
                    prog = parse_tanda_progress(resumen, estado, expected)
                except (ftplib.Error, OSError, EOFError) as exc:
                    print(
                        f"Aviso FTP al confirmar {REMOTE_ESTADO}/{REMOTE_RESUMEN}: {exc}",
                        file=sys.stderr,
                    )
                if _has_launch_or_running(resumen, estado) or prog["completed"] > 0 or prog["finished"]:
                    launch_acked = True
                    if expect_launch_ack:
                        _cleanup_go_flag_best_effort(host, port, timeout, reason="tras LAUNCH")
                else:
                    if estado_empty_trigger and not estado.strip():
                        fail_reason = (
                            f"{REMOTE_ESTADO} sigue vacio tras {int(ESTADO_EMPTY_TIMEOUT_S)}s "
                            f"desde {REMOTE_GO_FLAG}"
                        )
                    else:
                        fail_reason = (
                            f"sin LAUNCH en {REMOTE_RESUMEN} tras "
                            f"{int(active_launch_ack_timeout_s)}s"
                        )
                    if not launcher_retried:
                        launcher_retried = True
                        print(
                            f"REINTENTO 1/1 (normal, la tanda sigue): {fail_reason}; "
                            f"ejecutando kill-app -> esperar app=0 -> re-subir {REMOTE_GO_FLAG} -> recover-launcher.",
                            file=sys.stderr,
                        )

                        def _reupload_go_flag() -> bool:
                            def _stor_go() -> None:
                                with sw2.ftp_connect(host, port, timeout) as ftp:
                                    plugin_ctl._ensure_remote_dir(ftp, REMOTE_TANDA_DIR)
                                    go_payload = f"tanda={meta.get('tanda', '')}\n".encode("utf-8")
                                    ftp.storbinary(f"STOR {REMOTE_GO_FLAG}", io.BytesIO(go_payload))

                            try:
                                _retry_ftp_write(_stor_go, label=f"re-subida {REMOTE_GO_FLAG}")
                                return True
                            except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
                                print(f"Aviso: no se pudo reenviar {REMOTE_GO_FLAG}: {exc}", file=sys.stderr)
                                return False

                        recovered = _run_plugin_recover(
                            host=host,
                            port=port,
                            timeout=timeout,
                            recover_seq=recover_seq,
                            build_ids=[s.build_id for s in specs],
                            known_sessions=known_sessions,
                            before_recover=_reupload_go_flag,
                        )
                        if recovered:
                            now = time.monotonic()
                            wait_started_at = now
                            last_activity_at = now
                            active_launch_ack_timeout_s = LAUNCH_ACK_TIMEOUT_S
                            continue
                    _cleanup_go_flag_best_effort(host, port, timeout, reason="timeout LAUNCH")
                    print(
                        f"LANZADOR_NO_ACTIVO: sin LAUNCH en {REMOTE_RESUMEN} tras "
                        f"{int(active_launch_ack_timeout_s)}s; {REMOTE_GO_FLAG} borrado.",
                        file=sys.stderr,
                    )
                    return {
                        "finished": False,
                        "launcher_not_active": True,
                        "recover_failure": "LANZADOR_NO_ACTIVO",
                        "hung_builds": _unresolved_hung(),
                        "recovered_builds": sorted(recovered_builds),
                        "recoveries": recoveries,
                        "progress": prog,
                        "seen_sessions": _seen_sessions_map(),
                    }
        prev_active_run_dir = active_run_dir
        prev_active_sizes = active_sizes
        run_grew_this_poll = found_sizes is not None and (
            found_run_dir != prev_active_run_dir
            or any(size > prev_active_sizes.get(name, 0) for name, size in found_sizes.items())
        )
        if found_sizes is None or run_grew_this_poll:
            last_activity_at = now
        active_run_dir = found_run_dir if found_sizes is not None else None
        active_sizes = found_sizes or {}

        sig = (resumen, estado)
        if last_sig is None or sig != last_sig:
            last_sig = sig
            print(f"Progreso tanda: {prog['completed']}/{expected} (estado={prog['estado'] or 'N/A'})")
        if not meta.get("defer_per_run") and prog["completed"] > prev_completed:
            for c_idx in range(prev_completed, min(prog["completed"], expected)):
                c_remote = lista[c_idx] if c_idx < len(lista) else ""
                c_spec = by_remote.get(c_remote)
                c_bid = c_spec.build_id if c_spec is not None else "unknown"
                c_sids = sorted(seen_sessions.get(c_bid, set()) - set(pre_sessions.get(c_bid, [])))
                c_run = c_sids[-1] if c_sids else "sin_run"
                print(f"PASADA {c_idx + 1}/{expected} COMPLETADA {c_bid} {c_run}")
            prev_completed = prog["completed"]

        fatal_reason = prog.get("fatal_reason")
        if gated_run and prog["finished"]:
            if found_early_reason and found_early_reason != "heartbeat_stop":
                fatal_reason = fatal_reason or found_early_reason
            for line in prog["run_lines"]:
                rc = re.search(r"last_rc=(0x[0-9a-f]+)$", line, re.IGNORECASE)
                if rc and int(rc[1], 16):
                    fatal_reason = fatal_reason or f"CRASH last_rc={rc[1]}"
        if fatal_reason:
            if fatal_seen_at is None:
                fatal_seen_at = now
            if fatal_logged != fatal_reason:
                fatal_logged = fatal_reason
                print(f"Aviso fatal detectado en consola: {fatal_reason}")
        else:
            fatal_seen_at = None
            fatal_logged = None

        if found_early_reason == "heartbeat_stop" and (
            prog["finished"]
            or (
                active_remote
                and any(
                    ln.strip().startswith("DONE ") and active_remote in ln
                    for ln in resumen.splitlines()
                )
            )
        ):
            found_early_reason = None

        if found_early_reason and found_run_dir:
            if early_hang_run_dir != found_run_dir:
                early_hang_seen_at = now
                early_hang_run_dir = found_run_dir
            elif early_hang_seen_at is None:
                early_hang_seen_at = now
            early_hang_reason = found_early_reason
            if early_hang_logged != (found_run_dir, found_early_reason):
                early_hang_logged = (found_run_dir, found_early_reason)
                print(f"Aviso temprano detectado en {found_run_dir}: {found_early_reason}")
        elif (
            found_run_dir
            and early_hang_run_dir
            and (
                found_run_dir != early_hang_run_dir
                or (found_early_reason is None and early_hang_reason == "heartbeat_stop")
            )
        ):
            early_hang_seen_at = None
            early_hang_reason = None
            early_hang_run_dir = None
            early_hang_logged = None

        _promote_recovered(prog)

        if prog["finished"] and not (gated_run and fatal_reason):
            return {
                "finished": True,
                "hung_builds": _unresolved_hung(),
                "recovered_builds": sorted(recovered_builds),
                "recoveries": recoveries,
                "progress": prog,
                "seen_sessions": _seen_sessions_map(),
            }

        fatal_timed_out = (
            fatal_seen_at is not None
            and (now - fatal_seen_at) >= min(timeout_nro_s, FATAL_HANG_GRACE_S)
        )
        active_early_grace_s = (
            max(early_hang_grace_s, HEARTBEAT_STOP_GRACE_S)
            if early_hang_reason == "heartbeat_stop"
            else early_hang_grace_s
        )
        early_hang_timed_out = (
            early_hang_seen_at is not None
            and (now - early_hang_seen_at) >= min(timeout_nro_s, active_early_grace_s)
        )
        capture_started = active_sizes.get("fps.jsonl", 0) > 0
        effective_stall_timeout_s = (
            stall_timeout_s if capture_started else min(stall_timeout_s, STARTUP_STALL_TIMEOUT_S)
        )
        stalled = (
            active_run_dir is not None
            and prog["completed"] <= idx
            and now - last_activity_at >= effective_stall_timeout_s
        )
        app_dead_stall = False
        if (
            use_plugin_recover
            and launch_acked
            and active_run_dir is not None
            and not prog["finished"]
            and not stalled
            and not early_hang_timed_out
            and not fatal_timed_out
            and (now - last_activity_at) >= min(early_hang_grace_s, effective_stall_timeout_s)
        ):
            app_dead_stall = _is_plugin_app_dead(host, port, timeout)
        total_wait_timed_out = (now - wait_started_at) >= max_total_wait_s
        if (
            (run_started_at is not None and now - run_started_at >= timeout_nro_s)
            or stalled
            or app_dead_stall
            or (gated_run and prog["finished"] and fatal_reason)
            or fatal_timed_out
            or early_hang_timed_out
            or total_wait_timed_out
        ):
            hanging_remote = lista[idx] if lista else ""
            spec = by_remote.get(hanging_remote)
            hang_reason = fatal_reason or early_hang_reason
            if total_wait_timed_out and not hang_reason:
                hang_reason = f"max_wait_{int(max_total_wait_s)}s"
            if app_dead_stall and not hang_reason:
                hang_reason = "app_terminada_sin_done"
            if stalled and not hang_reason:
                hang_reason = "sin_crecimiento_run"
            early_hang_run_dir = found_run_dir or early_hang_run_dir
            elapsed = now - (
                last_activity_at
                if stalled
                else (run_started_at if run_started_at is not None else wait_started_at)
            )
            method = "kill_cmd" if kill_cmd else ("plugin_recover" if use_plugin_recover else "none")
            if idx not in pending_hangs:
                pending_hangs[idx] = {
                    "idx": idx,
                    "remote": hanging_remote,
                    "build_id": spec.build_id if spec else None,
                    "method": method,
                    "recovered": False,
                    **({"reason": hang_reason} if hang_reason else {}),
                }
            elif hang_reason and "reason" not in pending_hangs[idx]:
                pending_hangs[idx]["reason"] = hang_reason
            reason_tag = f" ({hang_reason})" if hang_reason else ""
            print(
                f"CUELGUE detectado{reason_tag} tras {int(elapsed)}s de espera en {hanging_remote}",
                file=sys.stderr,
            )

            if total_wait_timed_out:
                if spec is not None:
                    confirmed_hung_builds.add(spec.build_id)
                print(
                    f"Limite de tiempo total de espera agotado ({int(max_total_wait_s)}s).",
                    file=sys.stderr,
                )
                return {
                    "finished": False,
                    **({"recover_failure": "Recover fallido: limite total de espera agotado"} if gated_run else {}),
                    "hung_builds": _unresolved_hung(),
                    "recovered_builds": sorted(recovered_builds),
                    "recoveries": recoveries,
                    "progress": prog,
                    "seen_sessions": _seen_sessions_map(),
                }

            if kill_cmd or use_plugin_recover:
                attempts_for_idx = recover_attempts_by_idx.get(idx, 0)
                if (
                    attempts_for_idx >= max_recover_per_nro
                    or total_recover_attempts >= max_recover_total
                    or recover_time_spent >= max_recover_time_s
                ):
                    if spec is not None:
                        confirmed_hung_builds.add(spec.build_id)
                    print(
                        "Limite de reintentos o tiempo de recuperacion agotado "
                        f"(nro={attempts_for_idx}/{max_recover_per_nro}, "
                        f"total={total_recover_attempts}/{max_recover_total}, "
                        f"t={recover_time_spent:.1f}/{max_recover_time_s:.1f}s).",
                        file=sys.stderr,
                    )
                    return {
                        "finished": False,
                        **({"recover_failure": "Recover fallido: limite de recuperacion agotado"} if gated_run else {}),
                        "hung_builds": _unresolved_hung(),
                        "recovered_builds": sorted(recovered_builds),
                        "recoveries": recoveries,
                        "progress": prog,
                        "seen_sessions": _seen_sessions_map(),
                    }

            if kill_cmd:
                recover_attempts_by_idx[idx] = recover_attempts_by_idx.get(idx, 0) + 1
                total_recover_attempts += 1
                _run_kill_hook(kill_cmd, spec, meta["tanda"])
                after_recover = time.monotonic()
                recover_time_spent += max(0.0, after_recover - now)
                run_started_at = after_recover
                fatal_seen_at = None
                early_hang_seen_at = None
                early_hang_reason = None
                if early_hang_run_dir:
                    handled_run_dirs.add(early_hang_run_dir)
                    if spec is not None:
                        known_sessions.setdefault(spec.build_id, set()).add(
                            posixpath.basename(early_hang_run_dir)
                        )
                    early_hang_run_dir = None
                    early_hang_logged = None
            elif use_plugin_recover:
                app_dead_now = app_dead_stall or _is_plugin_app_dead(host, port, timeout)
                if (
                    found_sizes is not None
                    and not app_dead_now
                    and (
                        run_grew_this_poll
                        or (
                            not early_hang_timed_out
                            and not fatal_timed_out
                            and (now - last_activity_at) < effective_stall_timeout_s
                        )
                    )
                ):
                    print(
                        f"Run {found_run_dir or active_run_dir} sigue escribiendo; se pospone recover.",
                        file=sys.stderr,
                    )
                    time.sleep(min(poll_interval_s, 1.0))
                    continue
                recover_attempts_by_idx[idx] = recover_attempts_by_idx.get(idx, 0) + 1
                total_recover_attempts += 1
                if _run_plugin_recover(
                    host=host,
                    port=port,
                    timeout=timeout,
                    recover_seq=recover_seq,
                    build_ids=[s.build_id for s in specs],
                    known_sessions=known_sessions,
                ):
                    if gated_run or meta.get("restore_save") or (expected <= 1 and hang_reason):
                        ev = pending_hangs.pop(idx)
                        ev["recovered"] = True
                        recoveries.append(ev)
                        if ev.get("build_id"):
                            recovered_builds.add(ev["build_id"])
                            confirmed_hung_builds.add(ev["build_id"])
                        return {
                            "finished": True,
                            "hung_builds": _unresolved_hung(),
                            "recovered_builds": sorted(recovered_builds),
                            "recoveries": recoveries,
                            "progress": prog,
                            "seen_sessions": _seen_sessions_map(),
                        }
                    after_recover = time.monotonic()
                    recover_time_spent += max(0.0, after_recover - now)
                    run_started_at = after_recover
                    last_activity_at = after_recover
                    active_run_dir = None
                    active_sizes = {}
                    fatal_seen_at = None
                    early_hang_seen_at = None
                    early_hang_reason = None
                    if early_hang_run_dir:
                        handled_run_dirs.add(early_hang_run_dir)
                        if spec is not None:
                            known_sessions.setdefault(spec.build_id, set()).add(
                                posixpath.basename(early_hang_run_dir)
                            )
                        early_hang_run_dir = None
                        early_hang_logged = None
                else:
                    return {
                        "finished": False,
                        "recover_failure": "Recover fallido: el lanzador o el plugin no responde listo tras recuperar",
                        "hung_builds": _unresolved_hung(),
                        "recovered_builds": sorted(recovered_builds),
                        "recoveries": recoveries,
                        "progress": prog,
                        "seen_sessions": _seen_sessions_map(),
                    }
            else:
                print(
                    "Sin --kill-cmd: se detiene la espera. Reinicia la consola o pasa --kill-cmd.",
                    file=sys.stderr,
                )
                return {
                    "finished": False,
                    "hung_builds": _unresolved_hung(),
                    "recovered_builds": sorted(recovered_builds),
                    "recoveries": recoveries,
                    "progress": prog,
                    "seen_sessions": _seen_sessions_map(),
                }

        sleep_s = poll_interval_s
        if run_started_at is not None:
            sleep_s = min(sleep_s, run_started_at + timeout_nro_s - time.monotonic())
        if active_run_dir is not None and prog["completed"] <= idx and not stalled:
            sleep_s = min(sleep_s, effective_stall_timeout_s - (now - last_activity_at))
        if early_hang_seen_at is not None:
            rem_early = min(timeout_nro_s, active_early_grace_s) - (now - early_hang_seen_at)
            if rem_early > 0:
                sleep_s = min(sleep_s, rem_early)
        if fatal_seen_at is not None:
            rem_fatal = min(timeout_nro_s, FATAL_HANG_GRACE_S) - (now - fatal_seen_at)
            if rem_fatal > 0:
                sleep_s = min(sleep_s, rem_fatal)
        if not launch_acked:
            rem_launch = LAUNCH_ACK_TIMEOUT_S - (now - wait_started_at)
            if rem_launch > 0:
                sleep_s = min(sleep_s, rem_launch)
        time.sleep(max(0.0, sleep_s))


def _parse_run_indices(raw: str | None, flag_name: str) -> list[int]:
    """Parsea indices 1-based separados por coma (ej. '3,4')."""
    if raw is None or not str(raw).strip():
        return []
    out: list[int] = []
    seen: set[int] = set()
    for part in str(raw).split(","):
        tok = part.strip()
        if not tok:
            raise ValueError(f"{flag_name} invalido (elemento vacio): {raw!r}")
        try:
            idx = int(tok)
        except ValueError as exc:
            raise ValueError(f"{flag_name} invalido (no entero {tok!r}): {raw!r}") from exc
        if idx < 1:
            raise ValueError(f"{flag_name} requiere indices >= 1 (recibido {idx})")
        if idx not in seen:
            seen.add(idx)
            out.append(idx)
    return out


def parse_cold_vkpc_runs(raw: str | None) -> list[int]:
    """Parsea indices 1-based separados por coma para --cold-vkpc-runs (ej. '3,4')."""
    return _parse_run_indices(raw, "--cold-vkpc-runs")


def parse_walk_runs(raw: str | None) -> list[int]:
    """Parsea indices 1-based separados por coma para --walk-runs (ej. '3,4')."""
    return _parse_run_indices(raw, "--walk-runs")


def _find_remote_vkpc_files(
    sw2,
    ftp: ftplib.FTP,
    root: str = REMOTE_SHADER_CACHE_ROOT,
) -> list[tuple[str, int | None]]:
    """Localiza recursivamente ficheros llamados exactamente 'vkpc.bin' bajo root."""
    found: list[tuple[str, int | None]] = []

    def _walk(remote_dir: str) -> None:
        try:
            entries = sw2.directory_entries(ftp, remote_dir)
        except ftplib.error_perm:
            return
        for entry in sorted(entries, key=lambda e: e["name"]):
            name = entry["name"]
            child = posixpath.join(remote_dir, name)
            if entry.get("directory"):
                _walk(child)
            elif name == "vkpc.bin":
                size = entry.get("bytes")
                if size is None:
                    try:
                        size = sw2.ftp_size(ftp, child)
                    except Exception:
                        size = None
                found.append((child, int(size) if size is not None else None))

    _walk(root)
    return found


def _ftp_rename_no_overwrite(sw2, ftp: ftplib.FTP, src: str, dst: str) -> None:
    """Renombra src -> dst con RNFR/RNTO sin pisar un destino existente."""
    dst_dir = posixpath.dirname(dst)
    dst_name = posixpath.basename(dst)
    existing = set(sw2.list_entries(ftp, dst_dir))
    if dst_name in existing:
        raise RuntimeError(f"Destino ya existe en FTP (no se sobrescribe): {dst}")
    sw2.cwd_components(ftp, posixpath.dirname(src))
    ftp.rename(posixpath.basename(src), dst)


def _cold_vkpc_orig_dir(tanda_tag: str) -> str:
    return f"{REMOTE_SHADER_CACHE_ROOT}.orig-{tanda_tag}"


def _verify_cold_vkpc_source(host: str, port: int, timeout: float) -> list[tuple[str, int]]:
    """Verifica antes de correr que existe /me1/t8-cache con algun vkpc.bin."""
    sw2 = load_sw2_ftp()
    with sw2.ftp_connect(host, port, timeout) as ftp:
        try:
            sw2.directory_entries(ftp, REMOTE_SHADER_CACHE_ROOT)
        except ftplib.error_perm as exc:
            raise RuntimeError(
                f"Cold VKPC: no existe la carpeta {REMOTE_SHADER_CACHE_ROOT} en la consola ({exc})"
            ) from exc
        found = _find_remote_vkpc_files(sw2, ftp, REMOTE_SHADER_CACHE_ROOT)
    valid = [(path, int(size)) for path, size in found if size is not None]
    if not valid:
        raise RuntimeError(
            f"Cold VKPC: {REMOTE_SHADER_CACHE_ROOT} no contiene ningun vkpc.bin; abortando."
        )
    return valid


def _cold_vkpc_stash_orig(
    host: str,
    port: int,
    timeout: float,
    tanda_tag: str,
) -> list[dict]:
    """Verifica vkpc.bin en /me1/t8-cache, guarda tamanos y aparta la carpeta a /me1/t8-cache.orig-<tanda>."""
    sw2 = load_sw2_ftp()
    records: list[dict] = []
    orig_dir = _cold_vkpc_orig_dir(tanda_tag)
    with sw2.ftp_connect(host, port, timeout) as ftp:
        try:
            sw2.directory_entries(ftp, REMOTE_SHADER_CACHE_ROOT)
        except ftplib.error_perm as exc:
            raise RuntimeError(
                f"Cold VKPC: no existe la carpeta {REMOTE_SHADER_CACHE_ROOT} en la consola ({exc})"
            ) from exc
        found = _find_remote_vkpc_files(sw2, ftp, REMOTE_SHADER_CACHE_ROOT)
        for remote_path, size in found:
            orig_size = size if size is not None else sw2.ftp_size(ftp, remote_path)
            records.append(
                {
                    "path": remote_path,
                    "orig_size": int(orig_size),
                }
            )
        if not records:
            raise RuntimeError(
                f"Cold VKPC: {REMOTE_SHADER_CACHE_ROOT} no contiene ningun vkpc.bin; abortando."
            )
        _ftp_rename_no_overwrite(sw2, ftp, REMOTE_SHADER_CACHE_ROOT, orig_dir)
        print(f"Cold VKPC: {REMOTE_SHADER_CACHE_ROOT} -> {orig_dir} ({len(records)} vkpc.bin)")
    return records


def _cold_vkpc_stash_generated(
    host: str,
    port: int,
    timeout: float,
    cold_idx: int,
    tanda_tag: str,
) -> str | None:
    """Aparta la carpeta /me1/t8-cache recien generada a /me1/t8-cache.cold-<idx>-<tanda> sin pisar."""
    sw2 = load_sw2_ftp()
    parent_dir = posixpath.dirname(REMOTE_SHADER_CACHE_ROOT)
    cache_name = posixpath.basename(REMOTE_SHADER_CACHE_ROOT)
    with sw2.ftp_connect(host, port, timeout) as ftp:
        parent_entries = set(sw2.list_entries(ftp, parent_dir))
        if cache_name not in parent_entries:
            return None
        orig_name = posixpath.basename(_cold_vkpc_orig_dir(tanda_tag))
        base_dst = f"{REMOTE_SHADER_CACHE_ROOT}.cold-{cold_idx}-{tanda_tag}"
        dst = base_dst
        suffix = 1
        while posixpath.basename(dst) in parent_entries or posixpath.basename(dst) == orig_name:
            dst = f"{base_dst}-{suffix}"
            suffix += 1
        _ftp_rename_no_overwrite(sw2, ftp, REMOTE_SHADER_CACHE_ROOT, dst)
        print(f"Cold VKPC: apartado generado {REMOTE_SHADER_CACHE_ROOT} -> {dst}")
        return dst


def _cold_vkpc_restore_orig(
    host: str,
    port: int,
    timeout: float,
    records: list[dict],
    active_cold_idx: int | None,
    tanda_tag: str,
) -> None:
    """Aparta el ultimo /me1/t8-cache generado y restaura /me1/t8-cache.orig-<tanda> verificando vkpc.bin."""
    if active_cold_idx is not None:
        _cold_vkpc_stash_generated(host, port, timeout, active_cold_idx, tanda_tag)
    orig_dir = _cold_vkpc_orig_dir(tanda_tag)
    sw2 = load_sw2_ftp()
    with sw2.ftp_connect(host, port, timeout) as ftp:
        _ftp_rename_no_overwrite(sw2, ftp, orig_dir, REMOTE_SHADER_CACHE_ROOT)
        for rec in records:
            remote_path = rec["path"]
            expected_size = int(rec["orig_size"])
            restored_size = sw2.ftp_size(ftp, remote_path)
            if restored_size != expected_size:
                raise RuntimeError(
                    f"Cold VKPC: tamano restaurado no coincide en {remote_path}: "
                    f"esperado={expected_size}, actual={restored_size}"
                )
            print(f"Cold VKPC: restaurado {orig_dir} -> {REMOTE_SHADER_CACHE_ROOT} ({remote_path}: {restored_size} B OK)")


def _effective_run_ms_from_dir(run_dir: Path) -> float | None:
    """Calcula ms/pub efectivo de un run (ventana alineada o fallback de analyze_single_run)."""
    aligned = compute_fps_aligned_window(run_dir / "fps.jsonl")
    if aligned["ms_pub"] is not None:
        return aligned["ms_pub"]
    return analyze_single_run(run_dir).ms_pub


def _download_session_to_dir(
    out_dir: Path,
    build_id: str,
    session: str,
    host: str,
    port: int,
    timeout: float,
) -> Path:
    """Descarga una sesion concreta de /me1/runs/<build>/<session> si aun no esta en disco."""
    run_dir = out_dir / build_id / session
    if not run_dir.is_dir():
        run_sw2_ftp(
            ["get", REMOTE_RUNS_ROOT, str(out_dir), "--build", build_id, "--session", session],
            host,
            port,
            timeout,
        )
    return run_dir


def _is_only_revisar_imagen(img_lbl: str) -> bool:
    """Devuelve True si img_lbl solo contiene avisos de revision (REVISAR_* o distinta del control)."""
    if img_lbl.startswith("REVISAR_"):
        return True
    if not img_lbl.startswith("REVISAR IMAGEN [") or not img_lbl.endswith("]"):
        return False
    inner = img_lbl[len("REVISAR IMAGEN ["):-1]
    parts = [p.strip() for p in inner.split(";") if p.strip()]
    return bool(parts) and all(("REVISAR_" in p or "distinta del control" in p) for p in parts)


def _is_image_review_label(img_lbl: str) -> bool:
    """Devuelve True si la etiqueta de imagen pide revision manual (REVISAR_*)."""
    return "REVISAR_" in img_lbl or img_lbl.startswith("REVISAR")


def _check_p_smoke_and_image(
    p_run_dir: Path,
    c_run_dir: Path | None,
    forced_hang: bool = False,
) -> tuple[bool, str, str]:
    """Comprueba la primera pasada de P como humo: arranque e imagen (para si negra, congelada, sin capturas o fallo grave)."""
    if forced_hang:
        return False, "HUMO_P_CUELGUE", "CUELGUE"
    p_metrics = analyze_single_run(p_run_dir, forced_hang=False)
    if not p_metrics.arranca:
        return False, f"HUMO_P_CUELGUE ({p_metrics.reason})", "CUELGUE"
    cand_ppms = find_ppm_captures(p_run_dir)
    if not cand_ppms:
        return False, "HUMO_P_IMAGEN_FAIL (SIN_CAPTURAS)", "SIN_CAPTURAS"
    ctrl_ppms = find_ppm_captures(c_run_dir) if c_run_dir is not None and c_run_dir.is_dir() else {}
    img_lbl, img_bad, _ = _judge_images(ctrl_ppms, cand_ppms, is_control=False)
    if img_bad and not _is_only_revisar_imagen(img_lbl):
        return False, f"HUMO_P_IMAGEN_FAIL ({img_lbl})", img_lbl
    if _is_image_review_label(img_lbl):
        return True, "REVISAR_CAPTURAS", img_lbl
    return True, "OK", img_lbl


def _run_completed_substantial_measurement(
    host: str,
    port: int,
    timeout: float,
    build_id: str | None,
    session_ids: list[str],
) -> bool:
    """Devuelve True si el run ya registro una medicion sustancial (fps.jsonl>=30 o _exit con >=15 lineas)."""
    if not build_id or not session_ids:
        return False
    latest_sid = session_ids[-1]
    run_dir = f"{REMOTE_RUNS_ROOT}/{build_id}/{latest_sid}"
    sw2 = load_sw2_ftp()
    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            fps_text = _fetch_remote_text(ftp, f"{run_dir}/fps.jsonl")
            terminal_text = _fetch_remote_text(ftp, f"{run_dir}/terminal.log")
    except (ftplib.Error, OSError, EOFError, RuntimeError):
        return False
    fps_lines = sum(1 for ln in fps_text.splitlines() if ln.strip())
    if fps_lines >= 30:
        return True
    if fps_lines >= 15 and "event=_exit" in terminal_text:
        return True
    return False


def ejecutar_con_restore(
    meta: dict,
    specs: list[NroSpec],
    out_dir: Path,
    host: str,
    port: int,
    timeout: float,
    poll_interval_s: float = POLL_INTERVAL_S,
    timeout_run_s: float = DEFAULT_TIMEOUT_NRO_S,
    kill_cmd: str | None = None,
    use_plugin_recover: bool = False,
    recover_seq: str = plugin_ctl.DEFAULT_RECOVER_SEQ,
    early_hang_grace_s: float = EARLY_HANG_GRACE_S,
    max_recover_per_nro: int = DEFAULT_MAX_RECOVER_PER_NRO,
    max_recover_total: int = DEFAULT_MAX_RECOVER_TOTAL,
    max_recover_time_s: float = DEFAULT_MAX_RECOVER_TIME_S,
    restore_save: bool = True,
    savedata_dir: Path | None = None,
    cold_vkpc_runs: list[int] | set[int] | tuple[int, ...] | None = None,
    walk_runs: list[int] | set[int] | tuple[int, ...] | None = None,
    eden_pan: bool = False,
    stall_timeout_s: float = STALL_TIMEOUT_S,
    expect_specs: list[tuple[str, float, float]] | None = None,
    stop_on_first_p_fail: bool = True,
) -> dict:
    """Restaura savedata antes de cada run y lanza cada entrada de lista.txt por separado."""
    savedata_override = (
        Path(savedata_dir)
        if savedata_dir is not None
        else (Path(meta["savedata_dir"]) if meta.get("savedata_dir") else None)
    )
    orig_backup_ok = (
        meta.get("savedata_backup", {}).get("status") == "ok"
        and bool(meta.get("savedata_backup", {}).get("backup_dir"))
    )
    orig_backup_dir = Path(meta["savedata_backup"]["backup_dir"]) if orig_backup_ok else None
    if savedata_override is not None:
        do_restore_save = True
        per_run_save_dir = savedata_override
    else:
        do_restore_save = restore_save and orig_backup_ok
        per_run_save_dir = orig_backup_dir
    savedata_clean = bool(
        meta.get("savedata_clean")
        and (savedata_dir is None or str(savedata_dir) == str(meta.get("savedata_dir") or ""))
    )
    tmp_dir = out_dir / ".tanda-tmp"
    lista: list[str] = meta["lista"]
    by_remote = {s.remote_path: s for s in specs}
    hung_builds: set[str] = set()
    recovered_builds: set[str] = set()
    recoveries: list[dict] = []
    last_progress: dict = {"completed": 0, "finished": False, "run_lines": [], "estado": ""}
    live_pre_sessions: dict[str, set[str]] = {
        bid: set(sids) for bid, sids in meta.get("pre_sessions", {}).items()
    }
    remaining_recover_total = max_recover_total
    cold_set = set(cold_vkpc_runs or meta.get("cold_vkpc_runs") or ())
    if cold_set:
        _verify_cold_vkpc_source(host, port, timeout)
        meta["cold_vkpc_runs"] = sorted(cold_set)
    walk_set = set(walk_runs or meta.get("walk_runs") or ())
    if walk_set:
        meta["walk_runs"] = sorted(walk_set)
    use_eden_pan = bool(eden_pan or meta.get("eden_pan"))
    if use_eden_pan and walk_set:
        raise ValueError("--eden-pan es incompatible con --walk-runs")
    if use_eden_pan:
        meta["eden_pan"] = True
    tanda_tag = _sanitize_archive_tag(meta["tanda"])
    vkpc_records: list[dict] = []
    vkpc_stashed = False
    active_cold_idx: int | None = None
    run_sessions: list[dict] = []
    retried_startup_runs: list[dict] = list(meta.get("retried_startup_runs", []))
    startup_retried_indices: set[int] = set()
    unexpected_runs: list[dict] = list(meta.get("unexpected_runs", []))
    expect_checked_lines: set[str] = set()
    expect_failed_lines: set[str] = set()
    cand_remotes = {s.remote_path for s in specs if not s.is_control}
    ctrl_spec = next((s for s in specs if s.is_control), None)
    first_p_checked = False
    early_stop_reason: str | None = None
    all_build_ids = list(dict.fromkeys(s.build_id for s in specs))
    max_pass_attempts = max(len(lista) * 3, len(lista) + 4)

    with tanda_log_context(out_dir / "tanda.log"):
        try:
            pass_idx = 0
            attempt_count = 0
            while pass_idx < len(lista):
                idx = pass_idx + 1
                line = lista[pass_idx]
                attempt_count += 1
                if attempt_count > max_pass_attempts:
                    raise RuntimeError(
                        f"Demasiados reintentos por desfase de build_id ({attempt_count - 1}/{max_pass_attempts})"
                    )
                if line in expect_failed_lines:
                    print(f"=== Run {idx}/{len(lista)}: {line} (OMITIDO por EXPECT_FAIL previo) ===")
                    pass_idx += 1
                    continue
                print(f"=== Run {idx}/{len(lista)}: {line} ===")
                write_tanda_state(
                    out_dir,
                    tanda_name=meta["tanda"],
                    pid=os.getpid(),
                    status="running",
                    current_pass=idx,
                    total_passes=len(lista),
                    current_nro=line,
                )
                manual_run_res = ensure_no_manual_mode(host, port, timeout, context=f"run {idx}/{len(lista)}")
                if manual_run_res.get("expired"):
                    meta.setdefault("manual_flag_warnings", []).append({
                        "context": f"run {idx}/{len(lista)}",
                        "age_s": manual_run_res["age_s"],
                        "source": manual_run_res["source"],
                    })
                if idx in cold_set:
                    if not vkpc_stashed:
                        vkpc_records = _cold_vkpc_stash_orig(host, port, timeout, tanda_tag)
                        vkpc_stashed = True
                    active_cold_idx = idx
                elif vkpc_stashed:
                    _cold_vkpc_restore_orig(host, port, timeout, vkpc_records, active_cold_idx, tanda_tag)
                    vkpc_stashed = False
                    active_cold_idx = None
                if do_restore_save and per_run_save_dir is not None:
                    if pass_idx == 0 and savedata_clean:
                        print("Savedata ya verificado/restaurado antes de pasada 1; omitiendo duplicado.")
                    else:
                        restore_savedata(per_run_save_dir, host, port, timeout)
                    savedata_clean = False
                _set_walk_flag(idx in walk_set, host=host, port=port, timeout=timeout)
                if use_eden_pan:
                    _set_eden_pan_flag(True, host=host, port=port, timeout=timeout)
                _ensure_go_flag_deleted(
                    host,
                    port,
                    timeout,
                    log_if_deleted=True,
                    reason=f"sobrante antes de pasada {idx}/{len(lista)}",
                )
                launch_ack_timeout_s = LAUNCH_ACK_TIMEOUT_S
                if use_plugin_recover:
                    # T5887: en cada pasada (1/N, 2/N, ...), kill-app (si app=1) -> esperar app=0
                    # -> subir lista.txt, estado.txt, resumen.txt y go.flag -> recover-launcher.
                    def _upload_pass_files() -> bool:
                        _upload_tanda_run_files(
                            tmp_dir,
                            [line],
                            meta["tanda"],
                            host,
                            port,
                            timeout,
                            send_go_flag=True,
                            go_extra=f"run={idx}/{len(lista)}",
                        )
                        return True

                    if not _run_plugin_recover(
                        host=host,
                        port=port,
                        timeout=timeout,
                        recover_seq=recover_seq,
                        build_ids=all_build_ids,
                        known_sessions=live_pre_sessions,
                        before_recover=_upload_pass_files,
                    ):
                        _cleanup_go_flag_best_effort(
                            host,
                            port,
                            timeout,
                            reason=f"fallo recover antes de pasada {idx}/{len(lista)}",
                        )
                        print(
                            f"LANZADOR_NO_ACTIVO: _run_plugin_recover fallo antes de pasada {idx}/{len(lista)}; "
                            f"{REMOTE_GO_FLAG} borrado.",
                            file=sys.stderr,
                        )
                        meta["run_sessions"] = run_sessions
                        meta["unexpected_runs"] = unexpected_runs
                        meta["launcher_not_active"] = True
                        meta["recover_failure"] = "LANZADOR_NO_ACTIVO"
                        return {
                            "finished": False,
                            "launcher_not_active": True,
                            "hung_builds": sorted(hung_builds),
                            "recovered_builds": sorted(recovered_builds),
                            "recoveries": recoveries,
                            "run_sessions": run_sessions,
                            "progress": last_progress,
                            "expect_failed": bool(expect_failed_lines),
                        }
                else:
                    _upload_tanda_run_files(
                        tmp_dir,
                        [line],
                        meta["tanda"],
                        host,
                        port,
                        timeout,
                        send_go_flag=True,
                        go_extra=f"run={idx}/{len(lista)}",
                    )
                sub_meta = {
                    **meta,
                    "lista": [line],
                    "defer_per_run": True,
                    "pre_sessions": {bid: sorted(sids) for bid, sids in live_pre_sessions.items()},
                }
                wait_res = esperar(
                    meta=sub_meta,
                    specs=specs,
                    host=host,
                    port=port,
                    timeout=timeout,
                    poll_interval_s=poll_interval_s,
                    timeout_nro_s=timeout_run_s,
                    stall_timeout_s=stall_timeout_s,
                    kill_cmd=kill_cmd,
                    use_plugin_recover=use_plugin_recover,
                    recover_seq=recover_seq,
                    early_hang_grace_s=early_hang_grace_s,
                    max_recover_per_nro=max_recover_per_nro,
                    max_recover_total=max(0, remaining_recover_total),
                    max_recover_time_s=max_recover_time_s,
                    launch_ack_timeout_s=launch_ack_timeout_s,
                )
                new_by_bid: dict[str, list[str]] = {}
                new_sids: list[str] = []
                for bid, sids in wait_res.get("seen_sessions", {}).items():
                    prev_sids = live_pre_sessions.setdefault(bid, set())
                    added = [sid for sid in sids if sid not in prev_sids]
                    if added:
                        new_by_bid[bid] = sorted(added)
                        new_sids.extend(added)
                    prev_sids.update(sids)

                expected_bid = by_remote[line].build_id if line in by_remote else None
                expected_new = new_by_bid.get(expected_bid, []) if expected_bid else list(new_sids)
                other_new = {
                    bid: sids for bid, sids in new_by_bid.items() if expected_bid is None or bid != expected_bid
                }
                for o_bid, o_sids in other_new.items():
                    for o_sid in o_sids:
                        unexpected_runs.append({
                            "build_id": o_bid,
                            "run": o_sid,
                            "hora": time.strftime("%Y-%m-%d %H:%M:%S"),
                            "remote": f"{REMOTE_RUNS_ROOT}/{o_bid}/{o_sid}",
                            "expected_build_id": expected_bid,
                            "expected_remote": line,
                        })

                run_recs = wait_res.get("recoveries", [])
                remaining_recover_total = max(0, remaining_recover_total - len(run_recs))
                last_progress = wait_res.get("progress", last_progress)

                if (
                    wait_res.get("finished")
                    and run_recs
                    and not (last_progress or {}).get("finished")
                    and pass_idx not in startup_retried_indices
                ):
                    if _run_completed_substantial_measurement(
                        host, port, timeout, expected_bid, sorted(expected_new)
                    ):
                        print(
                            f"PASADA {idx}/{len(lista)}: se acepta {expected_bid or 'unknown'} "
                            f"{','.join(sorted(expected_new)) or 'sin_run'} pese a aviso "
                            f"({run_recs[-1].get('reason', 'desconocido')}) porque ya completo "
                            "una medicion sustancial."
                        )
                    else:
                        startup_retried_indices.add(pass_idx)
                        retried_startup_runs.append({
                            "run_index": idx,
                            "remote": line,
                            "build_id": expected_bid,
                            "sessions": sorted(expected_new),
                            "recoveries": [{**rec, "run_index": idx} for rec in run_recs],
                        })
                        _cleanup_go_flag_best_effort(host, port, timeout, reason="antes de REINTENTO_PASADA")
                        print(
                            f"REINTENTO_PASADA {idx}/{len(lista)}: falso cuelgue en el arranque "
                            f"({expected_bid or 'unknown'} {','.join(sorted(expected_new)) or 'sin_run'}); "
                            "se relanza y espera la segunda pasada."
                        )
                        continue

                sorted_expected_new = sorted(expected_new)
                double_session_info: dict | None = None
                if len(sorted_expected_new) > 1:
                    kept_sid = sorted_expected_new[-1]
                    discarded_sids = sorted_expected_new[:-1]
                    print(
                        f"AVISO DOBLE_SESION pasada {idx}/{len(lista)}: se detectaron "
                        f"{len(sorted_expected_new)} sesiones en un mismo intento "
                        f"({','.join(sorted_expected_new)}); se conserva solo {kept_sid} "
                        f"y se descartan {','.join(discarded_sids)}.",
                        file=sys.stderr,
                    )
                    meta.setdefault("double_session_warnings", []).append({
                        "run_index": idx,
                        "remote": line,
                        "kept": kept_sid,
                        "discarded": discarded_sids,
                    })
                    double_session_info = {
                        "double_session": True,
                        "discarded_sessions": discarded_sids,
                    }
                    sorted_expected_new = [kept_sid]

                hung_builds.update(wait_res.get("hung_builds", []))
                recovered_builds.update(wait_res.get("recovered_builds", []))
                for rec in run_recs:
                    recoveries.append({**rec, "run_index": idx})

                if not wait_res.get("finished"):
                    run_sessions.append({
                        "run_index": idx,
                        "remote": line,
                        "sessions": sorted_expected_new,
                        **(double_session_info or {}),
                    })
                    meta["run_sessions"] = run_sessions
                    meta["unexpected_runs"] = unexpected_runs
                    if wait_res.get("launcher_not_active"):
                        meta["launcher_not_active"] = True
                    if reason := wait_res.get("recover_failure"):
                        meta["recover_failure"] = reason
                        if not wait_res.get("launcher_not_active"):
                            meta["invalid_runs"] = [
                                {"run_index": run_idx, "remote": remote, "estado": "NO_VALIDO", "motivo": reason}
                                for run_idx, remote in enumerate(lista[idx:], idx + 1)
                            ]
                    return {
                        "finished": False,
                        **({"launcher_not_active": True} if wait_res.get("launcher_not_active") else {}),
                        "hung_builds": sorted(hung_builds),
                        "recovered_builds": sorted(recovered_builds),
                        "recoveries": recoveries,
                        "run_sessions": run_sessions,
                        "progress": last_progress,
                        "expect_failed": bool(expect_failed_lines),
                    }

                if expected_bid and not expected_new and other_new:
                    other_desc = ", ".join(f"{ob}:{','.join(osids)}" for ob, osids in sorted(other_new.items()))
                    print(
                        f"AVISO DESFASE pasada {idx}/{len(lista)}: se esperaba {expected_bid} ({line}) "
                        f"pero arranco {other_desc}; se apunta con build_id real y se repite la pasada."
                    )
                    continue

                run_sessions.append({
                    "run_index": idx,
                    "remote": line,
                    "sessions": sorted_expected_new,
                    **(double_session_info or {}),
                })
                build_id = expected_bid or "unknown"
                run_lbl = sorted_expected_new[-1] if sorted_expected_new else "sin_run"
                print(f"PASADA {idx}/{len(lista)} COMPLETADA {build_id} {run_lbl}")
                if active_cold_idx == idx:
                    _cold_vkpc_stash_generated(host, port, timeout, idx, tanda_tag)
                    active_cold_idx = None
                if expect_specs and line not in expect_checked_lines:
                    expect_checked_lines.add(line)
                    telem_path = None
                    for sid in sorted_expected_new:
                        run_sw2_ftp(
                            ["get", REMOTE_RUNS_ROOT, str(out_dir), "--build", build_id, "--session", sid],
                            host, port, timeout,
                        )
                        cand_telem = out_dir / build_id / sid / "t8-telemetry.log"
                        if cand_telem.is_file():
                            telem_path = cand_telem
                            break
                    ok_exp, exp_msgs = check_expect_telemetry(telem_path, expect_specs)
                    if not ok_exp:
                        for msg in exp_msgs:
                            print(f"EXPECT_FAIL ({line}): {msg}")
                        expect_failed_lines.add(line)
                if stop_on_first_p_fail and line in cand_remotes and not first_p_checked:
                    first_p_checked = True
                    if build_id in hung_builds:
                        early_stop_reason = f"HUMO_P_CUELGUE ({build_id} {run_lbl})"
                        print(f"PARADA HUMO P: {early_stop_reason}; no se miden mas pasadas.")
                        break
                    if sorted_expected_new:
                        p_sid = sorted_expected_new[-1]
                        p_run_dir = _download_session_to_dir(out_dir, build_id, p_sid, host, port, timeout)
                        c_run_dir: Path | None = None
                        if ctrl_spec is not None:
                            for prev_rs in reversed(run_sessions):
                                if prev_rs.get("remote") == ctrl_spec.remote_path and prev_rs.get("sessions"):
                                    c_sid = prev_rs["sessions"][-1]
                                    c_run_dir = _download_session_to_dir(
                                        out_dir, ctrl_spec.build_id, c_sid, host, port, timeout
                                    )
                                    break
                        if p_run_dir.is_dir():
                            smoke_ok, smoke_reason, img_lbl = _check_p_smoke_and_image(p_run_dir, c_run_dir)
                            if not smoke_ok:
                                early_stop_reason = smoke_reason
                                print(
                                    f"PARADA HUMO P ({build_id} {p_sid}): {smoke_reason} "
                                    f"[imagen={img_lbl}]; no se miden mas pasadas."
                                )
                                break
                pass_idx += 1
        finally:
            _cleanup_go_flag_best_effort(
                host,
                port,
                timeout,
                reason="fin/interrupcion de pasada",
            )
            if use_eden_pan:
                _set_eden_pan_flag(False, host=host, port=port, timeout=timeout)
            if vkpc_stashed:
                try:
                    _cold_vkpc_restore_orig(host, port, timeout, vkpc_records, active_cold_idx, tanda_tag)
                except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
                    if not meta.get("recover_failure"):
                        raise
                    print(f"AVISO: restauracion de cache incompleta tras fallo de recover: {exc}", file=sys.stderr)
            if do_restore_save and per_run_save_dir is not None:
                try:
                    restore_savedata(per_run_save_dir, host, port, timeout)
                except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
                    if not meta.get("recover_failure"):
                        raise
                    print(f"AVISO: restauracion final de savedata incompleta tras fallo de recover: {exc}", file=sys.stderr)
            if do_restore_save or orig_backup_ok:
                try:
                    restore_missing_user_save_slots(host, port, timeout)
                except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
                    if not meta.get("recover_failure"):
                        raise
                    print(f"AVISO: restauracion de ranuras de usuario incompleta tras fallo de recover: {exc}", file=sys.stderr)

    meta["run_sessions"] = run_sessions
    meta["unexpected_runs"] = unexpected_runs
    if early_stop_reason:
        meta["early_stop_reason"] = early_stop_reason
    if retried_startup_runs:
        meta["retried_startup_runs"] = retried_startup_runs
    return {
        "finished": True,
        "early_stop_reason": early_stop_reason,
        "hung_builds": sorted(hung_builds),
        "recovered_builds": sorted(recovered_builds),
        "recoveries": recoveries,
        "run_sessions": run_sessions,
        "progress": last_progress,
        "expect_failed": bool(expect_failed_lines),
    }


def _sanitize_archive_tag(raw: str) -> str:
    tag = re.sub(r"[^A-Za-z0-9._-]+", "-", str(raw or "")).strip("-")
    return tag or "tanda"


def _safe_list_entries(sw2, ftp, remote_dir: str) -> set[str] | None:
    try:
        return set(sw2.list_entries(ftp, remote_dir))
    except ftplib.error_perm:
        return set()
    except (OSError, EOFError, AttributeError):
        return None


def _validate_manifest_for_archive(sw2, remote: str, manifest_path: Path) -> list[dict]:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    files = [f for f in manifest["files"] if f["remote"].startswith(remote + "/")]
    if manifest.get("complete") is False:
        raise ValueError(f"Collection incomplete: {manifest_path}")
    if len({f["remote"] for f in files}) != len(files):
        raise ValueError(f"Duplicate collection entries: {manifest_path}")
    if not files or not all(
        f.get("complete")
        and f.get("verified")
        and sw2.collection_local_path(manifest_path, manifest, f).is_file()
        and sw2.sha256_file(sw2.collection_local_path(manifest_path, manifest, f)) == f["sha256"]
        and sw2.collection_local_path(manifest_path, manifest, f).stat().st_size == f["bytes"]
        for f in files
    ):
        raise ValueError(f"Collection missing, incomplete or locally modified: {manifest_path}")
    return files


def _next_unique_archive_dest(existing: set[str], build_id: str, session: str, tanda_tag: str) -> str:
    idx = 1
    while True:
        candidate = f"{session}-{tanda_tag}-{idx}"
        if candidate not in existing:
            existing.add(candidate)
            return f"{REMOTE_RUNS_OLD_ROOT}/{build_id}/{candidate}"
        idx += 1


def _archive_colliding_runs(
    sw2,
    items: list[tuple[str, str, str, Path]],
    tanda_name: str,
    receipt_path: Path,
    host: str,
    port: int,
    timeout: float,
) -> list[dict]:
    """Archiva runs cuya carpeta destino ya existe en /me1/runs-old/<build>/ usando sufijo -<tanda>-<idx>."""
    if not items:
        return []
    tanda_tag = _sanitize_archive_tag(tanda_name)
    prepared: list[tuple[str, str, str, Path, list[dict]]] = []
    for build_id, session, remote, manifest_path in items:
        files = _validate_manifest_for_archive(sw2, remote, manifest_path)
        prepared.append((build_id, session, remote, manifest_path, files))

    archived: list[dict] = []
    existing_by_build: dict[str, set[str]] = {}
    with sw2.ftp_connect(host, port, timeout) as ftp:
        for idx, (build_id, session, remote, manifest_path, files) in enumerate(prepared):
            if idx > 0:
                time.sleep(1.5)
            sw2.verify_inventory(ftp, remote, files)
            time.sleep(1.5)
            old_parent = f"{REMOTE_RUNS_OLD_ROOT}/{build_id}"
            if build_id not in existing_by_build:
                entries = _safe_list_entries(sw2, ftp, old_parent)
                existing_by_build[build_id] = entries if entries is not None else set()
            dest = _next_unique_archive_dest(existing_by_build[build_id], build_id, session, tanda_tag)
            sw2.mkdir_components(ftp, old_parent)
            sw2.cwd_components(ftp, posixpath.dirname(remote))
            ftp.rename(posixpath.basename(remote), dest)
            archived.append({
                "source": remote,
                "destination": dest,
                "manifest": str(manifest_path.resolve()),
                "manifest_sha256": sw2.sha256_file(manifest_path),
                "file_count": len(files),
                "total_bytes": sum(int(f["bytes"]) for f in files),
                "archived": True,
            })

    sw2.write_json(receipt_path, {"host": host, "port": port, "finished": True, "complete": True, "runs": archived})
    return archived


def _partition_archive_items(
    sw2,
    items: list[tuple[str, str, str, Path]],
    host: str,
    port: int,
    timeout: float,
) -> tuple[list[tuple[str, str, str, Path]], list[tuple[str, str, str, Path]]]:
    old_by_build: dict[str, set[str] | None] = {}
    with sw2.ftp_connect(host, port, timeout) as ftp:
        for build_id, _, _, _ in items:
            if build_id not in old_by_build:
                old_by_build[build_id] = _safe_list_entries(sw2, ftp, f"{REMOTE_RUNS_OLD_ROOT}/{build_id}")

    normal, colliding = [], []
    for item in items:
        build_id, session, _, _ = item
        existing = old_by_build.get(build_id)
        if existing is not None and session in existing:
            colliding.append(item)
        else:
            normal.append(item)
    return normal, colliding


def _remaining_unarchived_items(
    sw2,
    items: list[tuple[str, str, str, Path]],
    error_text: str,
    host: str,
    port: int,
    timeout: float,
) -> list[tuple[str, str, str, Path]]:
    try:
        with sw2.ftp_connect(host, port, timeout) as ftp:
            live_by_build = {
                bid: set(list_remote_sessions(ftp, bid))
                for bid in {b for b, _, _, _ in items}
            }
        return [item for item in items if item[1] in live_by_build.get(item[0], set())]
    except (ftplib.error_perm, OSError, EOFError, AttributeError):
        matched = [
            item for item in items
            if f"{REMOTE_RUNS_OLD_ROOT}/{item[0]}/{item[1]}" in error_text
        ]
        return matched if matched else list(items)


def recoger(
    meta: dict,
    specs: list[NroSpec],
    out_dir: Path,
    host: str,
    port: int,
    timeout: float,
    archivar: bool = False,
) -> list[Path]:
    """Descarga runs nuevos de /me1/runs/<build_id>/ y archiva opcionalmente."""
    sw2 = load_sw2_ftp()
    pre_sessions: dict[str, list[str]] = meta.get("pre_sessions", {})
    collected_dirs: list[Path] = []
    archive_records: list[tuple[str, str, str, Path]] = []
    seen_builds: list[str] = []

    with sw2.ftp_connect(host, port, timeout) as ftp:
        remote_by_build: dict[str, list[str]] = {}
        unexpected_runs: list[dict] = []
        remote_to_bid = {
            n.get("remote"): n.get("build_id")
            for n in (meta.get("nros") or [])
            if n.get("remote") and n.get("build_id")
        }
        launched_by_build: dict[str, set[str]] = {}
        for rs in meta.get("run_sessions") or []:
            bid_rs = remote_to_bid.get(rs.get("remote"))
            if bid_rs:
                launched_by_build.setdefault(bid_rs, set()).update(rs.get("sessions") or [])
        retried_by_build: dict[str, set[str]] = {}
        for rr in meta.get("retried_startup_runs") or []:
            bid_rr = rr.get("build_id") or remote_to_bid.get(rr.get("remote"))
            if bid_rr:
                retried_by_build.setdefault(bid_rr, set()).update(rr.get("sessions") or [])

        for spec in specs:
            if spec.build_id in remote_by_build:
                continue
            seen_builds.append(spec.build_id)
            known = set(pre_sessions.get(spec.build_id, []))
            retried = retried_by_build.get(spec.build_id, set())
            launched = launched_by_build.get(spec.build_id)
            remote_build = f"{REMOTE_RUNS_ROOT}/{spec.build_id}"
            try:
                entries = sw2.directory_entries(ftp, remote_build)
            except (ftplib.error_perm, OSError, EOFError, AttributeError):
                entries = []
            dir_entries = sorted(
                (e for e in entries if e.get("directory") and e.get("name")),
                key=lambda e: e["name"],
            )
            current = [e["name"] for e in dir_entries]
            allowed_new: list[str] = []
            for e in dir_entries:
                sid = e["name"]
                if sid in retried:
                    continue
                is_extra = (sid in known) or (launched is not None and sid not in launched)
                if is_extra:
                    raw_mtime = _entry_ftp_mtime(ftp, remote_build, e)
                    if len(raw_mtime) == 14 and raw_mtime.isdigit():
                        hora = (
                            f"{raw_mtime[0:4]}-{raw_mtime[4:6]}-{raw_mtime[6:8]} "
                            f"{raw_mtime[8:10]}:{raw_mtime[10:12]}:{raw_mtime[12:14]}"
                        )
                    else:
                        hora = raw_mtime or "desconocida"
                    unexpected_runs.append({
                        "build_id": spec.build_id,
                        "run": sid,
                        "hora": hora,
                        "remote": f"{remote_build}/{sid}",
                    })
                elif sid not in known:
                    allowed_new.append(sid)
            remote_by_build[spec.build_id] = allowed_new
        if unexpected_runs:
            meta["unexpected_runs"] = unexpected_runs
            for u in unexpected_runs:
                print(
                    f"AVISO: run en {REMOTE_RUNS_ROOT} no lanzado por esta tanda: "
                    f"{u['build_id']}/{u['run']} (hora={u['hora']}); excluido de la media"
                )

    for build_id, sessions in remote_by_build.items():
        for session in sessions:
            run_sw2_ftp(
                ["get", REMOTE_RUNS_ROOT, str(out_dir), "--build", build_id, "--session", session],
                host, port, timeout,
            )
            manifest_src = out_dir / "manifest.sha256.json"
            manifest_dst = out_dir / f"manifest-{build_id}-{session}.sha256.json"
            if manifest_src.is_file():
                shutil.copy2(manifest_src, manifest_dst)
                archive_records.append((build_id, session, f"{REMOTE_RUNS_ROOT}/{build_id}/{session}", manifest_dst))
            collected_dirs.append(out_dir / build_id / session)

    if archivar and archive_records:
        batch_items, colliding_items = _partition_archive_items(sw2, archive_records, host, port, timeout)
        if batch_items:
            arch_args = ["archive-batch", "--finished", "--receipt", str(out_dir / "archive-receipt.json")]
            for _, _, remote, manifest_dst in batch_items:
                arch_args.extend(["--item", f"{remote}={manifest_dst}"])
            try:
                run_sw2_ftp(arch_args, host, port, timeout)
            except RuntimeError as exc:
                if "Archive destination already exists" not in str(exc):
                    raise
                colliding_items.extend(_remaining_unarchived_items(sw2, batch_items, str(exc), host, port, timeout))
        if colliding_items:
            _archive_colliding_runs(
                sw2,
                colliding_items,
                meta.get("tanda") or out_dir.name,
                out_dir / "archive-collision-receipt.json",
                host,
                port,
                timeout,
            )
        archived_builds = [bid for bid in seen_builds if remote_by_build.get(bid)]
        if archived_builds:
            try:
                run_sw2_ftp(
                    ["rmd-empty", *archived_builds, "--receipt", str(out_dir / "rmd-receipt.json")],
                    host, port, timeout,
                )
            except Exception as exc:
                print(f"AVISO: sw2_ftp rmd-empty fallo ({exc}); se continua con el veredicto", file=sys.stderr)
    if meta.get("cold_vkpc_runs"):
        cold_info = verify_cold_vkpc_runs(out_dir, meta)
        for chk in cold_info["checks"]:
            if chk["status"] == "COLD_CACHE_MISMATCH":
                print(
                    f"COLD_CACHE_MISMATCH run #{chk['run_index']} "
                    f"({chk['name']}/{chk['run_id']}): {'; '.join(chk['reasons'])}"
                )
            else:
                print(f"Cold VKPC {chk['status']} run #{chk['run_index']} ({chk['name']}/{chk['run_id']})")
    return collected_dirs


# ---------------------------------------------------------------------------
# Analisis de telemetria, PPM P6 y veredicto
# ---------------------------------------------------------------------------

def _check_startup_telemetry(run_dir: Path) -> tuple[bool, str]:
    """Comprueba frames > 0 antes de STARTUP_MAX_S en t8-telemetry.log / present-waits.jsonl."""
    max_ms = STARTUP_MAX_S * 1000.0
    for name in ("t8-telemetry.log", "terminal.log"):
        p = run_dir / name
        if not p.is_file():
            continue
        t0: float | None = None
        for line in p.read_text(errors="replace").splitlines():
            tick = analyze_run._num(line, "tick")
            frames = analyze_run._num(line, "frames")
            if tick is not None and t0 is None:
                t0 = tick
            if frames is not None and frames > 0:
                if tick is None:
                    return True, f"{name}: frames={int(frames)}"
                rel_ms = tick - (t0 if t0 is not None else 0.0)
                if tick <= max_ms or rel_ms <= max_ms:
                    return True, f"{name}: frames={int(frames)} en {rel_ms:.0f}ms"

    pw = run_dir / "present-waits.jsonl"
    if pw.is_file():
        t0_ns: float | None = None
        for line in pw.read_text(errors="replace").splitlines():
            try:
                rec = json.loads(line)
            except ValueError:
                continue
            frame = rec.get("frame")
            if not isinstance(frame, int) or frame <= 0:
                continue
            ts_ns = rec.get("timestamp_ns")
            if isinstance(ts_ns, (int, float)):
                if t0_ns is None:
                    t0_ns = float(ts_ns)
                if (ts_ns - t0_ns) / 1e6 <= max_ms or ts_ns / 1e6 <= max_ms:
                    return True, f"present-waits: frame={frame}"
            else:
                return True, f"present-waits: frame={frame}"

    return False, f"sin frames > 0 antes de {int(STARTUP_MAX_S)}s"


LOAD_FRAME_MIN_IMG_CREATES = 150
LOAD_FRAME_SETTLE_FRAMES = 25
_RE_SCENE_READY = re.compile(r"\bSCENE_READY\s+frame=(\d+)(?:\s+t_ms=(\d+))?(?:\s+source=(\S+))?")
_RE_TANDA_FSM_MS = re.compile(r"\bTANDA_FSM\s+state=(\S+)\s+t_ms=(\d+)")


def _find_scene_ready(run_dir: Path) -> dict | None:
    """Lee SCENE_READY desde scene-ready.json o logs (t8-telemetry.log / terminal.log)."""
    sr_path = run_dir / "scene-ready.json"
    if sr_path.is_file():
        try:
            data = json.loads(sr_path.read_text(encoding="utf-8", errors="replace"))
            frame = data.get("frame")
            if isinstance(frame, int) and frame >= 0:
                t_ms = data.get("t_ms")
                return {
                    "frame": frame,
                    "t_ms": int(t_ms) if isinstance(t_ms, (int, float)) else None,
                    "source": str(data.get("source")) if data.get("source") else None,
                }
        except (OSError, ValueError, TypeError):
            pass

    for name in ("t8-telemetry.log", "terminal.log"):
        p = run_dir / name
        if not p.is_file():
            continue
        for line in p.read_text(errors="replace").splitlines():
            m = _RE_SCENE_READY.search(line)
            if m:
                return {
                    "frame": int(m.group(1)),
                    "t_ms": int(m.group(2)) if m.group(2) is not None else None,
                    "source": m.group(3),
                }
    return None


def _find_boot_t_ms(run_dir: Path) -> int | None:
    """Devuelve t_ms inicial de TANDA_FSM (preferentemente boot_wait_menu) si existe."""
    first_fsm: int | None = None
    candidates = [
        run_dir / name
        for name in ("t8-telemetry.log", "terminal.log", "session.log", "me1.log", "runtime-lift.log")
    ]
    candidates.extend(sorted(run_dir.glob("*.partial")))
    for p in candidates:
        if not p.is_file():
            continue
        for line in p.read_text(errors="replace").splitlines():
            m = _RE_TANDA_FSM_MS.search(line)
            if not m:
                continue
            val = int(m.group(2))
            if m.group(1) == "boot_wait_menu":
                return val
            if first_fsm is None:
                first_fsm = val
    return first_fsm


def _compute_scene_ready_ms(
    run_dir: Path,
    scene_ready: dict | None,
    series: list[dict] | None = None,
) -> float | None:
    """Calcula el tiempo transcurrido hasta SCENE_READY en ms relativos al inicio del run."""
    if not scene_ready or scene_ready.get("t_ms") is None:
        return None
    sr_t = int(scene_ready["t_ms"])
    boot_t = _find_boot_t_ms(run_dir)
    if boot_t is not None and sr_t >= boot_t:
        return float(sr_t - boot_t)
    if series is None:
        _, series = analyze_run.read_profiles(run_dir)
    if series:
        t0 = int(series[0]["tick"])
        if sr_t >= t0 and (t0 >= 1_000_000 or (sr_t - t0) <= 600_000):
            return float(sr_t - t0)
    if sr_t >= 1_000_000_000:
        return None
    return float(sr_t)


def _find_last_load_frame(
    run_dir: Path,
    lo: int,
    hi: int,
    min_img_creates: int = LOAD_FRAME_MIN_IMG_CREATES,
) -> int | None:
    """Devuelve el ultimo frame de carga (img_creates >= min_img_creates) en [lo..hi], o None."""
    slow_path = run_dir / "slow-frames.jsonl"
    if not slow_path.is_file():
        return None
    last_frame: int | None = None
    for line in slow_path.read_text(errors="replace").splitlines():
        try:
            rec = json.loads(line)
        except ValueError:
            continue
        frame = rec.get("frame")
        img_creates = rec.get("img_creates")
        if (
            isinstance(frame, int)
            and lo <= frame <= hi
            and isinstance(img_creates, (int, float))
            and img_creates >= min_img_creates
        ):
            if last_frame is None or frame > last_frame:
                last_frame = frame
    return last_frame


def _interp_series_by_frame(series: list[dict], target_frame: float, key: str) -> float | None:
    """Interpola linealmente una metrica de PROFILE valid=1 por numero de frame."""
    if not series:
        return None
    if target_frame <= series[0]["frames"]:
        return float(series[0][key])
    for a, b in zip(series, series[1:]):
        if a["frames"] <= target_frame <= b["frames"]:
            if b["frames"] == a["frames"]:
                return float(a[key])
            frac = (target_frame - a["frames"]) / (b["frames"] - a["frames"])
            return float(a[key]) + frac * (float(b[key]) - float(a[key]))
    return float(series[-1][key])


def _resolve_perf_window(run_dir: Path) -> tuple[dict, float | None, float | None, int | None]:
    """Resuelve ventana y metricas basicas desplazando frame_start_exact tras carga pesada."""
    args = SimpleNamespace(start_ms=None, duration_ms=None)
    win = analyze_run.window_metrics(run_dir, args)
    ms_pub = win.get("ms_pub")
    fps = win.get("fps")
    frames = win.get("frames")
    series: list[dict] | None = None

    if ms_pub is None:
        _, series = analyze_run.read_profiles(run_dir)
        if len(series) >= 2:
            df = series[-1]["frames"] - series[0]["frames"]
            dn = series[-1]["f_ns"] - series[0]["f_ns"]
            if df > 0 and dn > 0:
                ms_pub = round((dn / 1e6) / df, 3)
                fps = round(1000.0 / ms_pub, 2)
                frames = int(df)
                win["frame_start_exact"] = float(series[0]["frames"])
                win["frame_end_exact"] = float(series[-1]["frames"])
        elif len(series) == 1 and series[0]["frames"] > 0 and series[0]["f_ns"] > 0:
            ms_pub = round((series[0]["f_ns"] / 1e6) / series[0]["frames"], 3)
            fps = round(1000.0 / ms_pub, 2)
            frames = int(series[0]["frames"])
            win["frame_start_exact"] = 1.0
            win["frame_end_exact"] = float(series[0]["frames"])

    scene_ready = _find_scene_ready(run_dir)
    if scene_ready is not None:
        win["scene_ready_frame"] = scene_ready["frame"]
        win["scene_ready_source"] = scene_ready.get("source")
        win["scene_ready_ms"] = _compute_scene_ready_ms(run_dir, scene_ready, series)
    else:
        win["scene_ready_frame"] = None
        win["scene_ready_source"] = None
        win["scene_ready_ms"] = None

    if "frame_start_exact" in win and "frame_end_exact" in win:
        lo = int(math.ceil(win["frame_start_exact"]))
        hi = int(math.floor(win["frame_end_exact"]))
        shifted_start: float | None = None
        if scene_ready is not None:
            shifted_start = max(float(win["frame_start_exact"]), float(scene_ready["frame"]))
            win["window_anchor"] = "scene_ready"
        else:
            load_frame = _find_last_load_frame(run_dir, lo, hi)
            if load_frame is not None:
                shifted_start = max(float(win["frame_start_exact"]), float(load_frame + LOAD_FRAME_SETTLE_FRAMES))
                win["window_anchor"] = "load_frame+25"
        if shifted_start is not None:
            if shifted_start > float(win["frame_start_exact"]) and shifted_start < float(win["frame_end_exact"]):
                win["frame_start_exact"] = shifted_start
                win["frame_start"] = int(math.ceil(shifted_start))
                if series is None:
                    _, series = analyze_run.read_profiles(run_dir)
                if len(series) >= 2:
                    n0 = _interp_series_by_frame(series, shifted_start, "f_ns")
                    if win.get("window_start_ms") is not None and win.get("window_duration_ms") is not None:
                        n1 = analyze_run.interp(series, win["window_start_ms"] + win["window_duration_ms"], "f_ns")
                    else:
                        n1 = _interp_series_by_frame(series, float(win["frame_end_exact"]), "f_ns")
                    df_new = float(win["frame_end_exact"]) - shifted_start
                    if n0 is not None and n1 is not None and df_new > 0 and n1 > n0:
                        ms_pub = round((n1 - n0) / 1e6 / df_new, 3)
                        fps = round(1000.0 / ms_pub, 2)
                        frames = int(round(df_new))
                        win["ms_pub"] = ms_pub
                        win["fps"] = fps
                        win["frames"] = frames

    return win, ms_pub, fps, frames


def _compute_low1_ms(run_dir: Path, win: dict) -> float | None:
    """Calcula 1% low en ms soportando total_ms y total_ns en slow-frames.jsonl."""
    slow_path = run_dir / "slow-frames.jsonl"
    if not slow_path.is_file() or "frame_start_exact" not in win:
        return None
    lo = int(math.ceil(win["frame_start_exact"]))
    hi = int(math.floor(win["frame_end_exact"]))
    total_frames = hi - lo + 1
    if total_frames <= 0:
        return None
    slow_vals: list[float] = []
    for line in slow_path.read_text(errors="replace").splitlines():
        try:
            rec = json.loads(line)
        except ValueError:
            continue
        frame = rec.get("frame")
        if not isinstance(frame, int) or not (lo <= frame <= hi):
            continue
        if isinstance(rec.get("total_ms"), (int, float)):
            val = float(rec["total_ms"])
        elif isinstance(rec.get("total_ns"), (int, float)):
            val = float(rec["total_ns"]) / 1e6
        else:
            continue
        if val > 50.0:
            slow_vals.append(val)
    k = max(1, math.ceil(total_frames * 0.01))
    if len(slow_vals) < k:
        return None
    slow_vals.sort(reverse=True)
    return round(sum(slow_vals[:k]) / k, 2)


def find_ppm_captures(run_dir: Path) -> dict[int, Path]:
    """Localiza capturas PPM P6 de tramo (20/40/55 s o cap-30s/60s/90s.ppm) dentro de un run."""
    found: dict[int, Path] = {}
    if not run_dir.is_dir():
        return found
    candidates = sorted(run_dir.rglob("*.ppm"))
    pat = re.compile(r"(?:^|[^0-9])0*(20|30|40|55|60|90)(?:s)?(?:[^0-9]|$)", re.IGNORECASE)
    for ppm in candidates:
        m = pat.search(ppm.stem)
        if not m:
            continue
        raw_sec = int(m.group(1))
        slot = PPM_SLOT_ALIASES.get(raw_sec)
        if slot is None:
            continue
        if slot not in found or raw_sec == slot:
            found[slot] = ppm
    return found


def read_ppm_p6(path: Path) -> tuple[int, int, bytes]:
    """Lee una imagen PPM binaria P6 (Python puro) y devuelve (w, h, rgb_bytes)."""
    data = path.read_bytes()
    idx = 0
    n = len(data)
    tokens: list[bytes] = []
    while len(tokens) < 4 and idx < n:
        ch = data[idx:idx + 1]
        if ch in b" \t\r\n":
            idx += 1
        elif ch == b"#":
            nl = data.find(b"\n", idx)
            idx = n if nl == -1 else nl + 1
        else:
            start = idx
            while idx < n and data[idx:idx + 1] not in b" \t\r\n#":
                idx += 1
            tokens.append(data[start:idx])
    if len(tokens) != 4 or tokens[0] != b"P6":
        raise ValueError(f"No es PPM P6 valido: {path}")
    # Tras maxval hay exactamente 1 byte de separador whitespace antes del payload RGB.
    if idx >= n or data[idx:idx + 1] not in b" \t\r\n":
        raise ValueError(f"Cabecera PPM P6 sin separador final: {path}")
    idx += 1
    w, h, maxval = int(tokens[1]), int(tokens[2]), int(tokens[3])
    if w <= 0 or h <= 0 or maxval <= 0 or maxval > 255:
        raise ValueError(f"Dimensiones/maxval PPM P6 no soportadas ({w}x{h}, max={maxval}): {path}")
    payload = data[idx:]
    expected = w * h * 3
    if len(payload) < expected:
        raise ValueError(f"PPM P6 truncado ({len(payload)} < {expected}): {path}")
    return w, h, payload[:expected]


def compare_ppm_p6(ctrl_path: Path, cand_path: Path, tol: int = PPM_CHANNEL_TOL) -> tuple[float, float, bool]:
    """Calcula (MAE, pct_pixeles_gt_tol, dim_mismatch) en Python puro."""
    cw, ch, cbuf = read_ppm_p6(ctrl_path)
    bw, bh, bbuf = read_ppm_p6(cand_path)
    if (cw, ch) != (bw, bh):
        return 255.0, 100.0, True
    total_abs = 0
    diff_pixels = 0
    total_pixels = cw * ch
    for i in range(0, total_pixels * 3, 3):
        dr = abs(cbuf[i] - bbuf[i])
        dg = abs(cbuf[i + 1] - bbuf[i + 1])
        db = abs(cbuf[i + 2] - bbuf[i + 2])
        total_abs += dr + dg + db
        if dr > tol or dg > tol or db > tol:
            diff_pixels += 1
    mae = total_abs / (total_pixels * 3)
    diff_pct = (100.0 * diff_pixels) / total_pixels
    return mae, diff_pct, False


def compare_ppm_nearblack_cells(
    ctrl_path: Path,
    cand_path: Path,
    cell_px: int = PPM_NEARBLACK_CELL_PX,
    thresh: int = PPM_NEARBLACK_CHANNEL_MAX,
    max_delta_pp: float = PPM_MAX_CELL_NEARBLACK_DELTA_PP,
) -> dict:
    """Compara porcentaje de pixeles casi negros (max(R,G,B) <= thresh) por celdas cell_px x cell_px."""
    cw, ch, cbuf = read_ppm_p6(ctrl_path)
    bw, bh, bbuf = read_ppm_p6(cand_path)
    if (cw, ch) != (bw, bh):
        return {
            "dim_mismatch": True,
            "max_cell_nearblack_delta_pp": 100.0,
            "max_cell_coords": None,
            "cell_px": cell_px,
            "thresh": thresh,
            "exceeds": True,
        }
    best_delta: float | None = None
    best_coords: list[int] | None = None
    row_stride = cw * 3
    for y0 in range(0, ch, cell_px):
        y1 = min(y0 + cell_px, ch)
        for x0 in range(0, cw, cell_px):
            if 260 <= x0 <= 280 and 160 <= y0 <= 280:
                continue
            x1 = min(x0 + cell_px, cw)
            ctrl_nb = 0
            cand_nb = 0
            for y in range(y0, y1):
                base = y * row_stride + x0 * 3
                end = y * row_stride + x1 * 3
                for idx in range(base, end, 3):
                    if cbuf[idx] <= thresh and cbuf[idx + 1] <= thresh and cbuf[idx + 2] <= thresh:
                        ctrl_nb += 1
                    if bbuf[idx] <= thresh and bbuf[idx + 1] <= thresh and bbuf[idx + 2] <= thresh:
                        cand_nb += 1
            n_px = (x1 - x0) * (y1 - y0)
            delta_pp = (100.0 * (cand_nb - ctrl_nb)) / n_px
            if best_delta is None or delta_pp > best_delta:
                best_delta = delta_pp
                best_coords = [x0, y0]
    final_delta = round(best_delta, 2) if best_delta is not None else 0.0
    return {
        "dim_mismatch": False,
        "max_cell_nearblack_delta_pp": final_delta,
        "max_cell_coords": best_coords,
        "cell_px": cell_px,
        "thresh": thresh,
        "exceeds": (best_delta is not None and best_delta > max_delta_pp),
    }


def summarize_nearblack_cells(
    ctrl_ppms: dict[int, Path],
    cand_ppms: dict[int, Path],
    cell_px: int = PPM_NEARBLACK_CELL_PX,
    thresh: int = PPM_NEARBLACK_CHANNEL_MAX,
    max_delta_pp: float = PPM_MAX_CELL_NEARBLACK_DELTA_PP,
) -> dict | None:
    """Resume max_cell_nearblack_delta_pp y coordenadas (x0, y0) en slots PPM emparejados."""
    shared_secs = [sec for sec in PPM_CAPTURE_SECONDS if sec in ctrl_ppms and sec in cand_ppms]
    if not shared_secs:
        return None
    by_slot: dict[str, dict] = {}
    worst_delta: float | None = None
    worst_coords: list[int] | None = None
    worst_slot: int | None = None
    any_exceeds = False
    for sec in shared_secs:
        res = compare_ppm_nearblack_cells(
            ctrl_ppms[sec],
            cand_ppms[sec],
            cell_px=cell_px,
            thresh=thresh,
            max_delta_pp=max_delta_pp,
        )
        by_slot[f"{sec}s"] = res
        if res["exceeds"]:
            any_exceeds = True
        if worst_delta is None or res["max_cell_nearblack_delta_pp"] > worst_delta:
            worst_delta = res["max_cell_nearblack_delta_pp"]
            worst_coords = res["max_cell_coords"]
            worst_slot = sec
    return {
        "max_cell_nearblack_delta_pp": worst_delta,
        "max_cell_nearblack_coords": worst_coords,
        "max_cell_nearblack_slot": worst_slot,
        "exceeds": any_exceeds,
        "by_slot": by_slot,
    }


def _measurement_done(run_dir: Path) -> bool:
    path = run_dir / "off-autobench.jsonl"
    if not path.is_file():
        return False
    for line in path.read_text(errors="replace").splitlines():
        try:
            event = json.loads(line)
        except ValueError:
            continue
        if isinstance(event, dict) and event.get("event") == "DONE":
            elapsed = event.get("elapsed_ms")
            if type(elapsed) in (int, float) and math.isfinite(elapsed) and elapsed > 0:
                return True
    return False


def _has_run_end(run_dir: Path) -> bool:
    for name in ("t8-telemetry.log", "terminal.log"):
        p = run_dir / name
        if p.is_file() and any(
            line.startswith("RUN_END")
            for line in p.read_text(errors="replace").splitlines()
        ):
            return True
    return False


def analyze_single_run(run_dir: Path, forced_hang: bool = False) -> RunMetrics:
    """Evalua arranque, rendimiento y capturas de un directorio de run."""
    hang = RunMetrics(run_dir=run_dir, arranca=False, reason="CUELGUE en ejecucion")
    has_run_end = run_dir.is_dir() and _has_run_end(run_dir)
    effective_forced_hang = forced_hang and not has_run_end
    if not run_dir.is_dir() or (effective_forced_hang and not _measurement_done(run_dir)):
        return hang
    arranca, reason = _check_startup_telemetry(run_dir)
    ppms = find_ppm_captures(run_dir)
    if not arranca:
        return hang if effective_forced_hang else RunMetrics(run_dir=run_dir, arranca=False, reason=reason, ppms=ppms)
    win, ms_pub, fps, frames = _resolve_perf_window(run_dir)
    if effective_forced_hang:
        if not (win.get("f_ns_delta") and ms_pub and math.isfinite(ms_pub) and frames and ppms):
            return hang
        reason = MEDIDO_CUELGUE_SALIDA
    return RunMetrics(
        run_dir=run_dir,
        arranca=True,
        reason=reason,
        ms_pub=ms_pub,
        fps=fps,
        low1_ms=_compute_low1_ms(run_dir, win),
        frames=frames,
        ppms=ppms,
        window=win,
    )


def analyze_group_runs(
    base_dir: Path, group: dict, meta: dict | None, forced_hang: bool,
) -> list[RunMetrics]:
    if group.get("invalid_reason"):
        return []
    run_dirs = sorted(group["run_dirs"], key=_run_sort_key)
    if not run_dirs:
        return [analyze_single_run(base_dir / group["build_id"], forced_hang=True)]

    # Las tandas con guardado restaurado registran los recover por intento.
    # Si falta el identificador de sesion, el cuelgue antiguo solo se conoce por build.
    fallback_to_build = forced_hang
    hung_sessions: set[str] = set()
    sessions_by_index = {
        row["run_index"]: set(row.get("sessions", ()))
        for row in (meta or {}).get("run_sessions", ())
    }
    recoveries = [
        row for row in (meta or {}).get("recoveries", ())
        if row.get("build_id") == group["build_id"] and row.get("recovered")
    ]
    if recoveries:
        linked_sessions = [sessions_by_index.get(row.get("run_index"), set()) for row in recoveries]
        for sessions in linked_sessions:
            hung_sessions.update(sessions)
        if all(linked_sessions) and not (meta or {}).get("recover_failure"):
            fallback_to_build = False
        elif len(run_dirs) == 1 and any(row.get("reason") == "heartbeat_stop" for row in recoveries):
            fallback_to_build = True
    retried_sessions = {
        sid
        for row in (meta or {}).get("retried_startup_runs", ())
        if (row.get("build_id") or "") in ("", group["build_id"])
        for sid in row.get("sessions", ())
    }
    if retried_sessions:
        filtered_dirs = [rd for rd in run_dirs if rd.name not in retried_sessions]
        if filtered_dirs:
            run_dirs = filtered_dirs

    results = [
        analyze_single_run(rd, forced_hang=fallback_to_build or rd.name in hung_sessions)
        for rd in run_dirs
    ]
    # Si una misma pasada (run_index) tuvo mas de una sesion por relanzamiento tras
    # falso cuelgue en el arranque y la posterior si arranco, descartar las fallidas previas.
    if len(results) > 1:
        by_name = {r.run_dir.name: r for r in results}
        drop_names: set[str] = set()
        for row in (meta or {}).get("run_sessions", ()):
            sids = [s for s in row.get("sessions", ()) if s in by_name]
            if len(sids) > 1 and any(by_name[s].arranca for s in sids[1:]):
                last_ok = max(i for i, s in enumerate(sids) if by_name[s].arranca)
                for s in sids[:last_ok]:
                    if not by_name[s].arranca:
                        drop_names.add(s)
        if drop_names:
            results = [r for r in results if r.run_dir.name not in drop_names]
    return results


def _is_run_leaf(path: Path) -> bool:
    return any(
        (path / name).is_file()
        for name in ("t8-telemetry.log", "present-waits.jsonl", "terminal.log", "scene-mark.json", "slow-frames.jsonl", "pub-times.bin")
    )


def discover_run_groups(base_dir: Path, meta: dict | None = None, control_hint: str | None = None) -> list[dict]:
    """Descubre grupos (uno por NRO) y sus repeticiones en base_dir."""
    if meta and meta.get("nros"):
        groups = []
        invalid_runs = meta.get("invalid_runs", [])
        skipped_indices = {run["run_index"] for run in invalid_runs}
        attempted = {remote for idx, remote in enumerate(meta.get("lista", []), 1) if idx not in skipped_indices}
        skipped = {run["remote"]: run["motivo"] for run in invalid_runs}
        for entry in meta["nros"]:
            bid = entry["build_id"]
            bdir = base_dir / bid
            reps = sorted(p for p in bdir.iterdir() if p.is_dir()) if bdir.is_dir() else []
            groups.append({
                "name": entry["name"],
                "build_id": bid,
                "is_control": bool(entry.get("is_control")),
                "run_dirs": reps,
                "invalid_reason": skipped.get(entry.get("remote")) if entry.get("remote") not in attempted else None,
            })
        return groups

    if not base_dir.is_dir():
        raise FileNotFoundError(f"Directorio de runs no encontrado: {base_dir}")

    groups_map: dict[str, dict] = {}
    for child in sorted(p for p in base_dir.iterdir() if p.is_dir() and not p.name.startswith(".")):
        if _is_run_leaf(child):
            key = child.name
            bid = child.name
            sm = child / "scene-mark.json"
            if sm.is_file():
                try:
                    bid = str(json.loads(sm.read_text()).get("build") or child.name)
                except ValueError:
                    pass
            groups_map.setdefault(key, {"name": child.name, "build_id": bid, "run_dirs": []})["run_dirs"].append(child)
        else:
            sub_runs = sorted(p for p in child.iterdir() if p.is_dir() and (_is_run_leaf(p) or any(p.rglob("*.ppm"))))
            groups_map[child.name] = {
                "name": child.name,
                "build_id": child.name,
                "run_dirs": sub_runs,
            }

    groups = list(groups_map.values())
    if not groups:
        raise ValueError(f"No se encontraron runs en {base_dir}")

    ctrl_idx = 0
    if control_hint:
        for i, g in enumerate(groups):
            if g["name"] == control_hint or g["build_id"] == control_hint:
                ctrl_idx = i
                break
    else:
        for i, g in enumerate(groups):
            if "control" in g["name"].lower():
                ctrl_idx = i
                break
    for i, g in enumerate(groups):
        g["is_control"] = (i == ctrl_idx)
    return groups


def _median_or_none(vals: list[float | None]) -> float | None:
    clean = [v for v in vals if v is not None]
    return statistics.median(clean) if clean else None


def _pick_representative_ppms(runs: list[RunMetrics]) -> dict[int, Path]:
    merged: dict[int, Path] = {}
    for r in runs:
        for sec, path in r.ppms.items():
            merged.setdefault(sec, path)
    return merged


def inspect_ppm_p6(path: Path) -> dict:
    """Evalua una captura PPM P6 en Python puro (negra o rosa/magenta)."""
    w, h, buf = read_ppm_p6(path)
    total_pixels = w * h
    black_pixels = 0
    magenta_pixels = 0
    for r, g, b in zip(buf[0::3], buf[1::3], buf[2::3]):
        if r <= PPM_BLACK_CHANNEL_MAX and g <= PPM_BLACK_CHANNEL_MAX and b <= PPM_BLACK_CHANNEL_MAX:
            black_pixels += 1
        elif (
            r >= PPM_MAGENTA_R_MIN
            and b >= PPM_MAGENTA_B_MIN
            and g <= PPM_MAGENTA_G_MAX
            and (r - g) >= PPM_MAGENTA_DOMINANCE
            and (b - g) >= PPM_MAGENTA_DOMINANCE
        ):
            magenta_pixels += 1
    black_pct = (100.0 * black_pixels) / total_pixels
    magenta_pct = (100.0 * magenta_pixels) / total_pixels
    is_black = black_pct >= PPM_BLACK_MIN_PCT
    is_magenta = magenta_pct >= PPM_MAGENTA_MIN_PCT
    reasons: list[str] = []
    if is_black:
        reasons.append(f"negra {black_pct:.1f}%")
    if is_magenta:
        reasons.append(f"rosa/magenta {magenta_pct:.1f}%")
    return {
        "width": w,
        "height": h,
        "black_pct": black_pct,
        "magenta_pct": magenta_pct,
        "is_black": is_black,
        "is_magenta": is_magenta,
        "reasons": reasons,
        "status": f"REVISAR ({', '.join(reasons)})" if reasons else "OK",
    }


def _judge_images(
    ctrl_ppms: dict[int, Path],
    cand_ppms: dict[int, Path],
    is_control: bool,
) -> tuple[str, bool, str]:
    """Revisa PPMs P6 (negra, rosa/magenta y diferencia vs control) devolviendo etiqueta, alerta y resumen."""
    if not cand_ppms:
        return "SIN_CAPTURAS", False, "SIN_CAPTURAS"

    bad_notes: list[str] = []
    review_reasons: list[str] = []

    for sec in sorted(cand_ppms):
        path = cand_ppms[sec]
        info = inspect_ppm_p6(path)
        if info["reasons"]:
            motivo = ", ".join(info["reasons"])
            review_reasons.append(f"{sec}s {motivo}:{path.name}")
            bad_notes.append(f"{sec}s({motivo}:{path})")

    if not is_control and len(cand_ppms) >= 2:
        secs = sorted(cand_ppms)
        first_path = cand_ppms[secs[0]]
        all_identical = True
        for sec in secs[1:]:
            mae_f, diff_f, dim_f = compare_ppm_p6(first_path, cand_ppms[sec])
            if dim_f or mae_f > 0.0 or diff_f > 0.0:
                all_identical = False
                break
        if all_identical:
            marks = ",".join(f"{s}s" for s in secs)
            review_reasons.append(f"imagen congelada ({marks} identicas)")
            bad_notes.append(f"congelada({marks} identicas)")

    shared_secs: list[int] = []
    if not is_control:
        shared_secs = [sec for sec in PPM_CAPTURE_SECONDS if sec in ctrl_ppms and sec in cand_ppms]
        for sec in shared_secs:
            c_path, b_path = ctrl_ppms[sec], cand_ppms[sec]
            mae, diff_pct, dim_err = compare_ppm_p6(c_path, b_path)
            if dim_err or mae > PPM_MAX_MAE or diff_pct > PPM_MAX_DIFF_PCT:
                kind = "tamano distinto" if dim_err else "distinta del control"
                review_reasons.append(f"{sec}s {kind} mae={mae:.2f} diff={diff_pct:.2f}%:{b_path.name}")
                bad_notes.append(f"{sec}s({kind},mae={mae:.2f},diff={diff_pct:.2f}%:{c_path} vs {b_path})")
            if not dim_err:
                nb = compare_ppm_nearblack_cells(c_path, b_path)
                if nb["exceeds"]:
                    x0, y0 = nb["max_cell_coords"]
                    dpp = nb["max_cell_nearblack_delta_pp"]
                    review_reasons.append(
                        f"{sec}s REVISAR_IMAGEN nearblack_cell=+{dpp:.2f}pp@({x0},{y0}):{b_path.name}"
                    )
                    bad_notes.append(
                        f"{sec}s(REVISAR_IMAGEN nearblack_cell=+{dpp:.2f}pp@({x0},{y0}):{c_path} vs {b_path})"
                    )

    if bad_notes:
        return (
            "REVISAR IMAGEN [" + "; ".join(bad_notes) + "]",
            True,
            "REVISAR (" + "; ".join(review_reasons) + ")",
        )

    if is_control:
        return "IMAGEN_OK", False, "OK"
    if not shared_secs:
        return "SIN_CAPTURAS", False, "OK"
    missing = [f"{s}s" for s in PPM_CAPTURE_SECONDS if s not in shared_secs]
    if missing:
        return f"IMAGEN_OK (SIN_CAPTURAS {','.join(missing)})", False, "OK"
    return "IMAGEN_OK", False, "OK"


_RE_EXPECT_LINE = re.compile(r"\[(ORBIS|CP)_[^\]]*\]")
_RE_EXPECT_KV = re.compile(r"\b([A-Za-z0-9_]+)=(-?\d+(?:\.\d+)?)\b")


def parse_expect_specs(raw_specs: list[str] | None) -> list[tuple[str, float, float]]:
    """Parsea argumentos --expect con formato clave=min:max."""
    specs: list[tuple[str, float, float]] = []
    for raw in raw_specs or ():
        if "=" not in raw or ":" not in raw.split("=", 1)[1]:
            raise ValueError(f"--expect invalido (esperado clave=min:max): {raw!r}")
        key, bounds = raw.split("=", 1)
        key = key.strip()
        min_s, max_s = bounds.split(":", 1)
        min_v = float(min_s)
        max_v = float(max_s)
        if not key or min_v > max_v:
            raise ValueError(f"--expect invalido (clave vacia o min > max): {raw!r}")
        specs.append((key, min_v, max_v))
    return specs


def check_expect_telemetry(
    telem_path: Path | None,
    expect_specs: list[tuple[str, float, float]],
) -> tuple[bool, list[str]]:
    """Evalua la ultima ocurrencia de cada clave en lineas [ORBIS_*]/[CP_*] de t8-telemetry.log."""
    if not expect_specs:
        return True, []
    if telem_path is None or not telem_path.is_file():
        return False, ["t8-telemetry.log ausente"]
    values: dict[str, tuple[float, str]] = {}
    for line in telem_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not _RE_EXPECT_LINE.search(line):
            continue
        for k, v_str in _RE_EXPECT_KV.findall(line):
            values[k] = (float(v_str), v_str)
    failures: list[str] = []
    for key, min_v, max_v in expect_specs:
        if key not in values:
            failures.append(f"{key} ausente (esperado {min_v:g}:{max_v:g})")
            continue
        val, val_str = values[key]
        if not (min_v <= val <= max_v):
            failures.append(f"{key}={val_str} fuera de rango [{min_v:g}:{max_v:g}]")
    return not failures, failures


_RE_COLD_WARMUP_PRELOAD = re.compile(r"\bWarmUp:\s*Preloaded\s+(\d+)\s+pipelines\b")
_COLD_VKPC_BLOB_MARKER = "Loaded VkPipelineCache blob"


def _run_sort_key(run_dir: Path) -> tuple[int, int, str]:
    """Ordena runs cronologicamente usando scene-mark/telemetria y nombre como desempate."""
    ts = 0
    sm = run_dir / "scene-mark.json"
    if sm.is_file():
        try:
            data = json.loads(sm.read_text(encoding="utf-8", errors="replace"))
            marker_ts = (data.get("marker") or {}).get("timestamp_ns")
            if isinstance(marker_ts, (int, float)):
                ts = int(marker_ts)
        except ValueError:
            pass
    if ts == 0:
        telem = run_dir / "t8-telemetry.log"
        if telem.is_file():
            for line in telem.read_text(errors="replace").splitlines():
                tick = analyze_run._num(line, "tick")
                if tick is not None:
                    ts = int(tick)
                    break
    return (0 if ts > 0 else 1, ts, run_dir.name)


def check_cold_vkpc_log(run_dir: Path) -> dict:
    """Comprueba en t8-upstream.log que no haya Loaded VkPipelineCache blob ni WarmUp > 0."""
    log_path = run_dir / "t8-upstream.log"
    if not log_path.is_file():
        arranca, _ = _check_startup_telemetry(run_dir)
        if arranca:
            return {
                "ok": False,
                "status": "COLD_CACHE_MISMATCH",
                "reasons": ["falta t8-upstream.log"],
                "loaded_vkpc_blob": False,
                "preloaded_pipelines": None,
            }
        return {
            "ok": False,
            "status": "CUELGUE",
            "reasons": ["sin t8-upstream.log (sin arranque)"],
            "loaded_vkpc_blob": False,
            "preloaded_pipelines": None,
        }

    loaded_blob = False
    preloaded_vals: list[int] = []
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if _COLD_VKPC_BLOB_MARKER in line:
            loaded_blob = True
        if "WarmUp:" in line:
            m = _RE_COLD_WARMUP_PRELOAD.search(line)
            if m:
                preloaded_vals.append(int(m.group(1)))

    preloaded_max = max(preloaded_vals) if preloaded_vals else None
    reasons: list[str] = []
    if loaded_blob:
        reasons.append(f"aparece {_COLD_VKPC_BLOB_MARKER!r} en t8-upstream.log")
    if preloaded_max is not None and preloaded_max > 0:
        reasons.append(f"WarmUp: Preloaded {preloaded_max} pipelines (> 0) en t8-upstream.log")
    mismatch = bool(reasons)
    return {
        "ok": not mismatch,
        "status": "COLD_CACHE_MISMATCH" if mismatch else "OK",
        "reasons": reasons,
        "loaded_vkpc_blob": loaded_blob,
        "preloaded_pipelines": preloaded_max,
    }


def _resolve_lista_build(line: str, groups: list[dict], meta: dict | None) -> tuple[str, str]:
    nros = (meta or {}).get("nros") or []
    base = posixpath.basename(line.strip())
    for row in nros:
        if row.get("remote") == line or row.get("name") in (line, base):
            return str(row["build_id"]), str(row.get("name") or row["build_id"])
    for g in groups:
        if g["name"] in (line, base) or g["build_id"] == line:
            return str(g["build_id"]), str(g["name"])
    if len(groups) == 1:
        return str(groups[0]["build_id"]), str(groups[0]["name"])
    return "", base


def verify_cold_vkpc_runs(base_dir: Path, meta: dict | None) -> dict:
    """Verifica t8-upstream.log de cada run marcado en cold_vkpc_runs y actualiza tanda-meta.json."""
    cold_runs = sorted({int(x) for x in ((meta or {}).get("cold_vkpc_runs") or ())})
    walk_runs = sorted({int(x) for x in ((meta or {}).get("walk_runs") or ())})
    if not cold_runs:
        return {
            "cold_vkpc_runs": [],
            "walk_runs": walk_runs,
            "status": None,
            "mismatch": False,
            "checks": [],
            "by_build": {},
            "by_run_dir": {},
        }

    groups = discover_run_groups(base_dir, meta=meta) if base_dir.is_dir() else []
    dirs_by_bid = {g["build_id"]: sorted(g["run_dirs"], key=_run_sort_key) for g in groups}
    name_by_bid = {g["build_id"]: g["name"] for g in groups}
    run_sessions_map = {
        int(r["run_index"]): r
        for r in ((meta or {}).get("run_sessions") or [])
        if isinstance(r, dict) and isinstance(r.get("run_index"), int)
    }

    checks: list[dict] = []
    by_build: dict[str, list[dict]] = {}
    by_run_dir: dict[str, dict] = {}
    lista = list((meta or {}).get("lista") or [])

    if lista:
        occ_by_bid: dict[str, int] = {}
        mapped_targets: list[tuple[int, str, str, Path | None]] = []
        for idx, line in enumerate(lista, 1):
            bid, nro_name = _resolve_lista_build(str(line), groups, meta)
            occ = occ_by_bid.get(bid, 0)
            occ_by_bid[bid] = occ + 1
            if idx not in cold_runs:
                continue
            target_dir: Path | None = None
            rs = run_sessions_map.get(idx)
            if rs and bid and rs.get("sessions"):
                for sid in rs["sessions"]:
                    cand = base_dir / bid / str(sid)
                    if cand.is_dir():
                        target_dir = cand
                        break
            if target_dir is None:
                bid_dirs = dirs_by_bid.get(bid, [])
                if occ < len(bid_dirs):
                    target_dir = bid_dirs[occ]
            mapped_targets.append((idx, bid, nro_name, target_dir))
    elif len(groups) == 1:
        bid = groups[0]["build_id"]
        bid_dirs = dirs_by_bid.get(bid, [])
        mapped_targets = [
            (idx, bid, name_by_bid.get(bid, bid), bid_dirs[idx - 1] if 1 <= idx <= len(bid_dirs) else None)
            for idx in cold_runs
        ]
    else:
        mapped_targets = [(idx, "", "", None) for idx in cold_runs]

    for idx, bid, nro_name, target_dir in mapped_targets:
        if target_dir is None or not target_dir.is_dir():
            rec = {
                "run_index": idx,
                "build_id": bid,
                "name": nro_name or bid,
                "run_id": None,
                "ok": False,
                "status": "MISSING_RUN_DIR",
                "reasons": ["directorio de run no encontrado"],
                "loaded_vkpc_blob": False,
                "preloaded_pipelines": None,
            }
        else:
            res = check_cold_vkpc_log(target_dir)
            rec = {
                "run_index": idx,
                "build_id": bid,
                "name": nro_name or bid,
                "run_id": target_dir.name,
                "run_dir": str(target_dir),
                **res,
            }
            by_run_dir[str(target_dir)] = rec
        checks.append(rec)
        if bid:
            by_build.setdefault(bid, []).append(rec)

    mismatch = any(c["status"] == "COLD_CACHE_MISMATCH" for c in checks)
    overall_status = "COLD_CACHE_MISMATCH" if mismatch else "OK"
    if isinstance(meta, dict):
        meta["cold_vkpc_runs"] = cold_runs
        meta["cold_vkpc_status"] = overall_status
        meta["cold_vkpc_checks"] = checks
        if base_dir.is_dir():
            (base_dir / "tanda-meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")

    return {
        "cold_vkpc_runs": cold_runs,
        "walk_runs": walk_runs,
        "status": overall_status,
        "mismatch": mismatch,
        "checks": checks,
        "by_build": by_build,
        "by_run_dir": by_run_dir,
    }


def judge_directory(
    base_dir: Path,
    meta: dict | None = None,
    hung_builds: set[str] | None = None,
    control_hint: str | None = None,
    noise_floor_ms: float = MIN_MS_PUB_NOISE_FLOOR,
) -> tuple[list[NroVerdict], Path, int]:
    """Juzga todos los runs en base_dir, escribe veredicto.txt y devuelve codigo de salida."""
    hung_set = set(hung_builds if hung_builds is not None else (meta or {}).get("hung_builds", ()))
    groups = discover_run_groups(base_dir, meta=meta, control_hint=control_hint)
    cold_info = verify_cold_vkpc_runs(base_dir, meta)

    analyzed = [
        (g, analyze_group_runs(base_dir, g, meta, g["build_id"] in hung_set))
        for g in groups
    ]

    ctrl_group, ctrl_runs = next((x for x in analyzed if x[0]["is_control"]), analyzed[0])
    def _effective_run_ms(run_m: RunMetrics) -> float | None:
        aligned = compute_fps_aligned_window(run_m.run_dir / "fps.jsonl")
        if aligned["ms_pub"] is not None:
            return aligned["ms_pub"]
        return run_m.ms_pub

    ctrl_ms_vals = [val for r in ctrl_runs if r.arranca and (val := _effective_run_ms(r)) is not None]
    ctrl_ms = statistics.median(ctrl_ms_vals) if ctrl_ms_vals else None
    noise_ms = noise_floor_ms
    if len(ctrl_ms_vals) >= 2:
        noise_ms = max(noise_floor_ms, NOISE_SIGMA_MULT * statistics.stdev(ctrl_ms_vals))
    ctrl_ppms = _pick_representative_ppms(ctrl_runs)

    verdicts: list[NroVerdict] = []
    for g, runs in analyzed:
        ok_runs = [r for r in runs if r.arranca]
        arranca = bool(ok_runs) and len(ok_runs) == len(runs)
        arranca_lbl = "ARRANCA" if arranca else "CUELGUE"

        ms_pub = _median_or_none([_effective_run_ms(r) for r in ok_runs])
        fps = round(1000.0 / ms_pub, 2) if ms_pub else _median_or_none([r.fps for r in ok_runs])
        low1_ms = _median_or_none([r.low1_ms for r in ok_runs])

        delta_ms = (ms_pub - ctrl_ms) if (ms_pub is not None and ctrl_ms is not None) else None
        delta_pct = (100.0 * delta_ms / ctrl_ms) if (delta_ms is not None and ctrl_ms) else None

        img_lbl, img_bad, cap_lbl = _judge_images(ctrl_ppms, _pick_representative_ppms(runs), g["is_control"])
        g_cold_checks = cold_info["by_build"].get(g["build_id"], [])
        g_cold_mismatches = [c for c in g_cold_checks if c["status"] == "COLD_CACHE_MISMATCH"]
        if g_cold_mismatches:
            cold_lbl = "COLD_CACHE_MISMATCH (" + "; ".join(
                f"run#{c['run_index']}: {', '.join(c['reasons'])}" for c in g_cold_mismatches
            ) + ")"
        elif g_cold_checks:
            cold_lbl = "OK (" + ",".join(f"run#{c['run_index']}" for c in g_cold_checks) + ")"
        else:
            cold_lbl = None

        if (meta or {}).get("launcher_not_active"):
            estado = "LANZADOR_NO_ACTIVO"
            arranca_lbl = "LANZADOR_NO_ACTIVO"
            needs_review = True
        elif g.get("invalid_reason"):
            estado = "NO_VALIDO"
            arranca_lbl = "NO_VALIDO"
            needs_review = True
        elif not arranca:
            estado = "CUELGUE"
            needs_review = True
        elif g_cold_mismatches:
            estado = "COLD_CACHE_MISMATCH"
            needs_review = True
        elif g["is_control"]:
            estado = "CONTROL"
            needs_review = img_bad
        elif delta_ms is None:
            estado = "SIN_METRICAS"
            needs_review = True
        elif delta_ms <= -noise_ms:
            estado = "MEJORA"
            needs_review = img_bad
        elif delta_ms >= noise_ms:
            estado = "EMPEORA"
            needs_review = True
        else:
            estado = "IGUAL"
            needs_review = img_bad

        if arranca and any(r.reason == MEDIDO_CUELGUE_SALIDA for r in ok_runs):
            arranca_lbl = MEDIDO_CUELGUE_SALIDA
            if estado != "COLD_CACHE_MISMATCH":
                estado = MEDIDO_CUELGUE_SALIDA

        verdicts.append(
            NroVerdict(
                name=g["name"],
                build_id=g["build_id"],
                is_control=g["is_control"],
                estado=estado,
                arranca=arranca_lbl,
                ms_pub=round(ms_pub, 3) if ms_pub is not None else None,
                fps=round(fps, 2) if fps is not None else None,
                delta_ms=round(delta_ms, 3) if delta_ms is not None else None,
                delta_pct=round(delta_pct, 2) if delta_pct is not None else None,
                low1_ms=round(low1_ms, 2) if low1_ms is not None else None,
                imagen=img_lbl,
                needs_review=needs_review,
                capturas=cap_lbl,
                cold_cache=cold_lbl,
            )
        )

    verdict_path = base_dir / "veredicto.txt"
    lines = [format_verdict_line(v) for v in verdicts]
    lines.extend(format_invalid_run(run) for run in (meta or {}).get("invalid_runs", []))
    if (meta or {}).get("recover_failure"):
        lines.append(meta["recover_failure"])
    verdict_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    exit_code = 1 if (meta or {}).get("recover_failure") or any(v.needs_review for v in verdicts) else 0
    return verdicts, verdict_path, exit_code


def format_invalid_run(run: dict) -> str:
    return f"Run #{run['run_index']} {run['remote']} | estado={run['estado']} | motivo={run['motivo']}"


def format_verdict_line(v: NroVerdict) -> str:
    ms_s = f"{v.ms_pub:.3f}" if v.ms_pub is not None else "n/a"
    fps_s = f"{v.fps:.2f}" if v.fps is not None else "n/a"
    if v.delta_ms is not None and v.delta_pct is not None:
        delta_s = f"{v.delta_ms:+.3f}ms ({v.delta_pct:+.2f}%)"
    else:
        delta_s = "n/a"
    low1_s = f"{v.low1_ms:.2f}ms" if v.low1_ms is not None else "n/a"
    cold_s = f" | cold_cache={v.cold_cache}" if v.cold_cache else ""
    return (
        f"{v.name} | estado={v.estado} | arranca={v.arranca} | "
        f"ms_pub={ms_s} | fps={fps_s} | delta={delta_s} | "
        f"low1={low1_s} | imagen={v.imagen} | capturas={v.capturas}{cold_s}"
    )


def _read_fps_jsonl_records(fps_path: Path) -> list[dict]:
    """Lee muestras validas (t_s, frames, ms_pub) de un fichero fps.jsonl."""
    if not fps_path.is_file():
        return []
    recs: list[dict] = []
    for line in fps_path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except ValueError:
            continue
        t_s = rec.get("t_s")
        if not isinstance(t_s, (int, float)) or not math.isfinite(float(t_s)):
            continue
        frames_v = rec.get("frames")
        ms_v = rec.get("ms_pub", rec.get("ms_per_pub"))
        recs.append({
            "t_s": float(t_s),
            "frames": int(frames_v) if isinstance(frames_v, (int, float)) else None,
            "ms_pub": float(ms_v) if isinstance(ms_v, (int, float)) and math.isfinite(float(ms_v)) else None,
        })
    return recs


def _weighted_ms_pub(win_recs: list[dict]) -> float | None:
    """Calcula la media ponderada por frames (o media simple si no hay frames > 0)."""
    if not win_recs:
        return None
    weighted = [
        (r["frames"], r["ms_pub"])
        for r in win_recs
        if r["frames"] is not None and r["frames"] > 0 and r["ms_pub"] is not None and r["ms_pub"] > 0
    ]
    if weighted:
        total_frames = sum(f for f, _ in weighted)
        if total_frames > 0:
            return round(sum(f * ms for f, ms in weighted) / total_frames, 3)
    ms_vals = [r["ms_pub"] for r in win_recs if r["ms_pub"] is not None and r["ms_pub"] > 0]
    if ms_vals:
        return round(statistics.mean(ms_vals), 3)
    return None


def compute_fps_window_ms_pub(
    fps_path: Path,
    start_s: float = 60.0,
    end_s: float = 110.0,
) -> float | None:
    """Calcula ms/pub ponderado por fotogramas en [start_s, end_s] desde el primer fps.jsonl."""
    recs = _read_fps_jsonl_records(fps_path)
    if not recs:
        return None
    t0 = recs[0]["t_s"]
    win_recs = [r for r in recs if start_s <= (r["t_s"] - t0) <= end_s]
    return _weighted_ms_pub(win_recs)


def compute_fps_aligned_window(
    fps_path: Path,
    load_ms_threshold: float = 20.0,
    offset_start_s: float = 30.0,
    offset_end_s: float = 80.0,
) -> dict:
    """Ventana [+30s, +80s] desde la ultima muestra con ms_pub < 20 (fin de carga)."""
    recs = _read_fps_jsonl_records(fps_path)
    if not recs:
        return {
            "ms_pub": None,
            "anchor_t_s": None,
            "window_start_s": None,
            "window_end_s": None,
            "last_t_s": None,
            "short": False,
            "status": "SIN_FPS",
        }
    anchor_recs = [r for r in recs if r["ms_pub"] is not None and r["ms_pub"] < load_ms_threshold]
    if not anchor_recs:
        return {
            "ms_pub": None,
            "anchor_t_s": None,
            "window_start_s": None,
            "window_end_s": None,
            "last_t_s": recs[-1]["t_s"],
            "short": False,
            "status": "SIN_ANCLA",
        }
    anchor_t = anchor_recs[-1]["t_s"]
    win_start = anchor_t + offset_start_s
    win_end = anchor_t + offset_end_s
    last_t = recs[-1]["t_s"]
    is_short = (last_t + 1e-6) < win_end
    win_recs = [r for r in recs if win_start <= r["t_s"] <= win_end]
    ms_pub = _weighted_ms_pub(win_recs)
    if ms_pub is None:
        status = "CORTA" if is_short else "SIN_MUESTRAS"
    elif is_short:
        status = "CORTA"
    else:
        status = "OK"
    return {
        "ms_pub": ms_pub,
        "anchor_t_s": round(anchor_t, 3),
        "window_start_s": round(win_start, 3),
        "window_end_s": round(win_end, 3),
        "last_t_s": round(last_t, 3),
        "short": is_short,
        "status": status,
    }


def summarize_tanda_results(
    base_dir: Path,
    meta: dict | None = None,
    control_hint: str | None = None,
    start_s: float = 60.0,
    end_s: float = 110.0,
) -> tuple[dict, Path, Path]:
    """Calcula resumen por pasada y variante en ventana fija y escribe resultado.txt y resultado.json."""
    groups = discover_run_groups(base_dir, meta=meta, control_hint=control_hint)
    pass_rows: list[dict] = []
    variant_rows: list[dict] = []

    remote_to_bid = {
        n.get("remote"): n.get("build_id")
        for n in ((meta or {}).get("nros") or [])
        if n.get("remote") and n.get("build_id")
    }
    launched_by_build: dict[str, set[str]] = {}
    for rs in (meta or {}).get("run_sessions") or []:
        bid_rs = remote_to_bid.get(rs.get("remote"))
        if bid_rs:
            launched_by_build.setdefault(bid_rs, set()).update(rs.get("sessions") or [])

    unexpected_runs: list[dict] = list((meta or {}).get("unexpected_runs") or [])
    seen_unexpected = {(u.get("build_id"), u.get("run")) for u in unexpected_runs}

    for g in groups:
        bid = g["build_id"]
        all_run_dirs = sorted(g.get("run_dirs") or [], key=_run_sort_key)
        launched = launched_by_build.get(bid)
        run_dirs: list[Path] = []
        for rd in all_run_dirs:
            if (bid, rd.name) in seen_unexpected or (launched is not None and rd.name not in launched):
                if (bid, rd.name) not in seen_unexpected:
                    try:
                        hora = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(rd.stat().st_mtime))
                    except OSError:
                        hora = "desconocida"
                    unexpected_runs.append({
                        "build_id": bid,
                        "run": rd.name,
                        "hora": hora,
                        "remote": f"{REMOTE_RUNS_ROOT}/{bid}/{rd.name}",
                    })
                    seen_unexpected.add((bid, rd.name))
                continue
            run_dirs.append(rd)

        valid_vals: list[float] = []
        valid_aligned_vals: list[float] = []
        for idx, run_dir in enumerate(run_dirs, 1):
            fps_file = run_dir / "fps.jsonl"
            ms_pub = compute_fps_window_ms_pub(fps_file, start_s=start_s, end_s=end_s)
            aligned_info = compute_fps_aligned_window(fps_file)
            aligned_ms = aligned_info["ms_pub"]
            if ms_pub is not None:
                valid_vals.append(ms_pub)
            if aligned_ms is not None:
                valid_aligned_vals.append(aligned_ms)
            pass_rows.append({
                "variant": g["name"],
                "build_id": bid,
                "is_control": bool(g.get("is_control")),
                "pass_index": idx,
                "run_dir": run_dir.name,
                "ms_pub": ms_pub,
                "aligned_ms_pub": aligned_ms,
                "aligned_short": bool(aligned_info["short"]),
                "aligned_status": aligned_info["status"],
                "aligned_anchor_t_s": aligned_info["anchor_t_s"],
                "status": "OK" if ms_pub is not None else "SIN_FPS",
            })
        mean_ms = round(statistics.mean(valid_vals), 3) if valid_vals else None
        aligned_mean_ms = round(statistics.mean(valid_aligned_vals), 3) if valid_aligned_vals else None
        variant_rows.append({
            "variant": g["name"],
            "build_id": bid,
            "is_control": bool(g.get("is_control")),
            "total_passes": len(run_dirs),
            "valid_passes": len(valid_vals),
            "valid_aligned_passes": len(valid_aligned_vals),
            "mean_ms_pub": mean_ms,
            "aligned_mean_ms_pub": aligned_mean_ms,
            "diff_vs_control_ms": None,
            "diff_vs_control_pct": None,
            "aligned_diff_vs_control_ms": None,
            "aligned_diff_vs_control_pct": None,
        })

    ctrl_row = next((v for v in variant_rows if v["is_control"]), variant_rows[0] if variant_rows else None)
    ctrl_mean = ctrl_row["mean_ms_pub"] if ctrl_row else None
    ctrl_aligned_mean = ctrl_row["aligned_mean_ms_pub"] if ctrl_row else None
    has_multi = len(variant_rows) > 1
    if has_multi and ctrl_mean is not None:
        for v in variant_rows:
            if v["mean_ms_pub"] is not None:
                diff_ms = round(v["mean_ms_pub"] - ctrl_mean, 3)
                v["diff_vs_control_ms"] = diff_ms
                v["diff_vs_control_pct"] = round(100.0 * diff_ms / ctrl_mean, 2) if ctrl_mean else None
    if has_multi and ctrl_aligned_mean is not None:
        for v in variant_rows:
            if v["aligned_mean_ms_pub"] is not None:
                diff_a_ms = round(v["aligned_mean_ms_pub"] - ctrl_aligned_mean, 3)
                v["aligned_diff_vs_control_ms"] = diff_a_ms
                v["aligned_diff_vs_control_pct"] = (
                    round(100.0 * diff_a_ms / ctrl_aligned_mean, 2) if ctrl_aligned_mean else None
                )

    lines: list[str] = [f"RESUMEN TANDA (clasica {start_s:.1f}s-{end_s:.1f}s | alineada +30s..+80s tras ultima <20ms):"]
    lines.append("PASADAS:")
    for p in pass_rows:
        if p["ms_pub"] is None and p["aligned_ms_pub"] is None:
            lines.append(f"  {p['variant']} #{p['pass_index']} ({p['run_dir']}): SIN_FPS")
            continue
        cls_s = f"{p['ms_pub']:.3f} ms/pub" if p["ms_pub"] is not None else "n/a"
        short_tag = " [CORTA]" if p.get("aligned_short") else ""
        if p["aligned_ms_pub"] is not None:
            aln_s = f"{p['aligned_ms_pub']:.3f} ms/pub{short_tag}"
        else:
            aln_s = f"{p['aligned_status']}{short_tag}"
        lines.append(f"  {p['variant']} #{p['pass_index']} ({p['run_dir']}): clasica={cls_s} | alineada={aln_s}")
    lines.append("VARIANTES:")
    for v in variant_rows:
        cls_mean_s = f"{v['mean_ms_pub']:.3f} ms/pub" if v["mean_ms_pub"] is not None else "SIN_FPS"
        aln_mean_s = f"{v['aligned_mean_ms_pub']:.3f} ms/pub" if v["aligned_mean_ms_pub"] is not None else "n/a"
        ctrl_tag = " [CONTROL]" if v["is_control"] else ""
        diff_s = ""
        if has_multi and not v["is_control"]:
            if v["aligned_diff_vs_control_ms"] is not None and v["aligned_diff_vs_control_pct"] is not None:
                diff_s = f" | diff_alineada={v['aligned_diff_vs_control_ms']:+.3f} ms ({v['aligned_diff_vs_control_pct']:+.2f}%)"
            elif v["diff_vs_control_ms"] is not None and v["diff_vs_control_pct"] is not None:
                diff_s = f" | diff={v['diff_vs_control_ms']:+.3f} ms ({v['diff_vs_control_pct']:+.2f}%)"
            else:
                diff_s = " | diff=n/a"
        lines.append(
            f"  {v['variant']}{ctrl_tag}: clasica={cls_mean_s} ({v['valid_passes']}/{v['total_passes']} pasadas) | "
            f"alineada={aln_mean_s} ({v['valid_aligned_passes']}/{v['total_passes']} pasadas){diff_s}"
        )
    if unexpected_runs:
        lines.append("AVISOS (/me1/runs no lanzados por esta tanda):")
        for u in unexpected_runs:
            lines.append(
                f"  AVISO: {u['build_id']}/{u['run']} (hora={u['hora']}) - no incluido en la media"
            )

    resumen_text = "\n".join(lines) + "\n"
    txt_path = base_dir / "resultado.txt"
    json_path = base_dir / "resultado.json"
    txt_path.write_text(resumen_text, encoding="utf-8")
    json_payload = {
        "window_start_s": start_s,
        "window_end_s": end_s,
        "passes": pass_rows,
        "variants": variant_rows,
        "unexpected_runs": unexpected_runs,
    }
    json_path.write_text(json.dumps(json_payload, indent=2) + "\n", encoding="utf-8")
    return {
        **json_payload,
        "text": resumen_text,
    }, txt_path, json_path


def classify_phase_delta(delta_ms: float | None) -> str:
    """Clasifica P - C (ms) en una escena para decidir parada o segunda ronda."""
    if delta_ms is None:
        return "SIN_METRICAS"
    if delta_ms > FASES_WORSE_STOP_MS:
        return "EMPEORA"
    if FASES_ROUND2_MIN_DELTA_MS <= delta_ms <= FASES_ROUND2_MAX_DELTA_MS:
        return "DUDOSO_R2"
    if delta_ms < -FASES_CLEAR_IMPROVE_MS:
        return "MEJORA_CLARA"
    return "NEUTRO"


def _find_latest_session_dir(
    scene_dir: Path,
    specs: list[NroSpec],
    run_sessions: list[dict],
    is_control: bool,
) -> Path | None:
    target_spec = next((s for s in specs if s.is_control == is_control), None)
    if target_spec is None:
        return None
    for rs in reversed(run_sessions):
        if rs.get("remote") == target_spec.remote_path and rs.get("sessions"):
            sid = rs["sessions"][-1]
            cand = scene_dir / target_spec.build_id / sid
            if cand.is_dir():
                return cand
    return None


def _extract_over50_from_dir(run_dir: Path | None, informe_mod=None) -> int | None:
    """Extrae frames_over_50 de un run desde pub-times.bin o slow-frames.jsonl."""
    if run_dir is None or not run_dir.is_dir():
        return None
    mod = informe_mod if informe_mod is not None else _load_informe()
    run_metrics = analyze_single_run(run_dir)
    win = run_metrics.window if isinstance(run_metrics.window, dict) else {}
    slow = mod._extract_slow_stats(run_dir, win)
    val = slow.get("frames_over_50")
    return int(val) if val is not None else None


def _finalize_scene_outputs(
    scene_dir: Path,
    scene_meta: dict,
    informe_mod,
    noise_floor_ms: float,
) -> tuple[list[NroVerdict], dict, int]:
    (scene_dir / "tanda-meta.json").write_text(json.dumps(scene_meta, indent=2) + "\n", encoding="utf-8")
    hung_set = set(scene_meta.get("hung_builds", []))
    verdicts, verdict_path, rc = judge_directory(
        scene_dir,
        meta=scene_meta,
        hung_builds=hung_set,
        noise_floor_ms=noise_floor_ms,
    )
    for v in verdicts:
        print(format_verdict_line(v))
    print(f"VEREDICTO ({scene_dir.name}): {verdict_path} (rc={rc})")
    _, txt_path, json_path = informe_mod.generate_report(
        scene_dir,
        meta=scene_meta,
        hung_builds=hung_set,
        noise_floor_ms=noise_floor_ms,
    )
    print(f"INFORME ({scene_dir.name}): {txt_path} | {json_path}")
    resumen_info, res_txt_path, res_json_path = summarize_tanda_results(
        scene_dir,
        meta=scene_meta,
    )
    print(resumen_info["text"], end="")
    print(f"RESULTADO ({scene_dir.name}): {res_txt_path} | {res_json_path}")
    return verdicts, resumen_info, rc


def ejecutar_tanda_fases(
    args: argparse.Namespace,
    out_dir: Path,
    informe_mod,
    cold_vkpc_runs: list[int],
    walk_runs: list[int],
    restore_save: bool,
) -> tuple[dict, int]:
    """Ejecuta medida por fases: Normandy C P -> (si <= +0.3ms) Eden C P -> 2a ronda P C si [-1.5, -0.3]ms."""
    if args.nro_c is None or args.nro_p is None:
        raise ValueError("--fases requiere --c y --p (o usa --orden explicito)")
    if args.nros:
        raise ValueError("No combines NROs posicionales con --fases; usa --c y --p")
    if args.comparar_controles:
        raise ValueError("--fases es incompatible con --comparar-controles")
    if args.eden_pan:
        raise ValueError("--fases gestiona Normandy y Eden automaticamente; no uses --eden-pan")
    if walk_runs:
        raise ValueError("--fases es incompatible con --walk-runs")
    if args.modo != "tanda":
        raise ValueError("--fases requiere --modo tanda")

    out_dir.mkdir(parents=True, exist_ok=True)
    criterio = getattr(args, "criterio", "media") or "media"
    expect_specs = parse_expect_specs(args.expect)
    phases_log: dict[str, dict] = {}
    scene_metas: dict[str, dict] = {}
    total_passes_done = 0

    def _run_scene_round(
        scene_name: str,
        eden_pan: bool,
        round_letters: list[str],
        scene_dir: Path,
        existing_meta: dict | None = None,
    ) -> tuple[dict, dict, Path | None, Path | None]:
        nonlocal total_passes_done
        specs = resolve_orden_specs(args.nro_p, args.nro_c, round_letters)
        round_label = "r1" if existing_meta is None else "r2"
        write_tanda_state(
            out_dir,
            tanda_name=args.tanda,
            pid=os.getpid(),
            status="running",
            current_pass=total_passes_done,
            total_passes=max(total_passes_done + len(round_letters), 2),
            current_nro=f"{scene_name}:{round_label}:{' '.join(round_letters)}",
        )
        if existing_meta is None:
            scene_meta = preparar(
                tanda_name=f"{args.tanda}-{scene_name}",
                specs=specs,
                modo="tanda",
                reps=args.reps,
                out_dir=scene_dir,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
                max_nros=max(4, args.max_nros),
                send_go_flag=not args.no_go_flag,
                backup_save=not args.sin_backup_save,
                use_plugin_recover=args.use_plugin_recover,
                restore_save=restore_save,
                savedata_dir=args.savedata_dir,
                cold_vkpc_runs=cold_vkpc_runs,
                walk_runs=walk_runs,
                eden_pan=eden_pan,
                comparar_controles=False,
                sin_control_cierre=True,
                orden=round_letters,
                force_defer_per_run=True,
            )
            exec_meta = scene_meta
            prev_sessions_snapshot: dict[str, list[str]] = {
                k: list(v) for k, v in (scene_meta.get("pre_sessions") or {}).items()
            }
        else:
            scene_meta = existing_meta
            prev_sessions_snapshot = {
                k: list(v) for k, v in (scene_meta.get("pre_sessions") or {}).items()
            }
            remote_to_bid = {
                n.get("remote"): n.get("build_id")
                for n in (scene_meta.get("nros") or [])
                if n.get("remote") and n.get("build_id")
            }
            for rs in scene_meta.get("run_sessions") or []:
                bid_rs = remote_to_bid.get(rs.get("remote"))
                if bid_rs:
                    merged = set(prev_sessions_snapshot.get(bid_rs, []))
                    merged.update(rs.get("sessions") or [])
                    prev_sessions_snapshot[bid_rs] = sorted(merged)
            round_lista = build_lista_lines(
                specs,
                modo="tanda",
                reps=args.reps,
                max_nros=max(4, args.max_nros),
                sin_control_cierre=True,
                orden=round_letters,
            )
            exec_meta = {
                **scene_meta,
                "lista": round_lista,
                "orden": round_letters,
                "pre_sessions": prev_sessions_snapshot,
                "run_sessions": [],
                "unexpected_runs": [],
                "retried_startup_runs": [],
            }

        wait_res = ejecutar_con_restore(
            meta=exec_meta,
            specs=specs,
            out_dir=scene_dir,
            host=args.host,
            port=args.port,
            timeout=args.timeout,
            poll_interval_s=args.poll_interval,
            timeout_run_s=args.timeout_run_s,
            stall_timeout_s=args.stall_timeout_s,
            kill_cmd=args.kill_cmd,
            use_plugin_recover=args.use_plugin_recover,
            recover_seq=args.recover_seq,
            restore_save=restore_save,
            savedata_dir=args.savedata_dir,
            cold_vkpc_runs=cold_vkpc_runs,
            walk_runs=walk_runs,
            eden_pan=eden_pan,
            expect_specs=expect_specs,
            stop_on_first_p_fail=(existing_meta is None),
        )
        round_sessions = list(exec_meta.get("run_sessions") or [])
        total_passes_done += len(round_sessions)

        if wait_res.get("launcher_not_active"):
            scene_meta["launcher_not_active"] = True
            scene_meta["recover_failure"] = wait_res.get("recover_failure", "LANZADOR_NO_ACTIVO")
        if wait_res.get("recover_failure"):
            scene_meta["recover_failure"] = wait_res["recover_failure"]
        if wait_res.get("early_stop_reason"):
            scene_meta["early_stop_reason"] = wait_res["early_stop_reason"]

        hung_merged = sorted(set(scene_meta.get("hung_builds", [])) | set(wait_res.get("hung_builds", [])))
        rec_merged = sorted(set(scene_meta.get("recovered_builds", [])) | set(wait_res.get("recovered_builds", [])))
        scene_meta["hung_builds"] = hung_merged
        scene_meta["recovered_builds"] = rec_merged
        scene_meta["recoveries"] = list(scene_meta.get("recoveries", [])) + list(wait_res.get("recoveries", []))

        if existing_meta is not None:
            combined_rs = list(scene_meta.get("run_sessions") or [])
            offset = len(combined_rs)
            for idx_r, rs in enumerate(round_sessions, 1):
                combined_rs.append({**rs, "run_index": offset + idx_r})
            scene_meta["run_sessions"] = combined_rs
            scene_meta["lista"] = list(scene_meta.get("lista", [])) + list(exec_meta.get("lista", []))
            scene_meta["orden"] = list(scene_meta.get("orden") or []) + list(round_letters)
            if exec_meta.get("retried_startup_runs"):
                scene_meta.setdefault("retried_startup_runs", []).extend(exec_meta["retried_startup_runs"])

        try:
            recoger(
                meta=exec_meta,
                specs=specs,
                out_dir=scene_dir,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
                archivar=args.archivar,
            )
        except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
            if not scene_meta.get("recover_failure"):
                raise
            print(f"AVISO: recogida incompleta tras fallo de recover ({scene_name}): {exc}", file=sys.stderr)

        if exec_meta.get("unexpected_runs"):
            scene_meta.setdefault("unexpected_runs", []).extend(exec_meta["unexpected_runs"])

        c_dir = _find_latest_session_dir(scene_dir, specs, round_sessions, is_control=True)
        p_dir = _find_latest_session_dir(scene_dir, specs, round_sessions, is_control=False)
        return scene_meta, wait_res, c_dir, p_dir

    def _eval_round1(scene_name: str, scene_meta: dict, wait_res: dict, c_dir: Path | None, p_dir: Path | None) -> dict:
        specs_tmp = resolve_orden_specs(args.nro_p, args.nro_c, ["C", "P"])
        p_spec = next(s for s in specs_tmp if not s.is_control)
        hung_set = set(wait_res.get("hung_builds", []))
        if not wait_res.get("finished") or p_spec.build_id in hung_set:
            return {"ok": False, "status": "CUELGUE", "reason": wait_res.get("recover_failure") or "CUELGUE"}
        if wait_res.get("early_stop_reason"):
            reason = wait_res["early_stop_reason"]
            st = "CUELGUE" if "CUELGUE" in reason else "IMAGEN_FAIL"
            return {"ok": False, "status": st, "reason": reason}
        if p_dir is None or not p_dir.is_dir():
            return {"ok": False, "status": "CUELGUE", "reason": "SIN_RUN_P"}
        smoke_ok, smoke_reason, img_lbl = _check_p_smoke_and_image(p_dir, c_dir)
        if not smoke_ok:
            st = "CUELGUE" if "CUELGUE" in smoke_reason else "IMAGEN_FAIL"
            return {"ok": False, "status": st, "reason": smoke_reason, "imagen": img_lbl}
        ms_c = _effective_run_ms_from_dir(c_dir) if (c_dir is not None and c_dir.is_dir()) else None
        ms_p = _effective_run_ms_from_dir(p_dir)
        delta_ms = round(ms_p - ms_c, 3) if (ms_p is not None and ms_c is not None) else None
        over50_c = _extract_over50_from_dir(c_dir, informe_mod)
        over50_p = _extract_over50_from_dir(p_dir, informe_mod)
        delta_over50 = (over50_p - over50_c) if (over50_p is not None and over50_c is not None) else None
        cls = classify_phase_delta(delta_ms)
        fluidez_override = False
        if criterio == "fluidez" and cls == "EMPEORA" and delta_over50 is not None and delta_over50 < 0:
            cls = "MEJORA_FLUIDEZ"
            fluidez_override = True
        revisar_capturas = _is_image_review_label(img_lbl)
        return {
            "ok": True,
            "status": cls,
            "ms_c_r1": round(ms_c, 3) if ms_c is not None else None,
            "ms_p_r1": round(ms_p, 3) if ms_p is not None else None,
            "delta_r1_ms": delta_ms,
            "over50_c_r1": over50_c,
            "over50_p_r1": over50_p,
            "delta_over50_r1": delta_over50,
            "fluidez_override": fluidez_override,
            "imagen": img_lbl,
            "revisar_capturas": revisar_capturas,
            "rondas": 1,
        }

    # --- Fase 1: Normandy Ronda 1 (C P) ---
    norm_dir = out_dir / "normandy"
    norm_meta, norm_w1, norm_c1, norm_p1 = _run_scene_round("normandy", False, ["C", "P"], norm_dir)
    scene_metas["normandy"] = norm_meta
    norm_eval = _eval_round1("normandy", norm_meta, norm_w1, norm_c1, norm_p1)
    phases_log["normandy"] = norm_eval

    veredicto_global = "IGUAL"
    final_rc = 0
    stop_after_normandy = False

    if not norm_eval["ok"]:
        veredicto_global = norm_eval["status"]
        final_rc = 1
        stop_after_normandy = True
        print(f"FASES: Normandy fallo en primera pasada ({norm_eval['reason']}); se para aqui.")
    elif norm_eval["status"] == "SIN_METRICAS":
        veredicto_global = "SIN_METRICAS"
        final_rc = 1
        stop_after_normandy = True
        print("FASES: Normandy sin metricas de ms/pub; se para aqui.")
    elif norm_eval["status"] == "MEJORA_FLUIDEZ":
        print(
            f"FASES: Normandy delta={norm_eval['delta_r1_ms']:+.3f} ms (> +{FASES_WORSE_STOP_MS:.3f} ms), "
            f"pero >50ms baja {norm_eval['over50_c_r1']}->{norm_eval['over50_p_r1']} "
            f"({norm_eval['delta_over50_r1']:+d}) con --criterio fluidez -> continua a Eden."
        )
    elif norm_eval["status"] == "EMPEORA":
        veredicto_global = "NO_SE_QUEDA"
        final_rc = 1
        stop_after_normandy = True
        print(
            f"FASES: Normandy delta={norm_eval['delta_r1_ms']:+.3f} ms (> +{FASES_WORSE_STOP_MS:.3f} ms) "
            "-> NO SE QUEDA; se omite Eden."
        )

    # --- Fase 2: Eden Ronda 1 (C P) ---
    if not stop_after_normandy:
        eden_dir = out_dir / "eden"
        eden_meta, eden_w1, eden_c1, eden_p1 = _run_scene_round("eden", True, ["C", "P"], eden_dir)
        scene_metas["eden"] = eden_meta
        eden_eval = _eval_round1("eden", eden_meta, eden_w1, eden_c1, eden_p1)
        phases_log["eden"] = eden_eval

        if not eden_eval["ok"]:
            veredicto_global = eden_eval["status"]
            final_rc = 1
            print(f"FASES: Eden fallo en primera pasada ({eden_eval['reason']}); se para aqui.")
        elif eden_eval["status"] == "SIN_METRICAS":
            veredicto_global = "SIN_METRICAS"
            final_rc = 1
            print("FASES: Eden sin metricas de ms/pub; se para aqui.")
        elif eden_eval["status"] == "MEJORA_FLUIDEZ":
            print(
                f"FASES: Eden delta={eden_eval['delta_r1_ms']:+.3f} ms (> +{FASES_WORSE_STOP_MS:.3f} ms), "
                f"pero >50ms baja {eden_eval['over50_c_r1']}->{eden_eval['over50_p_r1']} "
                f"({eden_eval['delta_over50_r1']:+d}) con --criterio fluidez -> no para."
            )
        elif eden_eval["status"] == "EMPEORA":
            veredicto_global = "NO_SE_QUEDA"
            final_rc = 1
            print(
                f"FASES: Eden delta={eden_eval['delta_r1_ms']:+.3f} ms (> +{FASES_WORSE_STOP_MS:.3f} ms) "
                "-> NO SE QUEDA; se omite segunda ronda."
            )
        else:
            # --- Fase 3: Segunda ronda (P C) condicional en [-1.5, -0.3] ms ---
            if norm_eval["status"] == "DUDOSO_R2":
                print(
                    f"FASES: Normandy delta={norm_eval['delta_r1_ms']:+.3f} ms en [-1.5, -0.3] -> "
                    "se lanza 2a ronda (P C) en Normandy."
                )
                norm_meta, norm_w2, _, _ = _run_scene_round(
                    "normandy", False, ["P", "C"], norm_dir, existing_meta=norm_meta
                )
                norm_eval["rondas"] = 2
                if not norm_w2.get("finished"):
                    veredicto_global = "CUELGUE"
                    final_rc = 1
            if final_rc == 0 and eden_eval["status"] == "DUDOSO_R2":
                print(
                    f"FASES: Eden delta={eden_eval['delta_r1_ms']:+.3f} ms en [-1.5, -0.3] -> "
                    "se lanza 2a ronda (P C) en Eden."
                )
                eden_meta, eden_w2, _, _ = _run_scene_round(
                    "eden", True, ["P", "C"], eden_dir, existing_meta=eden_meta
                )
                eden_eval["rondas"] = 2
                if not eden_w2.get("finished"):
                    veredicto_global = "CUELGUE"
                    final_rc = 1

    # --- Cierre y resumen por escena + global ---
    scene_verdicts: dict[str, list[NroVerdict]] = {}
    for sc_name, sc_meta in scene_metas.items():
        sc_dir = out_dir / sc_name
        verdicts, _, sc_rc = _finalize_scene_outputs(sc_dir, sc_meta, informe_mod, args.ruido_min)
        scene_verdicts[sc_name] = verdicts
        only_revisar_img = (
            sc_rc != 0
            and not sc_meta.get("recover_failure")
            and all(
                (not v.needs_review)
                or (
                    _is_only_revisar_imagen(v.imagen)
                    and v.estado not in (
                        "CUELGUE",
                        "EMPEORA",
                        "SIN_METRICAS",
                        "COLD_CACHE_MISMATCH",
                        "NO_VALIDO",
                        "LANZADOR_NO_ACTIVO",
                    )
                )
                for v in verdicts
            )
        )
        only_fluidez_worse_ms = (
            sc_rc != 0
            and criterio == "fluidez"
            and phases_log.get(sc_name, {}).get("status") == "MEJORA_FLUIDEZ"
            and not sc_meta.get("recover_failure")
            and all(
                (not v.needs_review)
                or (
                    v.estado == "EMPEORA"
                    and (v.imagen == "IMAGEN_OK" or _is_only_revisar_imagen(v.imagen))
                )
                or (
                    _is_only_revisar_imagen(v.imagen)
                    and v.estado not in (
                        "CUELGUE",
                        "EMPEORA",
                        "SIN_METRICAS",
                        "COLD_CACHE_MISMATCH",
                        "NO_VALIDO",
                        "LANZADOR_NO_ACTIVO",
                    )
                )
                for v in verdicts
            )
        )
        if sc_rc != 0 and not only_revisar_img and not only_fluidez_worse_ms and final_rc == 0:
            final_rc = sc_rc

    if final_rc == 0 and "normandy" in phases_log and "eden" in phases_log:
        n_st = phases_log["normandy"].get("status")
        e_st = phases_log["eden"].get("status")
        if n_st == "MEJORA_CLARA" and e_st == "MEJORA_CLARA":
            veredicto_global = "MEJORA_CLARA"
        elif n_st == "MEJORA_FLUIDEZ" or e_st == "MEJORA_FLUIDEZ":
            veredicto_global = "MEJORA_FLUIDEZ"
        elif any(v.estado == "MEJORA" for vs in scene_verdicts.values() for v in vs if not v.is_control):
            veredicto_global = "MEJORA"
        elif n_st in ("DUDOSO_R2", "MEJORA_CLARA") or e_st in ("DUDOSO_R2", "MEJORA_CLARA"):
            veredicto_global = "MEJORA"
        else:
            veredicto_global = "IGUAL"

    revisar_scenes = [sc_name for sc_name, info in phases_log.items() if info.get("revisar_capturas")]
    summary_payload = {
        "tanda": args.tanda,
        "modo": "fases",
        "criterio": criterio,
        "veredicto_global": veredicto_global,
        "rc": final_rc,
        "revisar_capturas": bool(revisar_scenes),
        "revisar_fable": bool(revisar_scenes),
        "revisar_escenas": revisar_scenes,
        "thresholds_ms": {
            "worse_stop_gt": FASES_WORSE_STOP_MS,
            "round2_min": FASES_ROUND2_MIN_DELTA_MS,
            "round2_max": FASES_ROUND2_MAX_DELTA_MS,
            "clear_improve_lt": -FASES_CLEAR_IMPROVE_MS,
        },
        "scenes": phases_log,
    }
    summary_lines = [f"FASES RESUMEN ({args.tanda}): VEREDICTO={veredicto_global} (rc={final_rc}) | criterio={criterio}"]
    if revisar_scenes:
        summary_lines.append(f"  NOTA: revisar capturas (para Fable) en: {', '.join(revisar_scenes)}")
    for sc_name, info in phases_log.items():
        d_str = f"{info['delta_r1_ms']:+.3f} ms" if info.get("delta_r1_ms") is not None else "n/a"
        over50_str = (
            f" | >50ms={info['over50_c_r1']}->{info['over50_p_r1']} ({info['delta_over50_r1']:+d})"
            if info.get("delta_over50_r1") is not None
            else ""
        )
        rev_str = " | revisar capturas (Fable)" if info.get("revisar_capturas") else ""
        summary_lines.append(
            f"  {sc_name}: status={info.get('status')} | r1_delta={d_str}{over50_str} | rondas={info.get('rondas', 1)}{rev_str}"
        )
    summary_text = "\n".join(summary_lines) + "\n"
    (out_dir / "fases-resumen.txt").write_text(summary_text, encoding="utf-8")
    (out_dir / "fases-resumen.json").write_text(json.dumps(summary_payload, indent=2) + "\n", encoding="utf-8")
    print(summary_text, end="")
    return summary_payload, final_rc


def build_parser() -> argparse.ArgumentParser:
    sw2 = load_sw2_ftp()
    p = argparse.ArgumentParser(
        prog="tanda.py",
        description="Suite de tandas en consola Switch 2 (FTP + veredicto determinista)",
    )
    p.add_argument("nros", nargs="*", type=Path, help="NROs locales (control primero, candidatas de menor a mayor riesgo)")
    p.add_argument("--tanda", help="Nombre de la tanda (salida en out/banco/<tanda>/)")
    p.add_argument("--p", dest="nro_p", type=Path, default=None, help="NRO candidato/prueba para --orden")
    p.add_argument("--c", dest="nro_c", type=Path, default=None, help="NRO control para --orden")
    p.add_argument("--orden", nargs="+", default=None, help="Orden explicito de pasadas con letras P y/o C (desactiva --fases; ej. --orden P C C P)")
    p.add_argument(
        "--fases",
        action=argparse.BooleanOptionalAction,
        default=True,
        help=(
            "Medida por fases (activado por defecto): Normandy C P, luego Eden C P si no empeora >0.3 ms, "
            "y segunda ronda P C solo si la diferencia esta entre -1.5 y -0.3 ms. "
            "Usa --no-fases o --orden explicito para desactivarlo."
        ),
    )
    p.add_argument(
        "--criterio",
        choices=("media", "fluidez"),
        default="media",
        help=(
            "Criterio de corte entre escenas/rondas en --fases: "
            "media (defecto, para si P - C > +0.3 ms) o fluidez "
            "(no para por empeorar ms/pub si bajan los fotogramas >50 ms respecto al control)."
        ),
    )
    p.add_argument("--estado", action="store_true", help="Consulta el estado de la tanda (pasada N de M o resultado final) sin relanzar")
    p.add_argument("--worker", action="store_true", help=argparse.SUPPRESS)
    p.add_argument("--foreground", action="store_true", help="Ejecuta en primer plano sin relanzar como proceso independiente")
    p.add_argument("--expect", action="append", default=[], metavar="CLAVE=MIN:MAX", help="Verifica clave=min:max en [ORBIS_*]/[CP_*] del primer run de cada NRO; corta repeticiones si falla")
    p.add_argument("--modo", choices=("humo", "tanda"), default="tanda", help="humo (control x1) o tanda (control + candidatos xN)")
    p.add_argument("--reps", type=int, default=DEFAULT_REPS_TANDA, help=f"Repeticiones en --modo tanda (defecto: {DEFAULT_REPS_TANDA})")
    p.add_argument("--max-nros", type=int, default=DEFAULT_MAX_TANDA_NROS, help=f"Limite de NROs en lista.txt (defecto: {DEFAULT_MAX_TANDA_NROS}, 0=sin limite)")
    p.add_argument("--no-go-flag", action="store_true", help="No subir /switch/tanda/go.flag tras preparar la tanda")
    p.add_argument("--sin-backup-save", action="store_true", help="Omitir copia de seguridad de /me1/savedata antes de la tanda")
    p.add_argument("--no-restore-save", action="store_true", help="No restaurar /me1/savedata desde el respaldo antes de cada run (#837)")
    p.add_argument("--savedata-dir", type=Path, default=None, help="Directorio local de savedata alternativo (ej. Eden Prime) a restaurar antes de cada run; restaura el backup original al terminar")
    p.add_argument("--solo-juzgar", type=Path, help="Juzga runs locales en <dir> sin usar FTP")
    p.add_argument("--control", help="Nombre o build_id del control en --solo-juzgar")
    p.add_argument("--ruido-min", type=float, default=MIN_MS_PUB_NOISE_FLOOR, help=f"Suelo minimo de ruido ms/pub (defecto: {MIN_MS_PUB_NOISE_FLOOR})")
    p.add_argument("--host", default=sw2.DEFAULT_HOST, help=f"Host FTP (defecto: {sw2.DEFAULT_HOST})")
    p.add_argument("--port", type=int, default=sw2.DEFAULT_PORT, help=f"Puerto FTP (defecto: {sw2.DEFAULT_PORT})")
    p.add_argument("--timeout", type=float, default=sw2.DEFAULT_TIMEOUT, help=f"Timeout FTP en s (defecto: {sw2.DEFAULT_TIMEOUT})")
    p.add_argument("--poll-interval", type=float, default=POLL_INTERVAL_S, help=f"Intervalo de consulta en s (defecto: {POLL_INTERVAL_S})")
    p.add_argument("--timeout-run-s", "--timeout-nro", dest="timeout_run_s", type=float, default=DEFAULT_TIMEOUT_NRO_S, help=f"Timeout total por run en s (defecto: {DEFAULT_TIMEOUT_NRO_S})")
    p.add_argument("--kill-cmd", default=None, help="Hook opcional si un NRO se cuelga (soporta {nro}, {remote}, {build_id}, {tanda})")
    p.add_argument("--stall-timeout-s", type=float, default=STALL_TIMEOUT_S, help=f"Timeout sin crecimiento de archivos del run en s (defecto: {STALL_TIMEOUT_S})")
    p.add_argument("--use-plugin-recover", action="store_true", help="Ante CUELGUE, verifica ping del plugin kaiHEN y ejecuta kill-app + recover-launcher")
    p.add_argument("--recover-seq", default=plugin_ctl.DEFAULT_RECOVER_SEQ, help=f"Secuencia para --use-plugin-recover (defecto: {plugin_ctl.DEFAULT_RECOVER_SEQ})")
    p.add_argument("--archivar", action="store_true", help="Archiva runs recogidos via sw2_ftp archive-batch + rmd-empty")
    p.add_argument("--cold-vkpc-runs", default=None, help="Indices de run 1-based con cache vkpc.bin en frio (ej. 3,4)")
    p.add_argument("--walk-runs", default=None, help="Indices de run 1-based con paseo activado via /switch/me1-walk.enable (ej. 3,4)")
    p.add_argument("--eden-pan", action="store_true", help="Activa guion de camara Eden Prime por indice de frame via /switch/me1-eden-pan.enable (incompatible con --walk-runs)")
    p.add_argument("--comparar-controles", action="store_true", help="Compara 2 controles en orden ABBA [A, B, B, A] relajando base_commit")
    p.add_argument("--sin-control-cierre", action="store_true", help="No anade el control repetido al final de lista.txt (runs rapidas de diagnostico/contadores)")
    p.add_argument("--out-root", type=Path, default=REPO_ROOT / "out" / "banco", help="Raiz de salida (defecto: out/banco)")
    return p


def _load_informe():
    try:
        import informe
        return informe
    except ImportError:
        from tools.banco import informe
        return informe


def _write_tanda_crash_log(out_root: Path, raw_argv: list[str], tb_text: str) -> Path | None:
    import datetime as _dt
    try:
        crash_path = Path(out_root) / "_tanda_crash.log"
        crash_path.parent.mkdir(parents=True, exist_ok=True)
        stamp = _dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
        with crash_path.open("a", encoding="utf-8", errors="replace") as crash_f:
            crash_f.write(f"[{stamp}] argv={raw_argv!r}\n")
            crash_f.write(tb_text)
            if not tb_text.endswith("\n"):
                crash_f.write("\n")
            crash_f.flush()
        return crash_path
    except OSError:
        return None


def main(argv: list[str] | None = None) -> int:
    raw_argv = list(sys.argv[1:] if argv is None else argv)
    try:
        return _main_impl(raw_argv)
    except Exception:
        tb_text = traceback.format_exc()
        crash_root = REPO_ROOT / "out" / "banco"
        for i, tok in enumerate(raw_argv):
            if tok == "--out-root" and i + 1 < len(raw_argv):
                crash_root = Path(raw_argv[i + 1])
            elif tok.startswith("--out-root="):
                crash_root = Path(tok.split("=", 1)[1])
        _write_tanda_crash_log(crash_root, raw_argv, tb_text)
        raise


def _main_impl(raw_argv: list[str]) -> int:
    args = build_parser().parse_args(raw_argv)
    informe_mod = _load_informe()

    if args.estado:
        state = read_tanda_state(args.out_root, args.tanda)
        print(state["text"], end="")
        return 0

    if args.solo_juzgar is not None:
        base_dir = args.solo_juzgar
        meta_path = base_dir / "tanda-meta.json"
        meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.is_file() else None
        verdicts, verdict_path, rc = judge_directory(
            base_dir,
            meta=meta,
            control_hint=args.control,
            noise_floor_ms=args.ruido_min,
        )
        for v in verdicts:
            print(format_verdict_line(v))
        print(f"VEREDICTO: {verdict_path} (rc={rc})")
        _, txt_path, json_path = informe_mod.generate_report(
            base_dir,
            meta=meta,
            control_hint=args.control,
            noise_floor_ms=args.ruido_min,
        )
        print(f"INFORME: {txt_path} | {json_path}")
        resumen_info, res_txt_path, res_json_path = summarize_tanda_results(
            base_dir,
            meta=meta,
            control_hint=args.control,
        )
        print(resumen_info["text"], end="")
        print(f"RESULTADO: {res_txt_path} | {res_json_path}")
        return rc

    if not args.tanda:
        raise ValueError("--tanda es obligatorio cuando no se usa --solo-juzgar ni --estado")

    orden_letters = parse_orden_letters(args.orden)
    use_fases = orden_letters is None and bool(args.fases)
    if orden_letters is None and not use_fases:
        raise ValueError("--orden es obligatorio cuando no se usa --solo-juzgar, --estado ni --fases (ej. --orden P C C P)")
    if use_fases:
        if args.nros:
            raise ValueError("No combines NROs posicionales con --fases; usa --c y --p")
        if args.nro_c is None or args.nro_p is None:
            raise ValueError("--fases requiere --c y --p (o usa --orden explicito)")
        if args.comparar_controles:
            raise ValueError("--fases es incompatible con --comparar-controles")
        if args.eden_pan:
            raise ValueError("--fases gestiona Normandy y Eden automaticamente; no uses --eden-pan")
        specs = []
        planned_total_passes = 2
    else:
        if args.nros:
            raise ValueError("No combines NROs posicionales con --orden; usa --p y --c")
        specs = resolve_orden_specs(args.nro_p, args.nro_c, orden_letters)
        planned_lista = build_lista_lines(
            specs,
            modo=args.modo,
            reps=args.reps,
            max_nros=args.max_nros,
            comparar_controles=args.comparar_controles,
            sin_control_cierre=args.sin_control_cierre,
            orden=orden_letters,
        )
        planned_total_passes = len(planned_lista)

    out_dir = args.out_root / args.tanda
    restore_save = not args.no_restore_save
    cold_vkpc_runs = parse_cold_vkpc_runs(args.cold_vkpc_runs)
    walk_runs = parse_walk_runs(args.walk_runs)
    if args.eden_pan and walk_runs:
        raise ValueError("--eden-pan es incompatible con --walk-runs")

    if not args.worker and not args.foreground:
        existing_global = _read_lock_info(GLOBAL_TANDA_LOCK_PATH)
        if existing_global is not None:
            existing_pid = existing_global.get("pid")
            if isinstance(existing_pid, int) and existing_pid != os.getpid() and is_pid_alive(existing_pid):
                existing_tanda = existing_global.get("tanda", "desconocida")
                existing_time = existing_global.get("started_at", "desconocida")
                raise RuntimeError(
                    f"Candado global activo: ya hay otra tanda en ejecucion "
                    f"(tanda={existing_tanda}, pid={existing_pid}, hora={existing_time}, lock={GLOBAL_TANDA_LOCK_PATH})"
                )
        pid = launch_tanda_detached(
            raw_argv,
            out_root=args.out_root,
            out_dir=out_dir,
            tanda_name=args.tanda,
            total_passes=planned_total_passes,
        )
        print(
            f"Tanda '{args.tanda}' lanzada en proceso independiente (pid={pid}, "
            f"pasadas={planned_total_passes}). Consulta con --estado --tanda {args.tanda}"
        )
        return 0

    acquire_global_tanda_lock(args.tanda, pid=os.getpid())
    acquire_tanda_lock(args.out_root, args.tanda, out_dir, pid=os.getpid())
    write_tanda_state(
        out_dir,
        tanda_name=args.tanda,
        pid=os.getpid(),
        status="running",
        current_pass=0,
        total_passes=planned_total_passes,
    )

    auto_flag_active = bool(args.use_plugin_recover)

    manual_start_res = ensure_no_manual_mode(args.host, args.port, args.timeout, context="inicio de tanda")

    prev_sig_handlers: dict[int, object] = {}

    def _handle_term_signal(signum, _frame):
        raise SystemExit(128 + signum)

    for sig_name in ("SIGTERM", "SIGBREAK"):
        sig_num = getattr(signal, sig_name, None)
        if sig_num is not None:
            try:
                prev_sig_handlers[sig_num] = signal.signal(sig_num, _handle_term_signal)
            except (ValueError, OSError):
                pass

    final_rc: int | None = None
    meta: dict | None = None
    try:
      with tanda_log_context(out_dir / "tanda.log"):
        if auto_flag_active:
            _set_auto_flag(
                True,
                tanda_name=args.tanda,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
            )
        if use_fases:
            _, rc = ejecutar_tanda_fases(
                args=args,
                out_dir=out_dir,
                informe_mod=informe_mod,
                cold_vkpc_runs=cold_vkpc_runs,
                walk_runs=walk_runs,
                restore_save=restore_save,
            )
            final_rc = rc
            return rc
        meta = preparar(
            tanda_name=args.tanda,
            specs=specs,
            modo=args.modo,
            reps=args.reps,
            out_dir=out_dir,
            host=args.host,
            port=args.port,
            timeout=args.timeout,
            max_nros=args.max_nros,
            send_go_flag=not args.no_go_flag,
            backup_save=not args.sin_backup_save,
            use_plugin_recover=args.use_plugin_recover,
            restore_save=restore_save,
            savedata_dir=args.savedata_dir,
            cold_vkpc_runs=cold_vkpc_runs,
            walk_runs=walk_runs,
            eden_pan=args.eden_pan,
            comparar_controles=args.comparar_controles,
            sin_control_cierre=args.sin_control_cierre,
            orden=orden_letters,
        )
        if manual_start_res.get("expired"):
            meta.setdefault("manual_flag_warnings", []).append({
                "context": "inicio de tanda",
                "age_s": manual_start_res["age_s"],
                "source": manual_start_res["source"],
            })
        if meta["defer_per_run"]:
            wait_res = ejecutar_con_restore(
                meta=meta,
                specs=specs,
                out_dir=out_dir,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
                poll_interval_s=args.poll_interval,
                timeout_run_s=args.timeout_run_s,
                stall_timeout_s=args.stall_timeout_s,
                kill_cmd=args.kill_cmd,
                use_plugin_recover=args.use_plugin_recover,
                recover_seq=args.recover_seq,
                restore_save=restore_save,
                savedata_dir=args.savedata_dir,
                cold_vkpc_runs=cold_vkpc_runs,
                walk_runs=walk_runs,
                eden_pan=args.eden_pan,
                expect_specs=parse_expect_specs(args.expect),
            )
        else:
            if not args.no_go_flag:
                _set_walk_flag(False, host=args.host, port=args.port, timeout=args.timeout)
        if (
            meta is not None
            and not meta.get("defer_per_run")
            and meta.get("savedata_backup", {}).get("status") == "ok"
        ):
            try:
                restore_missing_user_save_slots(args.host, args.port, args.timeout)
            except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
                print(f"AVISO: no se pudieron anadir ranuras de usuario al finalizar: {exc}", file=sys.stderr)
            wait_res = esperar(
                meta=meta,
                specs=specs,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
                poll_interval_s=args.poll_interval,
                timeout_nro_s=args.timeout_run_s,
                stall_timeout_s=args.stall_timeout_s,
                kill_cmd=args.kill_cmd,
                use_plugin_recover=args.use_plugin_recover,
                recover_seq=args.recover_seq,
            )
        if wait_res.get("launcher_not_active"):
            meta["launcher_not_active"] = True
            meta["recover_failure"] = wait_res.get("recover_failure", "LANZADOR_NO_ACTIVO")
        hung_set = set(wait_res.get("hung_builds", []))
        meta["hung_builds"] = sorted(hung_set)
        meta["recovered_builds"] = list(wait_res.get("recovered_builds", []))
        meta["recoveries"] = list(wait_res.get("recoveries", []))
        (out_dir / "tanda-meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
        try:
            recoger(
                meta=meta,
                specs=specs,
                out_dir=out_dir,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
                archivar=args.archivar,
            )
        except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
            if not meta.get("recover_failure"):
                raise
            print(f"AVISO: recogida incompleta tras fallo de recover: {exc}", file=sys.stderr)
        verdicts, verdict_path, rc = judge_directory(
            out_dir,
            meta=meta,
            hung_builds=hung_set,
            noise_floor_ms=args.ruido_min,
        )
        for v in verdicts:
            print(format_verdict_line(v))
        print(f"VEREDICTO: {verdict_path} (rc={rc})")
        _, txt_path, json_path = informe_mod.generate_report(
            out_dir,
            meta=meta,
            hung_builds=hung_set,
            noise_floor_ms=args.ruido_min,
        )
        print(f"INFORME: {txt_path} | {json_path}")
        resumen_info, res_txt_path, res_json_path = summarize_tanda_results(
            out_dir,
            meta=meta,
        )
        print(resumen_info["text"], end="")
        print(f"RESULTADO: {res_txt_path} | {res_json_path}")
        if not wait_res.get("finished"):
            final_rc = 1
            return 1
        if wait_res.get("expect_failed"):
            final_rc = 2
            return 2
        final_rc = rc
        return rc
    except Exception:
        tb_text = traceback.format_exc()
        try:
            with (out_dir / "tanda.log").open("a", encoding="utf-8", errors="replace") as log_f:
                log_f.write(tb_text)
                if not tb_text.endswith("\n"):
                    log_f.write("\n")
                log_f.flush()
        except OSError:
            pass
        print(tb_text, file=sys.stderr, end="" if tb_text.endswith("\n") else "\n")
        final_rc = 1
        return 1
    finally:
        write_tanda_state(
            out_dir,
            tanda_name=args.tanda,
            pid=os.getpid(),
            status="completed" if final_rc == 0 else "failed",
            current_pass=planned_total_passes,
            total_passes=planned_total_passes,
            returncode=final_rc if final_rc is not None else 1,
        )
        release_tanda_lock(args.out_root, pid=os.getpid())
        release_global_tanda_lock(pid=os.getpid())
        for sig_num, prev_handler in prev_sig_handlers.items():
            try:
                signal.signal(sig_num, prev_handler)
            except (ValueError, OSError):
                pass
        _cleanup_go_flag_best_effort(
            args.host,
            args.port,
            args.timeout,
            reason="fin/interrupcion de tanda",
        )
        _set_walk_flag(False, host=args.host, port=args.port, timeout=args.timeout)
        if (
            meta is not None
            and not meta.get("defer_per_run")
            and meta.get("savedata_backup", {}).get("status") == "ok"
        ):
            try:
                restore_missing_user_save_slots(args.host, args.port, args.timeout)
            except (ftplib.Error, OSError, EOFError, RuntimeError) as exc:
                print(f"AVISO: no se pudieron anadir ranuras de usuario al finalizar: {exc}", file=sys.stderr)
        if auto_flag_active:
            _set_auto_flag(
                False,
                tanda_name=args.tanda,
                host=args.host,
                port=args.port,
                timeout=args.timeout,
            )


if __name__ == "__main__":
    raise SystemExit(main())
