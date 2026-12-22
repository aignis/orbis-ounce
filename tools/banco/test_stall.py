"""Pruebas del supervisor con tama?os FTP y reloj simulados."""

import unittest
from contextlib import nullcontext
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import tanda


class TestStall(unittest.TestCase):
    def simular(self, *, aparece, termina, archivos):
        reloj = 0.0
        recuperaciones = []
        ftp = object()
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/build"
        spec = tanda.NroSpec(Path("test.nro"), "test.nro", "/switch/test.nro", "build", "", 0, False)

        def dormir(segundos):
            nonlocal reloj
            self.assertGreater(segundos, 0)
            reloj += segundos
            self.assertLessEqual(reloj, termina)

        def listar(_ftp, ruta):
            if ruta == build_dir:
                return [{"name": "run", "directory": True}] if reloj >= aparece else []
            self.assertEqual(ruta, f"{build_dir}/run")
            return [
                {"name": nombre, "bytes": tam, "directory": False}
                for nombre, tam in archivos(reloj).items()
            ]

        def leer(_ftp, ruta):
            if ruta == tanda.REMOTE_ESTADO:
                return "STATUS=COMPLETED" if reloj >= termina else "STATUS=RUNNING"
            return ""

        def recuperar(**_kwargs):
            recuperaciones.append(reloj)
            return True

        sw2 = SimpleNamespace(ftp_connect=lambda *_: nullcontext(ftp), directory_entries=listar)
        with (
            patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            patch.object(tanda.time, "sleep", side_effect=dormir),
            patch.object(tanda, "_fetch_remote_text", side_effect=leer),
            patch.object(tanda, "_run_plugin_recover", side_effect=recuperar),
        ):
            resultado = tanda.esperar(
                {"lista": [spec.remote_path], "tanda": "test"},
                [spec], "host", 21, 1, use_plugin_recover=True,
            )
        return resultado, recuperaciones

    def test_stall_timeout_default_is_180(self):
        self.assertEqual(tanda.STALL_TIMEOUT_S, 180.0)
        args = tanda.build_parser().parse_args([])
        self.assertEqual(args.stall_timeout_s, 180.0)

    def test_recupera_tras_60_s_sin_crecimiento_antes_de_fps(self):
        resultado, recuperaciones = self.simular(
            aparece=75,
            termina=390,
            archivos=lambda t: {"terminal.log": int(min(t, 150))},
        )
        self.assertEqual(recuperaciones, [210.0])
        self.assertEqual(resultado["recoveries"][0]["reason"], "sin_crecimiento_run")
        self.assertTrue(resultado["recoveries"][0]["recovered"])

    def test_fps_creciente_evitan_stall_con_logs_quietos(self):
        resultado, recuperaciones = self.simular(
            aparece=0,
            termina=150,
            archivos=lambda t: {"terminal.log": 42, "fps.jsonl": int(t)},
        )
        self.assertEqual(recuperaciones, [])
        self.assertTrue(resultado["finished"])
        self.assertEqual(resultado["hung_builds"], [])

    def test_fps_fijo_dispara_stall_aunque_terminal_crezca(self):
        resultado, recuperaciones = self.simular(
            aparece=0,
            termina=250,
            archivos=lambda t: {"terminal.log": int(t), "fps.jsonl": int(min(t, 30))},
        )
        self.assertEqual(recuperaciones, [210.0])
        self.assertEqual(resultado["recoveries"][0]["reason"], "sin_crecimiento_run")
        self.assertTrue(resultado["recoveries"][0]["recovered"])


class TestTimeoutRunStart(unittest.TestCase):
    def _run_sim(self, *, launch_at, fps_at, termina, timeout_run_s, poll_s=10.0):
        reloj = 0.0
        ftp = object()
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/build"
        spec = tanda.NroSpec(Path("test.nro"), "test.nro", "/switch/test.nro", "build", "", 0, False)

        def dormir(segundos):
            nonlocal reloj
            self.assertGreater(segundos, 0)
            reloj += segundos
            self.assertLessEqual(reloj, max(termina, (launch_at or fps_at or 0) + timeout_run_s) + 1.0)

        def listar(_ftp, ruta):
            if fps_at is None or reloj < fps_at:
                return []
            if ruta == build_dir:
                return [{"name": "run", "directory": True}]
            if ruta == f"{build_dir}/run":
                return [{"name": "fps.jsonl", "bytes": int(reloj - fps_at) + 1, "directory": False}]
            return []

        def leer(_ftp, ruta):
            if ruta == tanda.REMOTE_RESUMEN:
                if termina is not None and reloj >= termina:
                    return "LAUNCH [1/1] /switch/test.nro\nDONE [1/1] /switch/test.nro\nTANDA_COMPLETADA\n"
                if launch_at is not None and reloj >= launch_at:
                    return "LAUNCH [1/1] /switch/test.nro\n"
                return ""
            if ruta == tanda.REMOTE_ESTADO:
                if termina is not None and reloj >= termina:
                    return "STATUS=COMPLETED"
                return "STATUS=RUNNING"
            return ""

        sw2 = SimpleNamespace(ftp_connect=lambda *_: nullcontext(ftp), directory_entries=listar)
        with (
            patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            patch.object(tanda.time, "sleep", side_effect=dormir),
            patch.object(tanda, "_fetch_remote_text", side_effect=leer),
        ):
            res = tanda.esperar(
                {"lista": [spec.remote_path], "tanda": "test"},
                [spec],
                "host",
                21,
                1,
                poll_interval_s=poll_s,
                timeout_nro_s=timeout_run_s,
            )
        return res, reloj

    def test_espera_previa_a_launch_no_consume_timeout_run_s(self):
        # 100s antes de LAUNCH con timeout_run_s=60s; la pasada dura 50s tras LAUNCH (t=150).
        res, reloj = self._run_sim(launch_at=100.0, fps_at=None, termina=150.0, timeout_run_s=60.0)
        self.assertTrue(res["finished"])
        self.assertEqual(res["hung_builds"], [])
        self.assertEqual(reloj, 150.0)

    def test_timeout_run_s_vence_desde_launch_si_no_termina(self):
        # 100s antes de LAUNCH con timeout_run_s=60s; si no termina, vence en t=160 (no t=60).
        res, reloj = self._run_sim(launch_at=100.0, fps_at=None, termina=999.0, timeout_run_s=60.0)
        self.assertFalse(res["finished"])
        self.assertEqual(res["hung_builds"], ["build"])
        self.assertEqual(reloj, 160.0)

    def test_espera_previa_a_primer_fps_jsonl_no_consume_timeout_run_s(self):
        # Sin LAUNCH en resumen.txt, pero con primer fps.jsonl en t=100s y fin en t=150s.
        res, reloj = self._run_sim(launch_at=None, fps_at=100.0, termina=150.0, timeout_run_s=60.0)
        self.assertTrue(res["finished"])
        self.assertEqual(res["hung_builds"], [])
        self.assertEqual(reloj, 150.0)
