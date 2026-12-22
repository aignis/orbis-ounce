from __future__ import annotations

import ftplib
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import tanda


def _write_dummy_nro(path: Path, build_byte: int) -> None:
    data = bytearray(0x60)
    data[0x40:0x50] = bytes([build_byte] * 16)
    path.write_bytes(bytes(data))


def _write_fps(run_dir: Path, rows: list[dict]) -> None:
    run_dir.mkdir(parents=True, exist_ok=True)
    (run_dir / "fps.jsonl").write_text(
        "\n".join(json.dumps(r) for r in rows) + "\n",
        encoding="utf-8",
    )


class TestOrdenYPCLetters(unittest.TestCase):
    def test_orden_pccp_y_validaciones(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            nro_p = tdir / "cand.nro"
            nro_c = tdir / "ctrl.nro"
            _write_dummy_nro(nro_p, 0xAA)
            _write_dummy_nro(nro_c, 0xBB)

            letters = tanda.parse_orden_letters(["p", "C", "c", "P"])
            self.assertEqual(letters, ["P", "C", "C", "P"])

            specs = tanda.resolve_orden_specs(nro_p, nro_c, letters)
            self.assertEqual([s.remote_name for s in specs], ["ctrl.nro", "cand.nro"])
            self.assertTrue(specs[0].is_control)
            self.assertFalse(specs[1].is_control)

            lista = tanda.build_lista_lines(specs, modo="tanda", reps=2, orden=letters)
            self.assertEqual(
                lista,
                ["/switch/cand.nro", "/switch/ctrl.nro", "/switch/ctrl.nro", "/switch/cand.nro"],
            )

            # Solo P
            specs_p = tanda.resolve_orden_specs(nro_p, None, ["P", "P"])
            self.assertEqual(
                tanda.build_lista_lines(specs_p, modo="tanda", reps=2, orden=["P", "P"]),
                ["/switch/cand.nro", "/switch/cand.nro"],
            )

            # Errores claros
            with self.assertRaisesRegex(ValueError, "Letra invalida"):
                tanda.parse_orden_letters(["P", "X"])
            with self.assertRaisesRegex(ValueError, "falta --c"):
                tanda.resolve_orden_specs(nro_p, None, ["P", "C"])
            with self.assertRaisesRegex(ValueError, "falta --p"):
                tanda.resolve_orden_specs(None, nro_c, ["P", "C"])
            with self.assertRaisesRegex(ValueError, "no incluye 'P'"):
                tanda.resolve_orden_specs(nro_p, nro_c, ["C", "C"])
            with self.assertRaisesRegex(ValueError, "no incluye 'C'"):
                tanda.resolve_orden_specs(nro_p, nro_c, ["P", "P"])
            with self.assertRaisesRegex(ValueError, r"--fases requiere --c y --p \(o usa --orden explicito\)"):
                tanda.main(["--tanda", "t1", "--p", str(nro_p)])

            # Sin --orden debe fallar sin lanzar nada ni crear carpeta de tanda
            out_root = tdir / "out_banco"
            with (
                mock.patch.object(tanda, "launch_tanda_detached") as m_launch,
                mock.patch.object(tanda, "preparar") as m_prep,
            ):
                with self.assertRaisesRegex(ValueError, "No combines NROs posicionales con --fases; usa --c y --p"):
                    tanda.main(["--tanda", "t1", "--out-root", str(out_root), str(nro_c), str(nro_p)])
                m_launch.assert_not_called()
                m_prep.assert_not_called()
                self.assertFalse((out_root / "t1").exists())


class TestPidLockYSupervivencia(unittest.TestCase):
    def test_pid_lock_bloquea_otra_tanda_viva_y_limpia_muerto(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_root = Path(tmp)
            out_dir = out_root / "tanda1"

            # Proceso hijo vivo que espera para probar bloqueo real por PID
            proc = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(5)"])
            try:
                tanda.acquire_tanda_lock(out_root, "tanda1", out_dir, pid=proc.pid)
                with self.assertRaisesRegex(RuntimeError, "Bloqueo activo"):
                    tanda.acquire_tanda_lock(out_root, "tanda2", out_root / "tanda2", pid=os.getpid())
                tanda.release_tanda_lock(out_root, pid=proc.pid)
            finally:
                proc.terminate()
                proc.wait(timeout=5)

            # PID muerto: debe permitir adquirir el lock
            dead_pid = 999999
            lock_path = tanda._tanda_lock_path(out_root)
            lock_path.write_text(json.dumps({"pid": dead_pid, "tanda": "vieja"}), encoding="utf-8")
            tanda.acquire_tanda_lock(out_root, "nueva", out_root / "nueva", pid=os.getpid())
            data = json.loads(lock_path.read_text(encoding="utf-8"))
            self.assertEqual(data["tanda"], "nueva")
            tanda.release_tanda_lock(out_root, pid=os.getpid())

    def test_detached_process_survives_parent_exit(self) -> None:
        if os.name != "nt":
            self.skipTest("Prueba Win32_Process.Create especifica de Windows")
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            marker = tdir / "done.txt"
            child_script = tdir / "child.py"
            parent_script = tdir / "parent.py"

            child_script.write_text(
                "import sys, time\n"
                "from pathlib import Path\n"
                "time.sleep(1.2)\n"
                "Path(sys.argv[1]).write_text('OK', encoding='utf-8')\n",
                encoding="utf-8",
            )
            parent_script.write_text(
                "import subprocess, sys\n"
                "from pathlib import Path\n"
                f"sys.path.insert(0, {str(BANCO_DIR)!r})\n"
                "import tanda\n"
                f"cmd = subprocess.list2cmdline([sys.executable, {str(child_script)!r}, {str(marker)!r}])\n"
                f"pid = tanda._create_detached_process_cim(cmd, Path({str(tdir)!r}))\n"
                "print(pid)\n",
                encoding="utf-8",
            )

            res = subprocess.run(
                [sys.executable, str(parent_script)],
                text=True,
                capture_output=True,
                check=True,
            )
            child_pid = int(res.stdout.strip().splitlines()[-1])
            # El padre ya termino; el hijo debe seguir vivo en este instante
            self.assertTrue(tanda.is_pid_alive(child_pid))
            self.assertFalse(marker.exists())

            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline and not marker.exists():
                time.sleep(0.1)
            self.assertTrue(marker.is_file())
            self.assertEqual(marker.read_text(encoding="utf-8"), "OK")

    def test_estado_en_curso_y_terminada(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_root = Path(tmp)
            out_dir = out_root / "p500"
            proc = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(5)"])
            try:
                tanda.acquire_tanda_lock(out_root, "p500", out_dir, pid=proc.pid)
                tanda.write_tanda_state(
                    out_dir,
                    tanda_name="p500",
                    pid=proc.pid,
                    status="running",
                    current_pass=2,
                    total_passes=4,
                    current_nro="/switch/cand.nro",
                )
                st_run = tanda.read_tanda_state(out_root, "p500")
                self.assertEqual(st_run["status"], "running")
                self.assertIn("pasada 2 de 4", st_run["text"])
            finally:
                proc.terminate()
                proc.wait(timeout=5)
                tanda.release_tanda_lock(out_root, pid=proc.pid)

            (out_dir / "resultado.txt").write_text("RESUMEN TANDA: OK\n", encoding="utf-8")
            tanda.write_tanda_state(
                out_dir,
                tanda_name="p500",
                pid=proc.pid,
                status="completed",
                current_pass=4,
                total_passes=4,
                returncode=0,
            )
            st_done = tanda.read_tanda_state(out_root, "p500")
            self.assertEqual(st_done["status"], "finished")
            self.assertIn("TERMINADA", st_done["text"])
            self.assertIn("RESUMEN TANDA: OK", st_done["text"])


class TestVentanaAlineadaYPluginRetry(unittest.TestCase):
    def test_aligned_window_and_short_flag_and_verdict(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            meta = {
                "nros": [
                    {"name": "C", "build_id": "bid_c", "is_control": True, "remote": "/switch/c.nro"},
                    {"name": "P", "build_id": "bid_p", "is_control": False, "remote": "/switch/p.nro"},
                ],
                "run_sessions": [
                    {"run_index": 1, "remote": "/switch/c.nro", "sessions": ["run1"]},
                    {"run_index": 2, "remote": "/switch/p.nro", "sessions": ["run1"]},
                ],
            }
            # Ultima muestra <20 en t=20.0 -> ventana alineada [50.0, 100.0]
            _write_fps(
                base / "bid_c" / "run1",
                [
                    {"t_s": 0.0, "frames": 60, "ms_pub": 16.0},
                    {"t_s": 20.0, "frames": 60, "ms_pub": 18.0},
                    {"t_s": 50.0, "frames": 30, "ms_pub": 35.0},
                    {"t_s": 100.0, "frames": 30, "ms_pub": 35.0},
                    {"t_s": 110.0, "frames": 30, "ms_pub": 50.0},
                ],
            )
            # P tiene ultima <20 en t=30.0 -> ventana [60.0, 110.0], pero termina en t=90.0 -> CORTA
            _write_fps(
                base / "bid_p" / "run1",
                [
                    {"t_s": 0.0, "frames": 60, "ms_pub": 15.0},
                    {"t_s": 30.0, "frames": 60, "ms_pub": 19.0},
                    {"t_s": 60.0, "frames": 30, "ms_pub": 30.0},
                    {"t_s": 90.0, "frames": 30, "ms_pub": 30.0},
                ],
            )

            aln_c = tanda.compute_fps_aligned_window(base / "bid_c" / "run1" / "fps.jsonl")
            self.assertEqual(aln_c["anchor_t_s"], 20.0)
            self.assertEqual(aln_c["ms_pub"], 35.0)
            self.assertFalse(aln_c["short"])

            aln_p = tanda.compute_fps_aligned_window(base / "bid_p" / "run1" / "fps.jsonl")
            self.assertEqual(aln_p["anchor_t_s"], 30.0)
            self.assertEqual(aln_p["ms_pub"], 30.0)
            self.assertTrue(aln_p["short"])

            info, txt_path, _ = tanda.summarize_tanda_results(base, meta=meta)
            text = txt_path.read_text(encoding="utf-8")
            self.assertIn("clasica=", text)
            self.assertIn("alineada=", text)
            self.assertIn("[CORTA]", text)
            by_var = {v["variant"]: v for v in info["variants"]}
            self.assertEqual(by_var["C"]["aligned_mean_ms_pub"], 35.0)
            self.assertEqual(by_var["P"]["aligned_mean_ms_pub"], 30.0)

            with mock.patch.object(
                tanda,
                "analyze_group_runs",
                side_effect=lambda _b, g, _m, _h: [
                    tanda.RunMetrics(
                        run_dir=rd,
                        arranca=True,
                        reason="ok",
                        ms_pub=50.0,
                        fps=20.0,
                        frames=100,
                    )
                    for rd in g["run_dirs"]
                ],
            ):
                verdicts, _, _ = tanda.judge_directory(base, meta=meta)
            v_by_name = {v.name: v for v in verdicts}
            self.assertEqual(v_by_name["C"].ms_pub, 35.0)
            self.assertEqual(v_by_name["P"].ms_pub, 30.0)

    def test_run_plugin_recover_retries_550_post_recover(self) -> None:
        status_calls = {"n": 0}

        def _fake_status(host, port, timeout):
            status_calls["n"] += 1
            if status_calls["n"] == 1:
                return "OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0"
            if status_calls["n"] == 2:
                return "OK status app=1 pid=509 tid=0x0400633007d48000 ro=1 rc=0x0"
            if status_calls["n"] == 3:
                raise ftplib.error_perm("550 Cannot open file (STOR /switch/tanda/plugin_cmd.txt)")
            return "OK status app=1 pid=509 tid=0x0400633007d48000 ro=1 rc=0x0"

        with (
            mock.patch.object(tanda, "asegurar_lanzador", return_value=None),
            mock.patch.object(tanda, "_has_writing_run", return_value=None),
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=_fake_status),
            mock.patch.object(tanda.plugin_ctl, "recover_launcher", return_value="OK seq 5"),
            mock.patch.object(tanda.time, "sleep", return_value=None),
        ):
            ok = tanda._run_plugin_recover(
                "192.0.2.10",
                5000,
                5.0,
                poll_interval_s=0.01,
                ro_grace_s=0.01,
                launch_wait_s=0.1,
            )
        self.assertTrue(ok)
        self.assertEqual(status_calls["n"], 4)


if __name__ == "__main__":
    unittest.main()
