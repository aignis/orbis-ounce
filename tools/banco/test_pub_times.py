#!/usr/bin/env python3
"""Tests unitarios para pub-times.bin, percentiles, periodicidad mod 60 y compatibilidad en informe.py."""
from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import informe  # noqa: E402
import tanda  # noqa: E402


def _write_pub_times(run_dir: Path, times_ms: list[float]) -> None:
    vals_us = [int(round(ms * 1000.0)) for ms in times_ms]
    (run_dir / "pub-times.bin").write_bytes(struct.pack(f"<{len(vals_us)}I", *vals_us))


class TestPubTimesInforme(unittest.TestCase):
    def test_percentiles_counts_and_max(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            run_dir = Path(tmp) / "run1"
            run_dir.mkdir()
            # 1000 publicaciones: 950x16ms, 40x35ms, 9x55ms, 1x120ms
            samples = [16.0] * 950 + [35.0] * 40 + [55.0] * 9 + [120.0]
            _write_pub_times(run_dir, samples)

            stats = informe._extract_slow_stats(
                run_dir,
                {"frame_start_exact": 1.0, "frame_end_exact": 1000.0},
            )
            self.assertEqual(stats["pub_times_count"], 1000)
            self.assertEqual(stats["frames_over_33"], 50)
            self.assertEqual(stats["frames_over_50"], 10)
            self.assertEqual(stats["frames_over_100"], 1)
            self.assertEqual(stats["worst_frame_ms"], 120.0)
            # p95 en 1000 elementos (pos=949.05): 16.0 + 0.05*(35.0-16.0) = 16.95
            self.assertAlmostEqual(stats["p95_ms"], 16.95, places=2)
            # p99 en 1000 elementos (pos=989.01): 35.0 + 0.01*(55.0-35.0) = 35.20
            self.assertAlmostEqual(stats["p99_ms"], 35.20, places=2)
            # p99.9 en 1000 elementos (pos=998.001): 55.0 + 0.001*(120.0-55.0) = 55.065 -> 55.06
            self.assertAlmostEqual(stats["p99_9_ms"], 55.06, places=2)
            # 1% low = media de los 10 peores (9x55 + 1x120) / 10 = 61.5
            self.assertAlmostEqual(stats["low1_ms"], 61.5, places=2)
            self.assertAlmostEqual(stats["pub_ms_pub"], 17.215, places=3)

    def test_window_slicing_keeps_total_counts(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            run_dir = Path(tmp) / "run_win"
            run_dir.mkdir()
            # Primeros 20 frames de carga a 80ms; siguientes 100 frames (21..120) a 15ms con 1 pico a 40ms
            samples = [80.0] * 20 + [15.0] * 99 + [40.0]
            _write_pub_times(run_dir, samples)

            stats = informe._extract_slow_stats(
                run_dir,
                {"frame_start_exact": 21.0, "frame_end_exact": 120.0},
            )
            self.assertEqual(stats["pub_times_count"], 100)
            self.assertEqual(stats["frames_over_33"], 1)
            self.assertEqual(stats["total_frames_over_33"], 21)
            self.assertEqual(stats["frames_over_50"], 0)
            self.assertEqual(stats["total_frames_over_50"], 20)
            self.assertEqual(stats["worst_frame_ms"], 40.0)

    def test_periodicity_mod60_pattern(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            run_dir = Path(tmp) / "run_mod60"
            run_dir.mkdir()
            # 600 frames (1-based: 1..600). Picos >33ms exactamente cuando frame % 60 == 17.
            samples = [42.0 if ((idx + 1) % 60 == 17) else 16.6 for idx in range(600)]
            _write_pub_times(run_dir, samples)

            stats_full = informe._extract_slow_stats(
                run_dir,
                {"frame_start_exact": 1.0, "frame_end_exact": 600.0},
            )
            per_full = stats_full["periodicity_mod60"]
            self.assertIsNotNone(per_full)
            self.assertEqual(per_full["dominant_phase"], 17)
            self.assertEqual(per_full["concentration_pct"], 100.0)
            self.assertEqual(per_full["peak_count"], 10)
            self.assertEqual(per_full["dominant_count"], 10)

            # Con ventana desplazada [61..600], la fase global sigue siendo 17
            stats_win = informe._extract_slow_stats(
                run_dir,
                {"frame_start_exact": 61.0, "frame_end_exact": 600.0},
            )
            per_win = stats_win["periodicity_mod60"]
            self.assertIsNotNone(per_win)
            self.assertEqual(per_win["dominant_phase"], 17)
            self.assertEqual(per_win["concentration_pct"], 100.0)
            self.assertEqual(per_win["peak_count"], 9)

    def test_legacy_slow_frames_jsonl_compatibility(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            run_dir = Path(tmp) / "run_legacy"
            run_dir.mkdir()
            lines = [
                json.dumps({"frame": 10, "total_ms": 60.0}),
                json.dumps({"frame": 50, "total_ns": 120_000_000}),
                json.dumps({"frame": 150, "total_ms": 75.0}),
            ]
            (run_dir / "slow-frames.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")

            stats = informe._extract_slow_stats(
                run_dir,
                {"frame_start_exact": 1.0, "frame_end_exact": 100.0},
            )
            self.assertEqual(stats["frames_over_50"], 2)
            self.assertEqual(stats["frames_over_100"], 1)
            self.assertEqual(stats["total_frames_over_50"], 3)
            self.assertEqual(stats["worst_frame_ms"], 120.0)
            self.assertEqual(stats["low1_ms"], 120.0)
            self.assertIsNone(stats["p95_ms"])
            self.assertIsNone(stats["p99_ms"])
            self.assertIsNone(stats["p99_9_ms"])
            self.assertIsNone(stats["frames_over_33"])
            self.assertIsNone(stats["periodicity_mod60"])

    def test_generate_report_with_pub_times(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp) / "tanda_pub"
            ctrl_run = base / "bid_c" / "run1"
            cand_run = base / "bid_p" / "run1"
            ctrl_run.mkdir(parents=True)
            cand_run.mkdir(parents=True)

            _write_pub_times(ctrl_run, [44.0 if ((i + 1) % 60 == 5) else 16.5 for i in range(300)])
            _write_pub_times(cand_run, [16.0] * 300)

            groups = [
                {"name": "ctrl", "build_id": "bid_c", "is_control": True, "run_dirs": [ctrl_run]},
                {"name": "cand", "build_id": "bid_p", "is_control": False, "run_dirs": [cand_run]},
            ]

            def _fake_analyze(_base: Path, group: dict, _meta: dict | None, _forced: bool):
                rdir = group["run_dirs"][0]
                ms = 16.96 if group["is_control"] else 16.0
                return [
                    tanda.RunMetrics(
                        run_dir=rdir,
                        arranca=True,
                        reason="ok",
                        ms_pub=ms,
                        fps=round(1000.0 / ms, 2),
                        frames=300,
                        window={"frame_start_exact": 1.0, "frame_end_exact": 300.0},
                    )
                ]

            with (
                mock.patch.object(informe.tanda, "discover_run_groups", return_value=groups),
                mock.patch.object(informe.tanda, "analyze_group_runs", side_effect=_fake_analyze),
                mock.patch.object(informe.tanda, "_pick_representative_ppms", return_value={}),
            ):
                report, txt_path, json_path = informe.generate_report(base, meta={})

            self.assertTrue(json_path.is_file())
            txt = txt_path.read_text(encoding="utf-8")
            ctrl_e = report["nros"][0]
            cand_e = report["nros"][1]
            self.assertEqual(ctrl_e["frames_over_33"], 5)
            self.assertEqual(ctrl_e["periodicity_mod60"]["dominant_phase"], 5)
            self.assertEqual(cand_e["frames_over_33"], 0)
            self.assertEqual(cand_e["p95_ms"], 16.0)
            self.assertIn("p95=", txt)
            self.assertIn("p99=", txt)
            self.assertIn("p99.9=", txt)
            self.assertIn(">33ms=", txt)
            self.assertIn("mod60=fase 5 (100.0%)", txt)


if __name__ == "__main__":
    unittest.main()
