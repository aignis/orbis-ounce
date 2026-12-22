#!/usr/bin/env python3
"""Tests unitarios T5967: reintentos FTP 550/timeout en plugin_ctl/go.flag y no-go.flag si falla kill-app."""
from __future__ import annotations

import ftplib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import plugin_ctl  # noqa: E402
import tanda  # noqa: E402


class _FakeFtp:
    def __init__(self, stor_side_effect=None, out_text: str = "OK pong\n") -> None:
        self._stor_side_effect = stor_side_effect
        self._out_text = out_text
        self.closed = False
        self.commands: list[str] = []

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    def close(self) -> None:
        self.closed = True

    def cwd(self, _path: str) -> None:
        return None

    def mkd(self, _path: str) -> None:
        return None

    def delete(self, _path: str) -> None:
        return None

    def storbinary(self, cmd: str, _fh) -> None:
        self.commands.append(cmd)
        if self._stor_side_effect is not None:
            self._stor_side_effect(cmd)

    def retrbinary(self, cmd: str, callback) -> None:
        if cmd == f"RETR {plugin_ctl.REMOTE_PLUGIN_OUT}":
            callback(self._out_text.encode("utf-8"))


class _FakeSw2:
    def __init__(self, ftp_factory) -> None:
        self._ftp_factory = ftp_factory

    def ftp_connect(self, _host: str, _port: int, _timeout: float):
        return self._ftp_factory()


class TestPluginAndGoFlagRetries(unittest.TestCase):
    def test_send_command_retries_550_and_timeout_with_2s_delay(self) -> None:
        attempts = {"n": 0}
        sleeps: list[float] = []

        def _stor_effect(_cmd: str) -> None:
            attempts["n"] += 1
            if attempts["n"] == 1:
                raise ftplib.error_perm("550 Cannot open file")
            if attempts["n"] == 2:
                raise TimeoutError("timed out")

        sw2 = _FakeSw2(lambda: _FakeFtp(stor_side_effect=_stor_effect, out_text="OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0\n"))
        with (
            mock.patch.object(plugin_ctl, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(plugin_ctl.time, "sleep", side_effect=sleeps.append),
        ):
            res = plugin_ctl.send_command("status", host="192.0.2.10", port=5000, timeout=5.0)

        self.assertEqual(res, "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0")
        self.assertEqual(attempts["n"], 3)
        self.assertEqual(sleeps, [2.0, 2.0])

    def test_ensure_auto_flag_retries_and_raises_after_3_attempts(self) -> None:
        attempts = {"n": 0}
        sleeps: list[float] = []

        def _stor_effect(_cmd: str) -> None:
            attempts["n"] += 1
            raise TimeoutError("timed out")

        sw2 = _FakeSw2(lambda: _FakeFtp(stor_side_effect=_stor_effect))
        with (
            mock.patch.object(plugin_ctl, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(plugin_ctl.time, "sleep", side_effect=sleeps.append),
        ):
            with self.assertRaises(TimeoutError):
                plugin_ctl._ensure_auto_flag(host="192.0.2.10", port=5000, timeout=5.0)

        self.assertEqual(attempts["n"], 3)
        self.assertEqual(sleeps, [2.0, 2.0])

    def test_upload_go_flag_retries_550_and_timeout(self) -> None:
        calls: list[list[str]] = []
        sleeps: list[float] = []

        def _fake_run_sw2_ftp(cli_args: list[str], _host: str, _port: int, _timeout: float):
            calls.append(cli_args)
            if cli_args[1].endswith("go.flag"):
                go_try = sum(1 for c in calls if c[1].endswith("go.flag"))
                if go_try == 1:
                    raise RuntimeError("sw2_ftp put fallo (rc=1): 550 Cannot open file")
                if go_try == 2:
                    raise RuntimeError("sw2_ftp put fallo (rc=1): TimeoutError timed out")
            return mock.Mock(returncode=0)

        with (
            tempfile.TemporaryDirectory() as td,
            mock.patch.object(tanda, "run_sw2_ftp", side_effect=_fake_run_sw2_ftp),
            mock.patch.object(tanda.time, "sleep", side_effect=sleeps.append),
        ):
            tanda._upload_tanda_run_files(
                Path(td),
                ["/switch/CTRL.nro"],
                "t5967",
                "192.0.2.10",
                5000,
                5.0,
                send_go_flag=True,
            )

        go_calls = [c for c in calls if c[1].endswith("go.flag")]
        self.assertEqual(len(go_calls), 3)
        self.assertEqual(sleeps, [2.0, 2.0])

    def test_run_plugin_recover_retries_550_after_kill_app(self) -> None:
        status_calls = {"n": 0}
        sleeps: list[float] = []
        go_uploaded = {"flag": False}

        def _fake_status(host, port, timeout):
            status_calls["n"] += 1
            if status_calls["n"] == 1:
                return "OK status app=1 pid=767 tid=0x0400633007d48000 ro=1 rc=0x0"
            if status_calls["n"] == 2:
                raise ftplib.error_perm("550 Cannot open file (STOR /switch/tanda/plugin_cmd.txt)")
            if status_calls["n"] == 3:
                return "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0"
            return "OK status app=1 pid=900 tid=0x0400633007d48000 ro=1 rc=0x0"

        def _before_recover() -> bool:
            go_uploaded["flag"] = True
            return True

        with (
            mock.patch.object(tanda, "asegurar_lanzador", return_value=None),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=_fake_status),
            mock.patch.object(tanda.plugin_ctl, "kill_app", return_value="OK kill_app pid=767"),
            mock.patch.object(tanda.plugin_ctl, "recover_launcher", return_value="OK seq 5"),
            mock.patch.object(tanda.time, "sleep", side_effect=sleeps.append),
        ):
            ok = tanda._run_plugin_recover(
                "192.0.2.10",
                5000,
                5.0,
                poll_interval_s=0.01,
                ro_grace_s=0.01,
                launch_wait_s=0.1,
                before_recover=_before_recover,
            )

        self.assertTrue(ok)
        self.assertTrue(go_uploaded["flag"])
        self.assertIn(2.0, sleeps)

    def test_run_plugin_recover_does_not_upload_go_flag_if_kill_app_fails(self) -> None:
        kill_calls = {"n": 0}
        sleeps: list[float] = []
        go_uploaded = {"flag": False}

        def _failing_kill_app(host, port, timeout):
            kill_calls["n"] += 1
            raise ftplib.error_perm("550 Cannot open file (STOR /switch/tanda/plugin_cmd.txt)")

        def _before_recover() -> bool:
            go_uploaded["flag"] = True
            return True

        with (
            mock.patch.object(tanda, "asegurar_lanzador", return_value=None),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(
                tanda.plugin_ctl,
                "status",
                return_value="OK status app=1 pid=767 tid=0x0400633007d48000 ro=1 rc=0x0",
            ),
            mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=_failing_kill_app),
            mock.patch.object(tanda, "_check_launcher_or_run_started", return_value="launcher_ro"),
            mock.patch.object(tanda.time, "sleep", side_effect=sleeps.append),
        ):
            ok = tanda._run_plugin_recover(
                "192.0.2.10",
                5000,
                5.0,
                before_recover=_before_recover,
            )

        self.assertFalse(ok)
        self.assertFalse(go_uploaded["flag"])
        self.assertEqual(kill_calls["n"], 3)
        self.assertEqual(sleeps, [2.0, 2.0])


if __name__ == "__main__":
    unittest.main()
