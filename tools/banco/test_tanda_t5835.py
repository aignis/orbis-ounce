"""Tests T5835: siempre ejecutar _run_plugin_recover (kill-app si app=1 + recover-launcher) antes de go.flag."""
from __future__ import annotations

import contextlib
import io
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import tanda


def _fake_sw2():
    return SimpleNamespace(
        ftp_connect=lambda *_args, **_kw: contextlib.nullcontext(None),
        directory_entries=lambda *_args, **_kw: [],
    )


class TandaT5835Tests(unittest.TestCase):
    def _make_spec(self, line: str, bid: str) -> tanda.NroSpec:
        return tanda.NroSpec(
            local_path=Path("/tmp/fake.nro"),
            remote_name=line,
            remote_path=f"/switch/{line}",
            size=1024,
            sha256="0" * 64,
            build_id=bid,
            is_control=True,
        )

    def test_always_runs_recover_before_go_flag_even_with_app1_ro1(self):
        events: list[str] = []
        spec = self._make_spec("TEST-T5835.nro", "a" * 32)

        def fake_upload(_tmp, lines, _tanda, _h, _p, _t, send_go_flag, go_extra=""):
            events.append(f"upload:lines={len(lines)}:go={send_go_flag}")

        def fake_recover(**_kw):
            before = _kw.get("before_recover")
            if before is not None and not before():
                return False
            events.append("recover")
            return True

        def fake_esperar(**kwargs):
            events.append(f"esperar:timeout={kwargs.get('launch_ack_timeout_s')}")
            return {
                "finished": True,
                "hung_builds": [],
                "recovered_builds": [],
                "recoveries": [],
                "seen_sessions": {spec.build_id: ["run_001"]},
                "progress": {"completed": 1, "finished": True, "run_lines": [], "estado": "STATUS=COMPLETED"},
            }

        meta = {
            "tanda": "t5835-test",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        with (
            tempfile.TemporaryDirectory() as td,
            mock.patch.object(tanda, "load_sw2_ftp", return_value=_fake_sw2()),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_ensure_go_flag_deleted"),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
            mock.patch.object(tanda, "_upload_tanda_run_files", side_effect=fake_upload),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "esperar", side_effect=fake_esperar),
            mock.patch.object(
                tanda.plugin_ctl,
                "status",
                return_value="OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
            ),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[spec],
                out_dir=Path(td) / "out",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertTrue(res["finished"])
        self.assertEqual(
            events,
            [
                "upload:lines=1:go=True",
                "recover",
                f"esperar:timeout={tanda.LAUNCH_ACK_TIMEOUT_S}",
            ],
        )

    def test_recover_failure_aborts_without_uploading_go_flag(self):
        events: list[str] = []
        spec = self._make_spec("TEST-T5835-FAIL.nro", "b" * 32)

        def fake_upload(_tmp, lines, _tanda, _h, _p, _t, send_go_flag, go_extra=""):
            events.append(f"upload:lines={len(lines)}:go={send_go_flag}")

        def fake_recover(**_kw):
            events.append("recover:fail")
            return False

        cleanup_reasons: list[str] = []

        def fake_cleanup(_host, _port, _timeout, *, reason: str = ""):
            cleanup_reasons.append(reason)
            return True

        meta = {
            "tanda": "t5835-fail",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        with (
            tempfile.TemporaryDirectory() as td,
            mock.patch.object(tanda, "load_sw2_ftp", return_value=_fake_sw2()),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_ensure_go_flag_deleted"),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort", side_effect=fake_cleanup),
            mock.patch.object(tanda, "_upload_tanda_run_files", side_effect=fake_upload),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "esperar", side_effect=AssertionError("esperar must not run")),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[spec],
                out_dir=Path(td) / "out",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertFalse(res["finished"])
        self.assertTrue(res["launcher_not_active"])
        self.assertEqual(events, ["recover:fail"])
        self.assertEqual(
            cleanup_reasons,
            ["fallo recover antes de pasada 1/1", "fin/interrupcion de pasada"],
        )


if __name__ == "__main__":
    unittest.main()
