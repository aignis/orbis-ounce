#!/usr/bin/env python3
"""Limpieza periodica segura de /me1/runs-old en la SD de la Switch.

Solo lectura (dry-run) por defecto: recorre /me1/runs-old/<build>/<run>,
compara cada run contra copias locales en out/banco/ (numero de ficheros,
rutas relativas y tamano exacto en bytes) y comprueba antiguedad > --keep-hours.
Solo borra con --apply explicito (para usar tras aprobacion #967).

Usa una unica conexion FTP abierta cada vez, con quit() en finally y
reintento ante errores 550/421 (y fallos temporales de socket/FTP).
Nunca toca /me1/runs, guest_image.bin, NROs, auto.flag, t8-cache ni savedata.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import ftplib
import importlib.machinery
import importlib.util
import json
import posixpath
import re
import sys
import time
from pathlib import Path
from typing import Callable, Optional, TypeVar

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
SW2_FTP_PATH = REPO_ROOT / "tools" / "sw2_ftp"

ALLOWED_REMOTE_ROOT = "/me1/runs-old"
DEFAULT_LOCAL_ROOTS = (
    REPO_ROOT / "out" / "banco",
)
DEFAULT_KEEP_HOURS = 24.0
DEFAULT_RETRY_ATTEMPTS = 3
DEFAULT_RETRY_DELAY_S = 1.5

FORBIDDEN_EXACT_NAMES = frozenset(
    {
        "guest_image.bin",
        "auto.flag",
        "t8-cache",
        "savedata",
        "savedata-backup",
    }
)
FORBIDDEN_SUFFIXES = (".nro", ".ps4sav")
FORBIDDEN_PATH_PREFIXES = (
    "/me1/runs/",
    "/me1/savedata",
    "/me1/t8-cache",
    "/switch",
)

_RUN_TS_PATTERNS = (
    re.compile(r"(?<!\d)(20\d{2})(\d{2})(\d{2})[_T-](\d{2})(\d{2})(\d{2})(?!\d)"),
    re.compile(r"(?<!\d)(20\d{2})-(\d{2})-(\d{2})[_T-](\d{2})-(\d{2})-(\d{2})(?!\d)"),
)
_MONTHS = {
    "jan": 1,
    "feb": 2,
    "mar": 3,
    "apr": 4,
    "may": 5,
    "jun": 6,
    "jul": 7,
    "aug": 8,
    "sep": 9,
    "oct": 10,
    "nov": 11,
    "dec": 12,
}
_HEX32_RE = re.compile(r"^[0-9a-fA-F]{32}$")

_SW2_FTP_MOD = None
T = TypeVar("T")


def load_sw2_ftp():
    """Carga tools/sw2_ftp como modulo Python (sin requerir extension .py)."""
    global _SW2_FTP_MOD
    if _SW2_FTP_MOD is None:
        loader = importlib.machinery.SourceFileLoader("sw2_ftp", str(SW2_FTP_PATH))
        spec = importlib.util.spec_from_loader("sw2_ftp", loader)
        if spec is None or spec.loader is None:
            raise RuntimeError(f"No se pudo cargar {SW2_FTP_PATH}")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        _SW2_FTP_MOD = mod
    return _SW2_FTP_MOD


def _norm_remote(path: str) -> str:
    if not path or "\\" in path or "\r" in path or "\n" in path:
        raise ValueError(f"Ruta remota insegura: {path!r}")
    parts = [p for p in path.split("/") if p]
    if any(p in (".", "..") for p in parts):
        raise ValueError(f"Ruta remota con segmento no permitido: {path!r}")
    norm = posixpath.normpath("/" + "/".join(parts))
    return norm if norm.startswith("/") else "/" + norm


def _has_forbidden_component(remote_path: str) -> Optional[str]:
    norm = _norm_remote(remote_path)
    low = norm.lower()
    if low == "/me1/runs":
        return "ruta_prohibida:/me1/runs"
    for prefix in FORBIDDEN_PATH_PREFIXES:
        if low == prefix.rstrip("/") or low.startswith(prefix):
            return f"prefijo_prohibido:{prefix}"
    for part in norm.split("/"):
        if not part:
            continue
        p_low = part.lower()
        if p_low in FORBIDDEN_EXACT_NAMES:
            return f"nombre_prohibido:{part}"
        if p_low.endswith(FORBIDDEN_SUFFIXES):
            return f"extension_prohibida:{part}"
    return None


def _assert_allowed_root(remote_root: str) -> str:
    norm = _norm_remote(remote_root)
    if norm != ALLOWED_REMOTE_ROOT and not norm.startswith(ALLOWED_REMOTE_ROOT + "/"):
        raise ValueError(
            f"Solo se permite operar dentro de {ALLOWED_REMOTE_ROOT}; recibido: {norm}"
        )
    reason = _has_forbidden_component(norm)
    if reason:
        raise ValueError(f"Ruta raiz prohibida ({reason}): {norm}")
    return norm


def _assert_safe_run_path(remote_run: str) -> tuple[str, str, str]:
    norm = _norm_remote(remote_run)
    prefix = ALLOWED_REMOTE_ROOT + "/"
    if not norm.startswith(prefix):
        raise ValueError(f"Fuera de {ALLOWED_REMOTE_ROOT}: {norm}")
    reason = _has_forbidden_component(norm)
    if reason:
        raise ValueError(f"Ruta protegida ({reason}): {norm}")
    parts = [p for p in norm.split("/") if p]
    # Esperado: ['me1', 'runs-old', '<build>', '<run>']
    if len(parts) != 4 or parts[0] != "me1" or parts[1] != "runs-old":
        raise ValueError(f"Se esperaba /me1/runs-old/<build>/<run>, recibido: {norm}")
    return norm, parts[2], parts[3]


def _assert_safe_delete_target(remote_path: str, allowed_run_root: str, is_dir: bool) -> str:
    norm = _norm_remote(remote_path)
    run_norm, _, _ = _assert_safe_run_path(allowed_run_root)
    reason = _has_forbidden_component(norm)
    if reason:
        raise ValueError(f"Borrado rechazado ({reason}): {norm}")
    if is_dir:
        if norm != run_norm and not norm.startswith(run_norm + "/"):
            raise ValueError(f"Directorio fuera del run elegible: {norm} (run={run_norm})")
    else:
        if not norm.startswith(run_norm + "/"):
            raise ValueError(f"Fichero fuera del run elegible: {norm} (run={run_norm})")
    return norm


def _is_retryable_ftp_error(exc: BaseException) -> bool:
    if isinstance(exc, (OSError, EOFError, ftplib.error_temp)):
        return True
    if isinstance(exc, ftplib.error_perm):
        msg = str(exc).lstrip()
        return msg.startswith("550")
    if isinstance(exc, ftplib.Error):
        msg = str(exc).lstrip()
        return msg.startswith("421") or msg.startswith("550")
    return False


def _is_421_or_disconnect(exc: BaseException) -> bool:
    if isinstance(exc, (OSError, EOFError)):
        return True
    msg = str(exc).lstrip()
    return msg.startswith("421") or isinstance(exc, ftplib.error_temp)


def _is_unsupported_cmd(exc: BaseException) -> bool:
    msg = str(exc).lstrip()
    return msg.startswith(("500", "502", "504"))


def parse_mdtm(raw: str) -> Optional[datetime.datetime]:
    """Parsea respuesta MDTM (p. ej. '213 20261218102030')."""
    if not raw:
        return None
    m = re.search(r"(?<!\d)(\d{4})(\d{2})(\d{2})(\d{2})(\d{2})(\d{2})(?!\d)", raw)
    if not m:
        return None
    try:
        vals = [int(x) for x in m.groups()]
        return datetime.datetime(*vals, tzinfo=datetime.timezone.utc)
    except ValueError:
        return None


def _is_placeholder_list_timestamp(fields: list[str]) -> bool:
    """Detecta fechas ficticias tipo 'Jan  1 00:00' que devuelve kaiHEN ftpd."""
    if len(fields) < 8:
        return True
    mon_str = fields[5].lower()[:3]
    tok = fields[7]
    try:
        day = int(fields[6])
    except ValueError:
        return True
    return mon_str == "jan" and day == 1 and tok in ("00:00", "1970", "1980")


def parse_list_timestamp(
    fields: list[str], now_utc: datetime.datetime
) -> Optional[datetime.datetime]:
    """Parsea fecha/hora de una linea UNIX LIST de 9 campos.

    Ignora fechas ficticias ('Jan  1 00:00' / epoch) para evitar falsos elegibles.
    """
    if len(fields) < 8 or _is_placeholder_list_timestamp(fields):
        return None
    mon_str = fields[5].lower()[:3]
    month = _MONTHS.get(mon_str)
    if month is None:
        return None
    try:
        day = int(fields[6])
    except ValueError:
        return None
    tok = fields[7]
    try:
        if ":" in tok:
            hh, mm = tok.split(":", 1)
            dt = datetime.datetime(
                now_utc.year, month, day, int(hh), int(mm), tzinfo=datetime.timezone.utc
            )
            # Evitar falsos futuros en cambio de ano.
            if dt > now_utc + datetime.timedelta(days=1):
                dt = dt.replace(year=now_utc.year - 1)
            return dt
        year = int(tok)
        return datetime.datetime(year, month, day, 0, 0, tzinfo=datetime.timezone.utc)
    except ValueError:
        return None


def parse_run_name_timestamp(run_name: str) -> Optional[datetime.datetime]:
    for pat in _RUN_TS_PATTERNS:
        m = pat.search(run_name)
        if m:
            try:
                vals = [int(x) for x in m.groups()]
                return datetime.datetime(*vals, tzinfo=datetime.timezone.utc)
            except ValueError:
                return None
    return None


@dataclasses.dataclass
class RemoteEntry:
    name: str
    is_dir: bool
    size: Optional[int]
    mtime_utc: Optional[datetime.datetime]
    raw_date: str = ""


class SingleFTPClient:
    """Mantiene como maximo UNA conexion FTP abierta cada vez, con reintento 550/421."""

    def __init__(
        self,
        sw2_mod,
        host: str,
        port: int,
        timeout: float,
        retry_attempts: int = DEFAULT_RETRY_ATTEMPTS,
        retry_delay_s: float = DEFAULT_RETRY_DELAY_S,
        try_mdtm: bool = True,
    ) -> None:
        self._sw2 = sw2_mod
        self.host = host
        self.port = port
        self.timeout = timeout
        self.retry_attempts = max(1, int(retry_attempts))
        self.retry_delay_s = max(0.0, float(retry_delay_s))
        self.try_mdtm = try_mdtm
        self._ftp: Optional[ftplib.FTP] = None
        self.mdtm_supported: Optional[bool] = True if try_mdtm else False
        self.reconnects = 0
        self.retries = 0

    def __enter__(self) -> "SingleFTPClient":
        self._connect()
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.quit()

    def _force_close(self) -> None:
        ftp = self._ftp
        self._ftp = None
        if ftp is not None:
            try:
                ftp.close()
            except Exception:
                pass

    def _connect(self) -> ftplib.FTP:
        if self._ftp is not None:
            return self._ftp
        last_exc: Optional[BaseException] = None
        for attempt in range(1, self.retry_attempts + 1):
            try:
                ftp = self._sw2.ftp_connect(
                    self.host, self.port, self.timeout, attempts=1
                )
                self._ftp = ftp
                return ftp
            except BaseException as exc:
                last_exc = exc
                self._force_close()
                if attempt >= self.retry_attempts or not _is_retryable_ftp_error(exc):
                    raise
                self.retries += 1
                time.sleep(self.retry_delay_s * attempt)
        assert last_exc is not None
        raise last_exc

    def _reconnect(self) -> ftplib.FTP:
        self._force_close()
        self.reconnects += 1
        return self._connect()

    def quit(self) -> None:
        ftp = self._ftp
        self._ftp = None
        if ftp is None:
            return
        try:
            ftp.quit()
        except Exception:
            try:
                ftp.close()
            except Exception:
                pass

    def _run(self, label: str, fn: Callable[[ftplib.FTP], T]) -> T:
        last_exc: Optional[BaseException] = None
        for attempt in range(1, self.retry_attempts + 1):
            try:
                ftp = self._connect()
                return fn(ftp)
            except BaseException as exc:
                last_exc = exc
                if attempt >= self.retry_attempts or not _is_retryable_ftp_error(exc):
                    raise
                self.retries += 1
                if _is_421_or_disconnect(exc):
                    self._force_close()
                print(
                    f"[FTP retry {attempt}/{self.retry_attempts}] {label}: "
                    f"{type(exc).__name__}: {exc}",
                    file=sys.stderr,
                )
                time.sleep(self.retry_delay_s * attempt)
                if _is_421_or_disconnect(exc):
                    self._reconnect()
        assert last_exc is not None
        raise last_exc

    def list_dir(self, remote_dir: str, now_utc: datetime.datetime) -> list[RemoteEntry]:
        norm = _norm_remote(remote_dir)

        def _op(ftp: ftplib.FTP) -> list[RemoteEntry]:
            self._sw2.cwd_components(ftp, norm)
            lines: list[str] = []
            ftp.retrlines("LIST", lines.append)
            entries: list[RemoteEntry] = []
            for line in lines:
                fields = line.split(None, 8)
                if len(fields) != 9 or fields[0][0] not in "-d":
                    continue
                name = fields[8]
                if name in (".", "..") or not name or "/" in name or "\\" in name:
                    continue
                is_dir = fields[0][0] == "d"
                size: Optional[int] = None
                if not is_dir:
                    try:
                        size = int(fields[4])
                    except ValueError:
                        size = None
                mtime = parse_list_timestamp(fields, now_utc)
                raw_date = " ".join(fields[5:8])
                entries.append(
                    RemoteEntry(
                        name=name,
                        is_dir=is_dir,
                        size=size,
                        mtime_utc=mtime,
                        raw_date=raw_date,
                    )
                )
            entries.sort(key=lambda e: e.name)
            return entries

        return self._run(f"LIST {norm}", _op)

    def mdtm(self, remote_path: str) -> Optional[datetime.datetime]:
        if not self.mdtm_supported:
            return None
        norm = _norm_remote(remote_path)
        try:
            ftp = self._connect()
            ftp.voidcmd("TYPE I")
            return parse_mdtm(ftp.voidcmd(f"MDTM {norm}"))
        except ftplib.error_perm as exc:
            # Si el servidor no soporta MDTM o responde 550 para un fichero recien listado,
            # desactivar MDTM en esta sesion y usar fecha de LIST/nombre sin reintentos lentos.
            if _is_unsupported_cmd(exc) or str(exc).lstrip().startswith("550"):
                self.mdtm_supported = False
            return None
        except (OSError, EOFError, ftplib.error_temp):
            return None

    def size(self, remote_path: str) -> int:
        norm = _norm_remote(remote_path)
        return self._run(f"SIZE {norm}", lambda ftp: self._sw2.ftp_size(ftp, norm))

    def delete_file(self, remote_path: str, allowed_run_root: str) -> None:
        norm = _assert_safe_delete_target(remote_path, allowed_run_root, is_dir=False)
        self._run(f"DELE {norm}", lambda ftp: ftp.delete(norm))

    def remove_dir(self, remote_dir: str, allowed_run_root: str) -> None:
        norm = _assert_safe_delete_target(remote_dir, allowed_run_root, is_dir=True)
        self._run(f"RMD {norm}", lambda ftp: ftp.rmd(norm))


def index_local_runs(local_roots: list[Path]) -> dict[tuple[str, str], list[Path]]:
    """Indexa copias locales (root/<build>/<run> y root/<tanda>/<build>/<run>)."""
    index: dict[tuple[str, str], list[Path]] = {}
    seen: set[Path] = set()

    def _add(build: str, run: str, path: Path) -> None:
        resolved = path.resolve()
        if resolved in seen:
            return
        seen.add(resolved)
        index.setdefault((build, run), []).append(resolved)

    for root in local_roots:
        if not root.is_dir():
            continue
        try:
            level1_dirs = [p for p in root.iterdir() if p.is_dir()]
        except OSError:
            continue
        for l1 in level1_dirs:
            try:
                level2_dirs = [p for p in l1.iterdir() if p.is_dir()]
            except OSError:
                continue
            for l2 in level2_dirs:
                # Caso root/<build>/<run> (ambos hex32)
                if _HEX32_RE.match(l1.name) and _HEX32_RE.match(l2.name):
                    _add(l1.name, l2.name, l2)
                # Caso root/<tanda>/<build>/<run>
                try:
                    level3_dirs = [p for p in l2.iterdir() if p.is_dir()]
                except OSError:
                    continue
                for l3 in level3_dirs:
                    if _HEX32_RE.match(l2.name) and _HEX32_RE.match(l3.name):
                        _add(l2.name, l3.name, l3)
                    elif l2.name not in ("savedata-backup", ".tanda-tmp"):
                        _add(l2.name, l3.name, l3)
    return index


def scan_local_files(run_dir: Path) -> dict[str, int]:
    """Devuelve {ruta_relativa_posix: tamano_bytes} de un run local."""
    files: dict[str, int] = {}
    for p in run_dir.rglob("*"):
        if p.is_file():
            rel = p.relative_to(run_dir).as_posix()
            files[rel] = p.stat().st_size
    return files


def scan_local_newest_mtime(run_dir: Path) -> Optional[datetime.datetime]:
    """Devuelve el mtime UTC mas reciente del directorio/ficheros de una copia local."""
    newest_ts: Optional[float] = None
    try:
        dir_ts = run_dir.stat().st_mtime
        newest_ts = dir_ts
    except OSError:
        pass
    for p in run_dir.rglob("*"):
        if p.is_file():
            try:
                ts = p.stat().st_mtime
            except OSError:
                continue
            if newest_ts is None or ts > newest_ts:
                newest_ts = ts
    if newest_ts is None:
        return None
    return datetime.datetime.fromtimestamp(newest_ts, tz=datetime.timezone.utc)


def scan_remote_run(
    client: SingleFTPClient,
    remote_run: str,
    dir_entry: RemoteEntry,
    now_utc: datetime.datetime,
) -> tuple[dict[str, int], list[str], Optional[datetime.datetime], str, Optional[str]]:
    """Recorre recursivamente un run remoto.

    Devuelve (files_map, subdirs, newest_mtime_utc, mtime_source, forbidden_reason).
    """
    files: dict[str, int] = {}
    subdirs: list[str] = []
    newest_mtime: Optional[datetime.datetime] = None
    mtime_source = "none"
    stack: list[tuple[str, str]] = [(remote_run, "")]

    while stack:
        cur_remote, cur_rel = stack.pop()
        for entry in client.list_dir(cur_remote, now_utc):
            child_remote = posixpath.join(cur_remote, entry.name)
            forbidden = _has_forbidden_component(child_remote)
            if forbidden:
                return files, subdirs, newest_mtime, mtime_source, f"{forbidden}:{child_remote}"
            child_rel = f"{cur_rel}/{entry.name}" if cur_rel else entry.name
            if entry.is_dir:
                subdirs.append(child_remote)
                stack.append((child_remote, child_rel))
                if entry.mtime_utc and (newest_mtime is None or entry.mtime_utc > newest_mtime):
                    newest_mtime = entry.mtime_utc
                    mtime_source = "list_dir"
            else:
                size = entry.size
                if size is None:
                    size = client.size(child_remote)
                files[child_rel] = int(size)
                # Preferir MDTM cuando este soportado; fallback a LIST.
                entry_mtime = client.mdtm(child_remote)
                src = "mdtm"
                if entry_mtime is None:
                    entry_mtime = entry.mtime_utc
                    src = "list"
                if entry_mtime is not None and (
                    newest_mtime is None or entry_mtime > newest_mtime
                ):
                    newest_mtime = entry_mtime
                    mtime_source = src

    if newest_mtime is None:
        if dir_entry.mtime_utc is not None:
            newest_mtime = dir_entry.mtime_utc
            mtime_source = "run_list_dir"
        else:
            name_ts = parse_run_name_timestamp(dir_entry.name)
            if name_ts is not None:
                newest_mtime = name_ts
                mtime_source = "run_name"

    return files, subdirs, newest_mtime, mtime_source, None


def verify_local_copy(
    remote_files: dict[str, int],
    local_candidates: list[Path],
) -> tuple[Optional[Path], str]:
    """Busca una copia local con el mismo numero de ficheros, rutas y tamanos exactos."""
    if not local_candidates:
        return None, "sin_copia_local"
    last_detail = "mismatch"
    for cand in local_candidates:
        if not cand.is_dir():
            continue
        try:
            local_files = scan_local_files(cand)
        except OSError as exc:
            last_detail = f"error_local:{exc}"
            continue
        if len(local_files) != len(remote_files):
            last_detail = (
                f"n_ficheros_distinto(rem={len(remote_files)},loc={len(local_files)})"
            )
            continue
        if set(local_files.keys()) != set(remote_files.keys()):
            missing = sorted(set(remote_files) - set(local_files))[:3]
            extra = sorted(set(local_files) - set(remote_files))[:3]
            last_detail = f"rutas_distintas(missing={missing},extra={extra})"
            continue
        bad_size = None
        for rel, r_sz in remote_files.items():
            l_sz = local_files[rel]
            if l_sz != r_sz:
                bad_size = f"tamano_distinto({rel}:rem={r_sz},loc={l_sz})"
                break
        if bad_size is None:
            return cand, "ok"
        last_detail = bad_size
    return None, last_detail


def evaluate_runs(
    client: SingleFTPClient,
    remote_root: str,
    local_index: dict[tuple[str, str], list[Path]],
    keep_hours: float,
    limit: int,
    build_filter: Optional[str],
    now_utc: datetime.datetime,
) -> list[dict]:
    records: list[dict] = []
    build_entries = client.list_dir(remote_root, now_utc)
    scanned = 0

    for b_entry in build_entries:
        if not b_entry.is_dir:
            continue
        if build_filter and b_entry.name != build_filter:
            continue
        build_remote = posixpath.join(remote_root, b_entry.name)
        forbidden_b = _has_forbidden_component(build_remote)
        if forbidden_b:
            records.append(
                {
                    "remote": build_remote,
                    "eligible": False,
                    "reason": f"protegido:{forbidden_b}",
                }
            )
            continue
        run_entries = client.list_dir(build_remote, now_utc)
        for r_entry in run_entries:
            if not r_entry.is_dir:
                continue
            if limit > 0 and scanned >= limit:
                return records
            scanned += 1
            run_remote = posixpath.join(build_remote, r_entry.name)
            try:
                run_norm, build_name, run_name = _assert_safe_run_path(run_remote)
            except ValueError as exc:
                records.append(
                    {
                        "remote": run_remote,
                        "eligible": False,
                        "reason": f"ruta_insegura:{exc}",
                    }
                )
                continue

            local_cands = local_index.get((build_name, run_name), [])
            files_map, subdirs, newest_mtime, mtime_source, forbidden = scan_remote_run(
                client, run_norm, r_entry, now_utc
            )
            total_bytes = sum(files_map.values())
            age_hours: Optional[float] = None
            if newest_mtime is not None:
                age_hours = (now_utc - newest_mtime).total_seconds() / 3600.0

            rec: dict = {
                "remote": run_norm,
                "build": build_name,
                "run": run_name,
                "file_count": len(files_map),
                "bytes": total_bytes,
                "subdirs": sorted(subdirs, reverse=True),
                "files": [
                    {"rel": rel, "remote": posixpath.join(run_norm, rel), "bytes": sz}
                    for rel, sz in sorted(files_map.items())
                ],
                "newest_mtime_utc": newest_mtime.isoformat() if newest_mtime else None,
                "mtime_source": mtime_source,
                "age_hours": round(age_hours, 2) if age_hours is not None else None,
                "local_copy": None,
                "eligible": False,
                "reason": "",
            }

            if forbidden:
                rec["reason"] = f"protegido:{forbidden}"
            elif len(files_map) == 0:
                rec["reason"] = "run_remoto_vacio"
            else:
                matched_local, verify_detail = verify_local_copy(files_map, local_cands)
                if matched_local is None:
                    rec["reason"] = verify_detail
                else:
                    rec["local_copy"] = str(matched_local)
                    # Si FTP no da fecha fiable (p. ej. kaiHEN ftpd: MDTM 502 y LIST Jan 1 00:00),
                    # usar de forma conservadora el mtime mas reciente de la copia local verificada.
                    if newest_mtime is None:
                        local_mtime = scan_local_newest_mtime(matched_local)
                        if local_mtime is not None:
                            newest_mtime = local_mtime
                            mtime_source = "local_copy_mtime"
                            age_hours = (now_utc - newest_mtime).total_seconds() / 3600.0
                            rec["newest_mtime_utc"] = newest_mtime.isoformat()
                            rec["mtime_source"] = mtime_source
                            rec["age_hours"] = round(age_hours, 2)
                    if age_hours is None:
                        rec["reason"] = "sin_fecha_fiable"
                    elif age_hours < keep_hours:
                        rec["reason"] = f"reciente({age_hours:.2f}h<{keep_hours:.2f}h)"
                    else:
                        rec["eligible"] = True
                        rec["reason"] = "ok"

            records.append(rec)
    return records


def apply_deletions(client: SingleFTPClient, eligible: list[dict]) -> dict:
    deleted_runs = 0
    deleted_files = 0
    deleted_bytes = 0
    errors: list[dict] = []

    for rec in eligible:
        run_norm = rec["remote"]
        try:
            _assert_safe_run_path(run_norm)
            for fobj in rec["files"]:
                _assert_safe_delete_target(fobj["remote"], run_norm, is_dir=False)
                remote_sz = client.size(fobj["remote"])
                if remote_sz != int(fobj["bytes"]):
                    raise RuntimeError(
                        f"tamano_cambio({fobj['remote']}:esperado={fobj['bytes']},actual={remote_sz})"
                    )
            for fobj in rec["files"]:
                client.delete_file(fobj["remote"], run_norm)
                deleted_files += 1
                deleted_bytes += int(fobj["bytes"])
            for sub in sorted(rec.get("subdirs", []), key=len, reverse=True):
                client.remove_dir(sub, run_norm)
            client.remove_dir(run_norm, run_norm)
            rec["deleted"] = True
            deleted_runs += 1
        except BaseException as exc:
            rec["deleted"] = False
            rec["delete_error"] = f"{type(exc).__name__}: {exc}"
            errors.append({"remote": run_norm, "error": rec["delete_error"]})

    return {
        "deleted_runs": deleted_runs,
        "deleted_files": deleted_files,
        "deleted_bytes": deleted_bytes,
        "errors": errors,
    }


def _human_bytes(n: int) -> str:
    val = float(n)
    for unit in ("B", "KiB", "MiB", "GiB"):
        if val < 1024.0 or unit == "GiB":
            return f"{val:.2f} {unit}" if unit != "B" else f"{int(val)} B"
        val /= 1024.0
    return f"{n} B"


def print_summary(manifest: dict) -> None:
    s = manifest["summary"]
    mode = "APPLY" if manifest["apply"] else "DRY-RUN"
    print(f"=== clean_runs_old ({mode}) ===")
    print(f"remoto={manifest['remote_root']} host={manifest['host']}:{manifest['port']} keep_hours={manifest['keep_hours']}")
    print(f"escaneados={s['scanned_runs']} elegibles={s['eligible_runs']} ficheros_elegibles={s['eligible_files']} bytes_elegibles={s['eligible_bytes']} ({_human_bytes(s['eligible_bytes'])})")
    print(f"mdtm_soportado={s['mdtm_supported']} fuentes_fecha={s.get('mtime_sources', {})} reconexiones={s['reconnects']} reintentos={s['retries']}")
    if s["ineligible_reasons"]:
        top = ", ".join(f"{k}={v}" for k, v in sorted(s["ineligible_reasons"].items()))
        print(f"no_elegibles: {top}")
    paths = [r["remote"] for r in manifest["runs"] if r["eligible"]]
    if paths:
        print("primeras_10_elegibles:")
        for p in paths[:10]:
            print(f"  {p}")
        if len(paths) > 10:
            print("ultimas_10_elegibles:")
            for p in paths[-10:]:
                print(f"  {p}")
    else:
        print("elegibles: (ninguno)")
    if manifest.get("apply_result") is not None:
        ar = manifest["apply_result"]
        print(
            f"borrados: runs={ar['deleted_runs']} ficheros={ar['deleted_files']} "
            f"bytes={ar['deleted_bytes']} ({_human_bytes(ar['deleted_bytes'])}) "
            f"errores={len(ar['errors'])}"
        )


def build_parser(sw2_mod) -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Simulacion/limpieza segura de /me1/runs-old en la SD de la Switch."
    )
    p.add_argument("--host", default=sw2_mod.DEFAULT_HOST, help="Host FTP")
    p.add_argument("--port", type=int, default=sw2_mod.DEFAULT_PORT, help="Puerto FTP")
    p.add_argument("--timeout", type=float, default=sw2_mod.DEFAULT_TIMEOUT, help="Timeout FTP (s)")
    p.add_argument(
        "--remote-root",
        default=ALLOWED_REMOTE_ROOT,
        help=f"Raiz remota (solo {ALLOWED_REMOTE_ROOT} o subruta dentro)",
    )
    p.add_argument(
        "--local-root",
        action="append",
        dest="local_roots",
        default=None,
        help="Raiz local out/banco (repetible). Defecto: V:\\masseffect\\me1-sw2\\out\\banco y worktree f2c060",
    )
    p.add_argument(
        "--keep-hours",
        type=float,
        default=DEFAULT_KEEP_HOURS,
        help="Conservar runs con antiguedad menor a estas horas (defecto: 24)",
    )
    p.add_argument(
        "--limit",
        type=int,
        default=0,
        help="Limitar numero de runs inspeccionados (0 = sin limite)",
    )
    p.add_argument("--build", default=None, help="Filtrar por nombre de carpeta <build>")
    p.add_argument(
        "--manifest",
        default=None,
        help="Ruta JSON de salida para el manifiesto de candidatos",
    )
    p.add_argument("--retry-attempts", type=int, default=DEFAULT_RETRY_ATTEMPTS)
    p.add_argument("--retry-delay", type=float, default=DEFAULT_RETRY_DELAY_S)
    p.add_argument("--no-mdtm", action="store_true", help="No intentar comando FTP MDTM")
    p.add_argument(
        "--apply",
        action="store_true",
        help="BORRA los runs elegibles (requiere aprobacion #967). Sin este flag es dry-run.",
    )
    return p


def main(argv: Optional[list[str]] = None) -> int:
    sw2_mod = load_sw2_ftp()
    args = build_parser(sw2_mod).parse_args(argv)
    remote_root = _assert_allowed_root(args.remote_root)
    local_roots = (
        [Path(x) for x in args.local_roots]
        if args.local_roots
        else [p for p in DEFAULT_LOCAL_ROOTS]
    )
    now_utc = datetime.datetime.now(datetime.timezone.utc)
    ts_tag = now_utc.strftime("%Y%m%dT%H%M%SZ")
    manifest_path = (
        Path(args.manifest)
        if args.manifest
        else (REPO_ROOT / "out" / "banco" / f"clean-runs-old-{ts_tag}.json")
    )

    local_index = index_local_runs(local_roots)
    apply_result = None
    reconnects = 0
    retries = 0
    mdtm_supported = False
    runs: list[dict] = []

    with SingleFTPClient(
        sw2_mod,
        host=args.host,
        port=args.port,
        timeout=args.timeout,
        retry_attempts=args.retry_attempts,
        retry_delay_s=args.retry_delay,
        try_mdtm=not args.no_mdtm,
    ) as client:
        runs = evaluate_runs(
            client=client,
            remote_root=remote_root,
            local_index=local_index,
            keep_hours=args.keep_hours,
            limit=args.limit,
            build_filter=args.build,
            now_utc=now_utc,
        )
        eligible = [r for r in runs if r["eligible"]]
        if args.apply and eligible:
            apply_result = apply_deletions(client, eligible)
        reconnects = client.reconnects
        retries = client.retries
        mdtm_supported = bool(client.mdtm_supported)

    eligible = [r for r in runs if r["eligible"]]
    reasons: dict[str, int] = {}
    mtime_sources: dict[str, int] = {}
    for r in runs:
        src = r.get("mtime_source", "none")
        mtime_sources[src] = mtime_sources.get(src, 0) + 1
        if not r["eligible"]:
            key = r.get("reason", "desconocido").split("(", 1)[0]
            reasons[key] = reasons.get(key, 0) + 1

    manifest = {
        "timestamp_utc": now_utc.isoformat(),
        "host": args.host,
        "port": args.port,
        "remote_root": remote_root,
        "local_roots": [str(p) for p in local_roots],
        "local_indexed_runs": len(local_index),
        "keep_hours": args.keep_hours,
        "limit": args.limit,
        "build_filter": args.build,
        "apply": bool(args.apply),
        "summary": {
            "scanned_runs": len(runs),
            "eligible_runs": len(eligible),
            "eligible_files": sum(r.get("file_count", 0) for r in eligible),
            "eligible_bytes": sum(r.get("bytes", 0) for r in eligible),
            "ineligible_reasons": reasons,
            "mtime_sources": mtime_sources,
            "mdtm_supported": mdtm_supported,
            "reconnects": reconnects,
            "retries": retries,
        },
        "apply_result": apply_result,
        "runs": runs,
    }
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    print_summary(manifest)
    print(f"manifiesto: {manifest_path}")
    if apply_result and apply_result["errors"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
