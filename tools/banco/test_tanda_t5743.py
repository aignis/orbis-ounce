"""Pruebas unitarias para T5743: launch_acked real y falso arranque en 60s."""

import contextlib
import io
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import tanda


class _FakeFTP:
    def __init__(self, remote_files: dict[str, str]):
        self.remote_files = remote_files
        self.stor_calls: list[str] = []

    def storbinary(self, cmd: str, fp):
        path = cmd.split(" ", 1)[1]
        self.stor_calls.append(path)
        self.remote_files[path] = fp.read().decode("utf-8", errors="replace")
        return "226 Transfer complete"


def _make_spec(build_id: str = "da7b0000") -> tanda.NroSpec:
    return tanda.NroSpec(
        local_path=Path("CTRL.nro"),
        remote_name="CTRL.nro",
        remote_path="/switch/CTRL.nro",
        build_id=build_id,
        sha256="0" * 64,
        size=128,
        is_control=True,
    )


class TestTandaT5743(unittest.TestCase):
    def test_expected_has_new_run_with_estado_na_does_not_ack_launch(self):
        """expected_has_new_run sin LAUNCH ni RUNNING en estado/resumen no debe dar launch_acked."""
        reloj = 0.0
        recover_times: list[float] = []
        cleanup_reasons: list[str] = []
        spec = _make_spec()
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{spec.build_id}"
        remote_files: dict[str, str] = {}
        fake_ftp = _FakeFTP(remote_files)
        recovered_once = False

        def dormir(segundos: float):
            nonlocal reloj
            reloj += segundos
            self.assertLessEqual(reloj, 60.0)

        def listar(_ftp, ruta: str):
            if ruta == build_dir:
                return [{"name": "run_001", "directory": True}]
            if ruta == f"{build_dir}/run_001":
                return [{"name": "t8-upstream.log", "bytes": 100, "directory": False}]
            return []

        def fake_fetch(_ftp, ruta: str) -> str:
            if not recovered_once:
                # Simula el fallo real: hay run_dir nuevo pero estado/resumen siguen vacios (N/A)
                return ""
            if ruta == tanda.REMOTE_RESUMEN:
                if reloj >= 20.0:
                    return f"LAUNCH [1/1] {spec.remote_path}\nDONE [1/1] {spec.remote_path} last_rc=0x0\n"
                return f"LAUNCH [1/1] {spec.remote_path}\n"
            if ruta == tanda.REMOTE_ESTADO:
                if reloj >= 20.0:
                    return "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                return f"INDEX=0\nCURRENT={spec.remote_path}\nSTATUS=RUNNING\n"
            return ""

        def fake_recover(**_kw):
            nonlocal recovered_once
            before = _kw.get("before_recover")
            if before is not None and not before():
                return False
            recover_times.append(reloj)
            recovered_once = True
            return True

        def fake_cleanup(_host, _port, _timeout, *, reason: str = ""):
            cleanup_reasons.append(reason)

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=listar,
        )
        meta = {
            "tanda": "t_t5743_ack",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": False,
            "pre_sessions": {},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=fake_fetch),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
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
                launch_ack_timeout_s=10.0,
            )

        self.assertTrue(res["finished"])
        self.assertEqual(recover_times, [10.0])
        # T5887: en el reintento no se borra go.flag antes del recover; se re-sube tras app=0
        # desde before_recover antes de recover-launcher y solo se borra tras LAUNCH.
        self.assertEqual(cleanup_reasons, ["tras LAUNCH"])

    def test_startup_stall_60s_recovers_without_waiting_180s(self):
        """Si active_run_dir existe pero no crece ni t8-upstream.log ni fps.jsonl en 60s, recupera a los 60s."""
        reloj = 0.0
        recover_times: list[float] = []
        spec = _make_spec()
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{spec.build_id}"
        fake_ftp = _FakeFTP({})

        def dormir(segundos: float):
            nonlocal reloj
            reloj += segundos
            self.assertLess(reloj, 120.0, "No debe esperar 180s de STALL_TIMEOUT_S")

        def listar(_ftp, ruta: str):
            if ruta == build_dir:
                return [{"name": "run_001", "directory": True}]
            if ruta == f"{build_dir}/run_001":
                return [{"name": "t8-upstream.log", "bytes": 64, "directory": False}]
            return []

        def fake_fetch(_ftp, ruta: str) -> str:
            if ruta == tanda.REMOTE_RESUMEN:
                return f"LAUNCH [1/1] {spec.remote_path}\n"
            if ruta == tanda.REMOTE_ESTADO:
                return f"INDEX=0\nCURRENT={spec.remote_path}\nSTATUS=RUNNING\n"
            return ""

        def fake_recover(**_kw):
            recover_times.append(reloj)
            return True

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=listar,
        )
        meta = {
            "tanda": "t_t5743_startup_60",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=fake_fetch),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
            mock.patch.object(tanda, "_is_plugin_app_dead", return_value=False),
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
                poll_interval_s=15.0,
                use_plugin_recover=True,
            )

        self.assertTrue(res["finished"])
        self.assertEqual(recover_times, [60.0])
        self.assertEqual(res["recoveries"][0]["reason"], "sin_crecimiento_run")

    def test_t8_upstream_log_growth_prevents_60s_false_start_and_fps_keeps_180s_stall(self):
        """Mientras t8-upstream.log crezca en arranque no dispara 60s; tras fps.jsonl>0 mantiene 180s."""
        reloj = 0.0
        recover_times: list[float] = []
        spec = _make_spec()
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{spec.build_id}"
        fake_ftp = _FakeFTP({})

        def dormir(segundos: float):
            nonlocal reloj
            reloj += segundos
            self.assertLessEqual(reloj, 300.0)

        def listar(_ftp, ruta: str):
            if ruta == build_dir:
                return [{"name": "run_001", "directory": True}]
            if ruta == f"{build_dir}/run_001":
                entries = [{"name": "t8-upstream.log", "bytes": 100 + int(min(reloj, 65.0) * 10), "directory": False}]
                if reloj >= 70.0:
                    entries.append({"name": "fps.jsonl", "bytes": int(min(reloj - 70.0, 10.0) * 50) + 10, "directory": False})
                return entries
            return []

        def fake_fetch(_ftp, ruta: str) -> str:
            if ruta == tanda.REMOTE_RESUMEN:
                return f"LAUNCH [1/1] {spec.remote_path}\n"
            if ruta == tanda.REMOTE_ESTADO:
                return f"INDEX=0\nCURRENT={spec.remote_path}\nSTATUS=RUNNING\n"
            return ""

        def fake_recover(**_kw):
            recover_times.append(reloj)
            return True

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=listar,
        )
        meta = {
            "tanda": "t_t5743_180",
            "lista": [spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=fake_fetch),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
            mock.patch.object(tanda, "_is_plugin_app_dead", return_value=False),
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
                poll_interval_s=15.0,
                timeout_nro_s=300.0,
                use_plugin_recover=True,
            )

        self.assertTrue(res["finished"])
        # fps.jsonl deja de crecer a los 80s (t=70..80), con STALL_TIMEOUT_S=180s recupera a los 260s.
        # Nota: con poll_interval_s=15s, ultimo crecimiento visto en t=90 o t=75?
        # t=0,15,30,45,60,75(fps=260),90(fps=510), luego no crece => last_activity_at=90 => 90+180=270.0
        self.assertEqual(recover_times, [270.0])


if __name__ == "__main__":
    unittest.main()
