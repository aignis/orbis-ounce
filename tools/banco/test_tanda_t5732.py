"""Pruebas unitarias para los 3 arreglos de T5732 en tools/banco/tanda.py."""

import contextlib
import hashlib
import io
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import tanda


class _FakeFTP:
    def __init__(self):
        self.files = {}
        self.deletes = []

    def delete(self, path):
        self.deletes.append(path)
        self.files.pop(path, None)
        return "250 Deleted"

    def retrbinary(self, cmd, cb):
        path = cmd.split(" ", 1)[1]
        if path not in self.files:
            raise tanda.ftplib.error_perm("550 Not found")
        cb(self.files[path])


def _make_spec(tmpdir: Path) -> tanda.NroSpec:
    nro_path = tmpdir / "CTRL.nro"
    data = b"NRO0" + b"\x00" * 64
    nro_path.write_bytes(data)
    return tanda.NroSpec(
        local_path=nro_path,
        remote_name="CTRL.nro",
        remote_path="/switch/CTRL.nro",
        build_id="da7b0000",
        sha256=hashlib.sha256(data).hexdigest(),
        size=len(data),
        is_control=True,
    )


class TestTandaT5732(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory()
        self.tmp_path = Path(self.tmpdir.name)
        self.spec = _make_spec(self.tmp_path)

    def tearDown(self):
        self.tmpdir.cleanup()

    def _sw2_for_fake(self, fake: _FakeFTP):
        return SimpleNamespace(
            ftp_connect=lambda *_args, **_kw: contextlib.nullcontext(fake),
            directory_entries=lambda *_args, **_kw: [],
        )

    def test_app1_ro1_uses_fast_launch_ack_instead_of_preventive_recover(self):
        fake = _FakeFTP()
        sw2 = self._sw2_for_fake(fake)
        events = []

        def fake_recover(**_kw):
            before = _kw.get("before_recover")
            if before is not None and not before():
                return False
            events.append("recover")
            return True

        def fake_upload(_tmp, _lines, _tanda, _h, _p, _t, send_go_flag, go_extra=""):
            events.append(f"upload:go={send_go_flag}")

        meta = {
            "tanda": "t_t5732",
            "lista": [self.spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(
                tanda.plugin_ctl,
                "status",
                return_value="OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
            ),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_upload_tanda_run_files", side_effect=fake_upload),
            mock.patch.object(
                tanda,
                "esperar",
                return_value={
                    "finished": True,
                    "hung_builds": [],
                    "recovered_builds": [],
                    "recoveries": [],
                    "seen_sessions": {self.spec.build_id: ["run_001"]},
                    "progress": {"completed": 1, "finished": True, "run_lines": [], "estado": "STATUS=COMPLETED"},
                },
            ) as m_esperar,
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[self.spec],
                out_dir=self.tmp_path / "out",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertTrue(res["finished"])
        # T5887: lista y go.flag se suben desde before_recover (tras app=0) y antes de recover-launcher, incluso con app=1 ro=1.
        self.assertEqual(events, ["upload:go=True", "recover"])
        self.assertEqual(m_esperar.call_args.kwargs["launch_ack_timeout_s"], tanda.LAUNCH_ACK_TIMEOUT_S)

    def _simular_stall_esperar(self, *, status_reply: str, log_lines: str, timeout_nro_s: float = 300.0):
        reloj = 0.0
        recuperaciones = []
        ftp = object()
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{self.spec.build_id}"

        def dormir(segundos):
            nonlocal reloj
            reloj += segundos
            self.assertLessEqual(reloj, 120.0, "No debe esperar 180s de STALL_TIMEOUT_S")

        def listar(_ftp, ruta):
            if ruta == build_dir:
                return [{"name": "run_001", "directory": True}]
            if ruta == f"{build_dir}/run_001":
                return [
                    {"name": "terminal.log", "bytes": 100 if reloj >= 10.0 else int(reloj * 10), "directory": False}
                ]
            return []

        def leer(_ftp, ruta):
            if ruta == tanda.REMOTE_RESUMEN:
                return f"LAUNCH [1/1] {self.spec.remote_path}\n"
            if ruta == tanda.REMOTE_ESTADO:
                return "STATUS=RUNNING"
            if ruta == f"{build_dir}/run_001/terminal.log":
                return log_lines if reloj >= 10.0 else ""
            return ""

        def recuperar(**_kwargs):
            recuperaciones.append(reloj)
            return True

        sw2 = SimpleNamespace(ftp_connect=lambda *_: contextlib.nullcontext(ftp), directory_entries=listar)
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            mock.patch.object(tanda.time, "sleep", side_effect=dormir),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=leer),
            mock.patch.object(tanda.plugin_ctl, "status", return_value=status_reply),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=recuperar),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.esperar(
                {"lista": [self.spec.remote_path], "tanda": "t_t5732", "defer_per_run": True},
                [self.spec],
                "127.0.0.1",
                5000,
                1.0,
                poll_interval_s=5.0,
                timeout_nro_s=timeout_nro_s,
                use_plugin_recover=True,
            )
        return res, recuperaciones

    def test_heartbeat_stop_recovers_after_35s_without_waiting_180s(self):
        res, recuperaciones = self._simular_stall_esperar(
            status_reply="OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
            log_lines="TERMINAL event=heartbeat_stop\n",
        )
        self.assertEqual(recuperaciones, [45.0])
        self.assertEqual(res["recoveries"][0]["reason"], "heartbeat_stop")
        self.assertTrue(res["recoveries"][0]["recovered"])

    def test_app_dead_recovers_without_waiting_180s(self):
        res, recuperaciones = self._simular_stall_esperar(
            status_reply="OK status app=0 pid=0 tid=0x0000000000000000 ro=0 rc=0x00000000",
            log_lines="TERMINAL ok\n",
        )
        self.assertEqual(recuperaciones, [30.0])
        self.assertEqual(res["recoveries"][0]["reason"], "app_terminada_sin_done")
        self.assertTrue(res["recoveries"][0]["recovered"])

    def test_timeout_nro_with_app_dead_does_not_postpone_180s(self):
        res, recuperaciones = self._simular_stall_esperar(
            status_reply="OK status app=0 pid=0 tid=0x0000000000000000 ro=0 rc=0x00000000",
            log_lines="TERMINAL ok\n",
            timeout_nro_s=20.0,
        )
        self.assertEqual(recuperaciones, [20.0])
        self.assertTrue(res["recoveries"][0]["recovered"])

    def test_reintento_pasada_cleans_go_flag_and_marks_double_session(self):
        fake = _FakeFTP()
        sw2 = self._sw2_for_fake(fake)
        cleanups = []
        esperar_calls = [
            {
                "finished": True,
                "hung_builds": [],
                "recovered_builds": [self.spec.build_id],
                "recoveries": [{"idx": 0, "reason": "heartbeat_stop", "recovered": True}],
                "seen_sessions": {self.spec.build_id: ["da7b00a8"]},
                "progress": {"completed": 0, "finished": False, "run_lines": [], "estado": "STATUS=RUNNING"},
            },
            {
                "finished": True,
                "hung_builds": [],
                "recovered_builds": [],
                "recoveries": [],
                "seen_sessions": {self.spec.build_id: ["da7b00a8", "da7b00a9", "da7b00aa"]},
                "progress": {"completed": 1, "finished": True, "run_lines": [], "estado": "STATUS=COMPLETED"},
            },
        ]

        meta = {
            "tanda": "t_t5732",
            "lista": [self.spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        err_buf = io.StringIO()
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_run_plugin_recover", return_value=True) as m_rec,
            mock.patch.object(tanda, "_upload_tanda_run_files"),
            mock.patch.object(
                tanda,
                "_cleanup_go_flag_best_effort",
                side_effect=lambda *_a, **kw: cleanups.append(kw.get("reason", "")),
            ),
            mock.patch.object(tanda, "esperar", side_effect=esperar_calls),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(err_buf),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[self.spec],
                out_dir=self.tmp_path / "out_retry",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertTrue(res["finished"])
        self.assertEqual(m_rec.call_count, 2)
        self.assertIn("antes de REINTENTO_PASADA", cleanups)
        self.assertEqual(len(res["run_sessions"]), 1)
        self.assertEqual(res["run_sessions"][0]["sessions"], ["da7b00aa"])
        self.assertTrue(res["run_sessions"][0]["double_session"])
        self.assertEqual(res["run_sessions"][0]["discarded_sessions"], ["da7b00a9"])
        self.assertIn("AVISO DOBLE_SESION", err_buf.getvalue())
        self.assertEqual(len(meta["double_session_warnings"]), 1)


if __name__ == "__main__":
    unittest.main()
