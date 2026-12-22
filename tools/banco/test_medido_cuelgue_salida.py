"""Regression del control medido con recover al salir en p147b."""

import tempfile
import unittest
from pathlib import Path

import informe
import tanda


def write_run(run_dir: Path, ms_pub: int, done: bool = True) -> None:
    run_dir.mkdir(parents=True)
    (run_dir / "scene-mark.json").write_text(
        '{"marker":{"timestamp_ns":10000000000},"duration_ms":60000}\n', encoding="utf-8",
    )
    (run_dir / "t8-telemetry.log").write_text(
        f"PROFILE valid=1 tick=10000 frames=0 F_ns=0\n"
        f"PROFILE valid=1 tick=70000 frames=600 F_ns={600 * ms_pub * 1000000}\n",
        encoding="utf-8",
    )
    if done:
        (run_dir / "off-autobench.jsonl").write_text(
            '{"event":"DONE","elapsed_ms":60000}\n', encoding="utf-8",
        )
    for idx, second in enumerate(tanda.PPM_CAPTURE_SECONDS):
        (run_dir / f"cap_{second}s.ppm").write_bytes(
            b"P6\n1 1\n255\n" + bytes([(20 + idx * 40) % 256, 40, 60])
        )


class TestMedidoCuelgueSalida(unittest.TestCase):
    def test_control_recuperado_conserva_base_comparable(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            write_run(base / "ctrl" / "inicio", 100)
            write_run(base / "ctrl" / "fin", 104)
            write_run(base / "cand" / "run", 102)
            write_run(base / "incompleto" / "run", 90, done=False)
            (base / "ctrl" / "inicio" / "terminal.log").write_text(
                "TERMINAL event=heartbeat_stop\n", encoding="utf-8",
            )
            meta = {
                "nros": [
                    {"name": build, "build_id": build, "is_control": build == "ctrl"}
                    for build in ("ctrl", "cand", "incompleto")
                ],
                "hung_builds": ["ctrl", "incompleto"],
                "run_sessions": [{"run_index": 1, "sessions": []}],
                "recoveries": [{
                    "build_id": "ctrl", "method": "plugin_recover", "recovered": True, "run_index": 1,
                }],
            }

            verdicts, _, _ = tanda.judge_directory(base, meta=meta)
            control, candidate, incomplete = verdicts
            self.assertEqual((control.estado, control.ms_pub), ("MEDIDO_CUELGUE_SALIDA", 102.0))
            self.assertEqual((candidate.estado, candidate.delta_ms, candidate.imagen, candidate.capturas),
                             ("IGUAL", 0.0, "IMAGEN_OK", "OK"))
            self.assertEqual((incomplete.estado, incomplete.ms_pub), ("CUELGUE", None))

            report, report_path, _ = informe.generate_report(base, meta=meta)
            self.assertFalse(report["control"]["hung"])
            self.assertGreater(report["control"]["noise_band_ms"], tanda.MIN_MS_PUB_NOISE_FLOOR)
            control, candidate, incomplete = report["nros"]
            self.assertEqual(control["estado"], "MEDIDO_CUELGUE_SALIDA")
            self.assertEqual((candidate["estado"], candidate["delta_ms"], candidate["imagen"], candidate["capturas"]),
                             ("IGUAL", 0.0, "IMAGEN_OK", "OK"))
            self.assertEqual((incomplete["estado"], incomplete["ms_pub"]), ("CUELGUE", None))
            self.assertIn("MEDIDO_CUELGUE_SALIDA", report_path.read_text(encoding="utf-8"))

    def test_candidata_recuperada_usa_sesion_y_exige_capturas(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            write_run(base / "ctrl" / "run", 104)
            write_run(base / "cand" / "normal", 100)
            recovered = base / "cand" / "recover"
            write_run(recovered, 102)
            meta = {
                "nros": [
                    {"name": "ctrl", "build_id": "ctrl", "is_control": True},
                    {"name": "cand", "build_id": "cand"},
                ],
                "run_sessions": [{"run_index": 3, "sessions": ["recover"]}],
                "recoveries": [{"build_id": "cand", "recovered": True, "run_index": 3}],
            }

            report, _, _ = informe.generate_report(base, meta=meta)
            candidate = report["nros"][1]
            self.assertEqual((candidate["estado"], candidate["ms_pub"], candidate["imagen"]),
                             ("MEDIDO_CUELGUE_SALIDA", 101.0, "IMAGEN_OK"))
            self.assertEqual([r["run_id"] for r in candidate["runs"]
                              if r["reason"] == "MEDIDO_CUELGUE_SALIDA"], ["recover"])

            for capture in recovered.glob("*.ppm"):
                capture.unlink()
            report, _, _ = informe.generate_report(base, meta=meta)
            self.assertEqual(report["nros"][1]["estado"], "CUELGUE")
