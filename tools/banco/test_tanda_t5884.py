"""Tests T5884/T5887: kill-app -> esperar app=0 -> subir lista/go.flag -> recover-launcher en cada pasada y reintento."""
from __future__ import annotations

import contextlib
import io
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import tanda


class _RecordingFTP:
    def __init__(self, events: list[str]) -> None:
        self.events = events

    def storbinary(self, cmd: str, stream) -> None:
        payload = stream.read().decode("utf-8").strip()
        self.events.append(f"stor:{cmd}:{payload}")


class TandaT5884Tests(unittest.TestCase):
    def _spec(self, name: str, bid: str) -> tanda.NroSpec:
        return tanda.NroSpec(
            local_path=Path(f"/tmp/{name}"),
            remote_name=name,
            remote_path=f"/switch/{name}",
            size=1024,
            sha256="0" * 64,
            build_id=bid,
            is_control=(name.startswith("CTRL")),
        )

    def test_two_consecutive_passes_kill_then_upload_lista_and_go_then_recover(self) -> None:
        events: list[str] = []
        s1 = self._spec("CTRL.nro", "a" * 32)
        s2 = self._spec("CAND.nro", "b" * 32)
        status_seq = iter([
            # Pasada 1: app=1 -> kill-app -> app=0 -> recover -> app=1 ro=1 -> status post-recover
            "OK status app=1 pid=751 tid=0x100 ro=1 rc=0x0",
            "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0",
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
            # Pasada 2: app=1 -> kill-app -> app=0 -> recover -> app=1 ro=1 -> status post-recover
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
            "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0",
            "OK status app=1 pid=753 tid=0x100 ro=1 rc=0x0",
            "OK status app=1 pid=753 tid=0x100 ro=1 rc=0x0",
        ])
        pass_counter = {"n": 0}

        def fake_sw2_put(cli_args, *_a, **_kw):
            if cli_args[0] == "put":
                events.append(f"put:{cli_args[2]}")
            return mock.MagicMock(returncode=0, stdout="", stderr="")

        def fake_status(**_kw):
            res = next(status_seq)
            events.append(f"status:{res.split('app=')[1].split()[0]}")
            return res

        def fake_kill(**_kw):
            events.append("kill-app")
            return "OK kill_app"

        def fake_recover(_seq, **_kw):
            events.append("recover-launcher")
            return "OK seq 5"

        def fake_esperar(**kwargs):
            pass_counter["n"] += 1
            n = pass_counter["n"]
            line = kwargs["meta"]["lista"][0]
            bid = s1.build_id if line == s1.remote_path else s2.build_id
            events.append(f"esperar:{n}")
            return {
                "finished": True,
                "hung_builds": [],
                "recovered_builds": [],
                "recoveries": [],
                "seen_sessions": {bid: [f"run_{n}"]},
                "progress": {
                    "completed": 1,
                    "finished": True,
                    "run_lines": [],
                    "estado": "STATUS=COMPLETED",
                },
            }

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(None),
            directory_entries=lambda *_a, **_kw: [],
        )
        meta = {
            "tanda": "t5884-two-passes",
            "lista": [s1.remote_path, s2.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {s1.build_id: [], s2.build_id: []},
        }
        with (
            tempfile.TemporaryDirectory() as td,
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "run_sw2_ftp", side_effect=fake_sw2_put),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_ensure_go_flag_deleted"),
            mock.patch.object(tanda, "asegurar_lanzador"),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=fake_status),
            mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=fake_kill),
            mock.patch.object(tanda.plugin_ctl, "recover_launcher", side_effect=fake_recover),
            mock.patch.object(tanda, "esperar", side_effect=fake_esperar),
            mock.patch.object(tanda.time, "sleep"),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[s1, s2],
                out_dir=Path(td) / "out",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertTrue(res["finished"])
        expected_one = lambda n: [
            "status:1",
            "kill-app",
            "status:0",
            f"put:{tanda.REMOTE_LISTA}",
            f"put:{tanda.REMOTE_ESTADO}",
            f"put:{tanda.REMOTE_RESUMEN}",
            f"put:{tanda.REMOTE_GO_FLAG}",
            "recover-launcher",
            "status:1",
            "status:1",
            f"esperar:{n}",
        ]
        self.assertEqual(events, expected_one(1) + expected_one(2))

    def test_kill_failure_does_not_upload_lista_or_go_flag(self) -> None:
        events: list[str] = []
        s1 = self._spec("CTRL.nro", "e" * 32)
        cleanup_reasons: list[str] = []

        def fake_sw2_put(cli_args, *_a, **_kw):
            if cli_args[0] == "put":
                events.append(f"put:{cli_args[2]}")
            return mock.MagicMock(returncode=0, stdout="", stderr="")

        def fake_status(**_kw):
            events.append("status:1")
            return "OK status app=1 pid=751 tid=0x100 ro=1 rc=0x0"

        def fake_kill(**_kw):
            events.append("kill-app")
            return "OK kill_app"

        def fake_recover(_seq, **_kw):
            events.append("recover-launcher")
            return "OK seq 5"

        def fake_cleanup(_host, _port, _timeout, *, reason: str = ""):
            cleanup_reasons.append(reason)
            return True

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(None),
            directory_entries=lambda *_a, **_kw: [],
        )
        meta = {
            "tanda": "t5887-kill-fail",
            "lista": [s1.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {s1.build_id: []},
        }
        with (
            tempfile.TemporaryDirectory() as td,
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "run_sw2_ftp", side_effect=fake_sw2_put),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_ensure_go_flag_deleted"),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort", side_effect=fake_cleanup),
            mock.patch.object(tanda, "asegurar_lanzador"),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=fake_status),
            mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=fake_kill),
            mock.patch.object(tanda.plugin_ctl, "recover_launcher", side_effect=fake_recover),
            mock.patch.object(tanda, "_wait_plugin_app_state", return_value=None),
            mock.patch.object(tanda, "esperar", side_effect=AssertionError("esperar must not run")),
            mock.patch.object(tanda.time, "sleep"),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[s1],
                out_dir=Path(td) / "out",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertFalse(res["finished"])
        self.assertTrue(res["launcher_not_active"])
        self.assertEqual(events, ["status:1", "kill-app"])
        self.assertEqual(
            cleanup_reasons,
            ["fallo recover antes de pasada 1/1", "fin/interrupcion de pasada"],
        )

    def test_launch_retry_kills_then_reuploads_go_flag_then_recover_without_deleting_first(self) -> None:
        events: list[str] = []
        reloj = 0.0
        recovered_once = False
        spec = self._spec("CAND.nro", "c" * 32)
        fake_ftp = _RecordingFTP(events)
        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=lambda *_a, **_kw: [],
        )
        status_seq = iter([
            "OK status app=1 pid=751 tid=0x100 ro=1 rc=0x0",
            "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0",
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
        ])

        def fake_fetch(_ftp, remote_path: str) -> str:
            if not recovered_once:
                return ""
            if remote_path == tanda.REMOTE_RESUMEN:
                return f"LAUNCH [1/1] {spec.remote_path}\nDONE [1/1] {spec.remote_path} last_rc=0x0\n"
            if remote_path == tanda.REMOTE_ESTADO:
                return "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
            return ""

        def fake_status(**_kw):
            res = next(status_seq)
            events.append(f"status:{res.split('app=')[1].split()[0]}")
            return res

        def fake_kill(**_kw):
            events.append("kill-app")
            return "OK kill_app"

        def fake_recover(_seq, **_kw):
            nonlocal recovered_once
            events.append("recover-launcher")
            recovered_once = True
            return "OK seq 5"

        def fake_cleanup(_host, _port, _timeout, *, reason: str = ""):
            events.append(f"delete-go:{reason}")
            return True

        def dormir(segundos: float) -> None:
            nonlocal reloj
            reloj += segundos

        meta = {
            "tanda": "t5884-retry",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {spec.build_id: []},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=fake_fetch),
            mock.patch.object(tanda, "asegurar_lanzador"),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=fake_status),
            mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=fake_kill),
            mock.patch.object(tanda.plugin_ctl, "recover_launcher", side_effect=fake_recover),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort", side_effect=fake_cleanup),
            mock.patch.object(tanda.plugin_ctl, "_ensure_remote_dir"),
            mock.patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            mock.patch.object(tanda.time, "sleep", side_effect=dormir),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.esperar(
                meta=meta,
                specs=[spec],
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=5.0,
                use_plugin_recover=True,
                launch_ack_timeout_s=75.0,
            )

        self.assertTrue(res["finished"])
        self.assertEqual(
            events,
            [
                "status:1",
                "kill-app",
                "status:0",
                f"stor:STOR {tanda.REMOTE_GO_FLAG}:tanda=t5884-retry",
                "recover-launcher",
                "status:1",
                "status:1",
                "delete-go:tras LAUNCH",
            ],
        )

    def test_launch_retry_exhausted_deletes_go_flag_and_returns_launcher_not_active(self) -> None:
        events: list[str] = []
        reloj = 0.0
        spec = self._spec("CAND.nro", "d" * 32)
        fake_ftp = _RecordingFTP(events)
        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=lambda *_a, **_kw: [],
        )
        status_seq = iter([
            "OK status app=1 pid=751 tid=0x100 ro=1 rc=0x0",
            "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0",
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
            "OK status app=1 pid=752 tid=0x100 ro=1 rc=0x0",
        ])

        def fake_status(**_kw):
            res = next(status_seq)
            events.append(f"status:{res.split('app=')[1].split()[0]}")
            return res

        def fake_kill(**_kw):
            events.append("kill-app")
            return "OK kill_app"

        def fake_recover(_seq, **_kw):
            events.append("recover-launcher")
            return "OK seq 5"

        def fake_cleanup(_host, _port, _timeout, *, reason: str = ""):
            events.append(f"delete-go:{reason}")
            return True

        def dormir(segundos: float) -> None:
            nonlocal reloj
            reloj += segundos

        meta = {
            "tanda": "t5884-exhausted",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {spec.build_id: []},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_fetch_remote_text", return_value=""),
            mock.patch.object(tanda, "asegurar_lanzador"),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=fake_status),
            mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=fake_kill),
            mock.patch.object(tanda.plugin_ctl, "recover_launcher", side_effect=fake_recover),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort", side_effect=fake_cleanup),
            mock.patch.object(tanda.plugin_ctl, "_ensure_remote_dir"),
            mock.patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            mock.patch.object(tanda.time, "sleep", side_effect=dormir),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.esperar(
                meta=meta,
                specs=[spec],
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=5.0,
                use_plugin_recover=True,
                launch_ack_timeout_s=75.0,
            )

        self.assertFalse(res["finished"])
        self.assertTrue(res["launcher_not_active"])
        self.assertEqual(
            events,
            [
                "status:1",
                "kill-app",
                "status:0",
                f"stor:STOR {tanda.REMOTE_GO_FLAG}:tanda=t5884-exhausted",
                "recover-launcher",
                "status:1",
                "status:1",
                "delete-go:timeout LAUNCH",
            ],
        )


if __name__ == "__main__":
    unittest.main()
