#!/usr/bin/env python3
"""Cliente FTP para el plugin residente kaiHEN (me1_tanda_ctl.nso).

Protocolo en consola (ver tools/me1_tanda_ctl/source/main.c):
  - Escribe comando en /switch/tanda/plugin_cmd.txt
  - Lee respuesta atomica en /switch/tanda/plugin_out.txt ("OK ..." o "ERR ...")
"""
from __future__ import annotations

import argparse
import ftplib
import importlib.machinery
import importlib.util
import io
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SW2_FTP_PATH = REPO_ROOT / "tools" / "sw2_ftp"

REMOTE_TANDA_DIR = "/switch/tanda"
REMOTE_AUTO_FLAG = "/switch/tanda/auto.flag"
REMOTE_PLUGIN_CMD = "/switch/tanda/plugin_cmd.txt"
REMOTE_PLUGIN_OUT = "/switch/tanda/plugin_out.txt"

DEFAULT_RECOVER_SEQ = "A:200;wait:1500;R+A:1200;wait:1500;A:200"
DEFAULT_CMD_TIMEOUT_S = 15.0
DEFAULT_POLL_INTERVAL_S = 0.2
DEFAULT_FTP_MAX_RETRIES = 3
DEFAULT_FTP_RETRY_DELAY_S = 2.0

_SW2_FTP_MOD = None


class PluginCommandError(RuntimeError):
    """Error devuelto por el plugin kaiHEN (prefijo ERR)."""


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


def _ensure_remote_dir(ftp: ftplib.FTP, remote_dir: str) -> None:
    parts = [p for p in remote_dir.strip("/").split("/") if p]
    cur = ""
    for part in parts:
        cur = f"{cur}/{part}"
        try:
            ftp.mkd(cur)
        except ftplib.error_perm:
            pass


def _delete_if_exists(ftp: ftplib.FTP, remote_path: str) -> None:
    try:
        ftp.delete(remote_path)
    except ftplib.error_perm:
        pass


def _read_remote_text(ftp: ftplib.FTP, remote_path: str) -> str:
    buf = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {remote_path}", buf.write)
    except ftplib.error_perm:
        return ""
    return buf.getvalue().decode("utf-8", errors="replace")


def _is_retryable_ftp_error(exc: BaseException) -> bool:
    """Devuelve True si el error FTP es transitorio (550 o timeout)."""
    if isinstance(exc, TimeoutError):
        return True
    return isinstance(exc, ftplib.error_perm) and "550" in str(exc)


def _open_and_stor_with_retry(
    sw2,
    *,
    host: str,
    port: int,
    timeout: float,
    remote_path: str,
    payload: bytes,
    delete_before: str | None = None,
    max_retries: int = DEFAULT_FTP_MAX_RETRIES,
    retry_delay_s: float = DEFAULT_FTP_RETRY_DELAY_S,
):
    """Abre conexion FTP y sube payload a remote_path reintentando ante 550 o timeout."""
    for attempt in range(1, max_retries + 1):
        ftp = None
        try:
            ftp = sw2.ftp_connect(host, port, timeout)
            _ensure_remote_dir(ftp, REMOTE_TANDA_DIR)
            if delete_before:
                _delete_if_exists(ftp, delete_before)
            try:
                ftp.storbinary(f"STOR {remote_path}", io.BytesIO(payload))
            except ftplib.error_perm as exc:
                raise ftplib.error_perm(f"{exc} (STOR {remote_path})") from exc
            return ftp
        except (ftplib.error_perm, TimeoutError) as exc:
            if ftp is not None:
                try:
                    ftp.close()
                except Exception:
                    pass
            if not _is_retryable_ftp_error(exc) or attempt >= max_retries:
                raise
            time.sleep(retry_delay_s)
        except Exception:
            if ftp is not None:
                try:
                    ftp.close()
                except Exception:
                    pass
            raise


def send_command(
    cmd: str,
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
    check_ok: bool = True,
) -> str:
    """Envia un comando a plugin_cmd.txt y espera respuesta en plugin_out.txt."""
    line = cmd.strip()
    if not line:
        raise ValueError("El comando no puede estar vacio")

    sw2 = load_sw2_ftp()
    payload = (line + "\n").encode("utf-8")

    ftp = _open_and_stor_with_retry(
        sw2,
        host=host,
        port=port,
        timeout=timeout,
        remote_path=REMOTE_PLUGIN_CMD,
        payload=payload,
        delete_before=REMOTE_PLUGIN_OUT,
    )
    with ftp:
        deadline = time.monotonic() + cmd_timeout_s
        while True:
            reply = _read_remote_text(ftp, REMOTE_PLUGIN_OUT).strip()
            if reply:
                _delete_if_exists(ftp, REMOTE_PLUGIN_OUT)
                if check_ok and not reply.startswith("OK"):
                    raise PluginCommandError(reply)
                return reply
            if time.monotonic() >= deadline:
                raise TimeoutError(
                    f"Timeout ({cmd_timeout_s:.1f}s) esperando {REMOTE_PLUGIN_OUT} para {line!r}"
                )
            time.sleep(poll_interval_s)


def ping(
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
) -> str:
    """Comprueba que el plugin kaiHEN responde."""
    return send_command(
        "ping",
        host=host,
        port=port,
        timeout=timeout,
        cmd_timeout_s=cmd_timeout_s,
        poll_interval_s=poll_interval_s,
    )


def status(
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
) -> str:
    """Consulta estado de aplicacion activa y sesion RO en el plugin kaiHEN."""
    return send_command(
        "status",
        host=host,
        port=port,
        timeout=timeout,
        cmd_timeout_s=cmd_timeout_s,
        poll_interval_s=poll_interval_s,
    )


def parse_status(reply: str) -> dict[str, int]:
    """Parsea 'OK status app=<0|1> pid=<u64> tid=0x<hex> ro=<0|1> rc=0x<hex>'."""
    tokens = reply.strip().split()
    if len(tokens) < 2 or tokens[0] != "OK" or tokens[1] != "status":
        raise PluginCommandError(f"Respuesta status invalida: {reply!r}")

    parsed: dict[str, int] = {}
    for tok in tokens[2:]:
        if "=" not in tok:
            continue
        key, val = tok.split("=", 1)
        try:
            parsed[key] = int(val, 0)
        except ValueError as exc:
            raise PluginCommandError(f"Campo status invalido {tok!r} en {reply!r}") from exc

    required = ("app", "pid", "tid", "ro", "rc")
    if any(k not in parsed for k in required):
        raise PluginCommandError(f"Respuesta status incompleta: {reply!r}")
    return parsed


def kill_app(
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
) -> str:
    """Termina la aplicacion activa via pmshellTerminateProcess."""
    return send_command(
        "kill_app",
        host=host,
        port=port,
        timeout=timeout,
        cmd_timeout_s=cmd_timeout_s,
        poll_interval_s=poll_interval_s,
    )


def press(
    combo: str,
    hold_ms: int | None = None,
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
) -> str:
    """Pulsa un combo de botones (ej. R+A) opcionalmente durante hold_ms."""
    cmd = f"press {combo}" if hold_ms is None else f"press {combo} {hold_ms}"
    return send_command(
        cmd,
        host=host,
        port=port,
        timeout=timeout,
        cmd_timeout_s=cmd_timeout_s,
        poll_interval_s=poll_interval_s,
    )


def seq(
    sequence: str,
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
) -> str:
    """Ejecuta una secuencia de pasos separados por ';' (ej. A:200;wait:1500;R+A:1200)."""
    return send_command(
        f"seq {sequence}",
        host=host,
        port=port,
        timeout=timeout,
        cmd_timeout_s=cmd_timeout_s,
        poll_interval_s=poll_interval_s,
    )


def _ensure_auto_flag(*, host: str, port: int, timeout: float) -> None:
    """Crea /switch/tanda/auto.flag (b'1\\n') via FTP antes de relanzar el juego."""
    sw2 = load_sw2_ftp()
    ftp = _open_and_stor_with_retry(
        sw2,
        host=host,
        port=port,
        timeout=timeout,
        remote_path=REMOTE_AUTO_FLAG,
        payload=b"1\n",
    )
    ftp.close()


def recover_launcher(
    recover_seq: str = DEFAULT_RECOVER_SEQ,
    *,
    host: str,
    port: int,
    timeout: float,
    cmd_timeout_s: float = DEFAULT_CMD_TIMEOUT_S,
    poll_interval_s: float = DEFAULT_POLL_INTERVAL_S,
) -> str:
    """Asegura auto.flag y envia la secuencia de recuperacion del launcher tras kill-app."""
    _ensure_auto_flag(host=host, port=port, timeout=timeout)
    return seq(
        recover_seq,
        host=host,
        port=port,
        timeout=timeout,
        cmd_timeout_s=cmd_timeout_s,
        poll_interval_s=poll_interval_s,
    )


def build_parser() -> argparse.ArgumentParser:
    """Construye el parser CLI de plugin_ctl."""
    sw2 = load_sw2_ftp()
    p = argparse.ArgumentParser(
        description="Control remoto del plugin kaiHEN (me1_tanda_ctl.nso) via FTP",
    )
    p.add_argument("--host", default=sw2.DEFAULT_HOST, help=f"Host FTP (defecto: {sw2.DEFAULT_HOST})")
    p.add_argument("--port", type=int, default=sw2.DEFAULT_PORT, help=f"Puerto FTP (defecto: {sw2.DEFAULT_PORT})")
    p.add_argument("--timeout", type=float, default=sw2.DEFAULT_TIMEOUT, help=f"Timeout FTP en s (defecto: {sw2.DEFAULT_TIMEOUT})")
    p.add_argument("--cmd-timeout", type=float, default=DEFAULT_CMD_TIMEOUT_S, help=f"Timeout de respuesta del plugin en s (defecto: {DEFAULT_CMD_TIMEOUT_S})")
    p.add_argument("--poll-interval", type=float, default=DEFAULT_POLL_INTERVAL_S, help=f"Intervalo de sondeo en s (defecto: {DEFAULT_POLL_INTERVAL_S})")

    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping", help="Comprueba que el plugin responde")
    sub.add_parser("shot", help="Guarda una captura JPEG en /me1/shots")
    sub.add_parser("status", help="Consulta estado de aplicacion activa y sesion RO")
    sub.add_parser("kill-app", help="Mata la aplicacion activa en consola")

    pp = sub.add_parser("press", help="Pulsa un combo de botones (ej. R+A)")
    pp.add_argument("combo", help="Botones separados por '+' (ej. A, R+A)")
    pp.add_argument("hold_ms", nargs="?", type=int, default=None, help="Duracion opcional en ms")

    ps = sub.add_parser("seq", help="Ejecuta una secuencia (ej. A:200;wait:1500;R+A:1200)")
    ps.add_argument("sequence", help="Secuencia de pasos separados por ';'")

    pr = sub.add_parser("recover-launcher", help="Secuencia de recuperacion hacia el launcher")
    pr.add_argument(
        "--recover-seq",
        default=DEFAULT_RECOVER_SEQ,
        help=f"Secuencia de recuperacion (defecto: {DEFAULT_RECOVER_SEQ})",
    )
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    kwargs = {
        "host": args.host,
        "port": args.port,
        "timeout": args.timeout,
        "cmd_timeout_s": args.cmd_timeout,
        "poll_interval_s": args.poll_interval,
    }
    try:
        if args.cmd == "ping":
            reply = ping(**kwargs)
        elif args.cmd == "shot":
            reply = send_command("SHOT", **kwargs)
        elif args.cmd == "status":
            reply = status(**kwargs)
        elif args.cmd == "kill-app":
            reply = kill_app(**kwargs)
        elif args.cmd == "press":
            reply = press(args.combo, args.hold_ms, **kwargs)
        elif args.cmd == "seq":
            reply = seq(args.sequence, **kwargs)
        elif args.cmd == "recover-launcher":
            reply = recover_launcher(args.recover_seq, **kwargs)
        else:
            raise ValueError(f"Subcomando desconocido: {args.cmd}")
    except (PluginCommandError, TimeoutError, OSError, ftplib.Error, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    print(reply)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
