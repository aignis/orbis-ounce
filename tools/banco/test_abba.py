from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import informe
import tanda


def _make_spec(name: str, base_commit: str, draw_pipe: bool = True) -> tanda.NroSpec:
    return tanda.NroSpec(
        local_path=Path(f"/tmp/{name}"),
        remote_name=name,
        remote_path=f"/switch/{name}",
        build_id=f"bid-{name}",
        sha256=f"sha-{name}",
        size=1024,
        is_control=(name == "ctrl_a.nro"),
        batch_meta={
            "draw_pipe": draw_pipe,
            "fixed_cores": True,
            "shader_cache_key": "k1",
            "base_commit": base_commit,
        },
    )


class TestCompararControlesTanda(unittest.TestCase):
    def test_validate_batch_compatibility_relaxes_only_base_commit(self) -> None:
        a = _make_spec("ctrl_a.nro", "commit_a")
        b = _make_spec("ctrl_b.nro", "commit_b")
        res_default = tanda.validate_batch_compatibility([a, b], comparar_controles=False)
        self.assertIsNotNone(res_default)

        res = tanda.validate_batch_compatibility([a, b], comparar_controles=True)
        self.assertIsNotNone(res)
        self.assertIn("bid-ctrl_a.nro", res)
        self.assertIn("bid-ctrl_b.nro", res)

        b_bad_pipe = _make_spec("ctrl_b.nro", "commit_b", draw_pipe=False)
        with self.assertRaises(ValueError):
            tanda.validate_batch_compatibility([a, b_bad_pipe], comparar_controles=True)

    def test_build_lista_lines_abba_order(self) -> None:
        a = _make_spec("ctrl_a.nro", "commit_a")
        b = _make_spec("ctrl_b.nro", "commit_b")
        lines = tanda.build_lista_lines([a, b], modo="tanda", reps=2, comparar_controles=True)
        self.assertEqual(
            lines,
            ["/switch/ctrl_a.nro", "/switch/ctrl_b.nro", "/switch/ctrl_b.nro", "/switch/ctrl_a.nro"],
        )
        with self.assertRaises(ValueError):
            tanda.build_lista_lines([a], modo="tanda", reps=2, comparar_controles=True)


class TestInformeAbbaYMetricas(unittest.TestCase):
    def _write_run(
        self,
        run_dir: Path,
        *,
        ms_pub: float,
        frames: int,
        draws: int | None = None,
        slow_frames_ms: list[float] | None = None,
    ) -> None:
        run_dir.mkdir(parents=True, exist_ok=True)
        fps = round(1000.0 / ms_pub, 3)
        (run_dir / "fps.jsonl").write_text(
            "\n".join([
                json.dumps({"ms_per_pub": ms_pub, "fps": fps, "frames": 0, "t_s": 0.0}),
                json.dumps({"ms_per_pub": ms_pub, "fps": fps, "frames": frames, "t_s": 100.0}),
            ]) + "\n",
            encoding="utf-8",
        )
        if draws is not None:
            span_frames = frames or 100
            (run_dir / "t8-telemetry.log").write_text(
                "SAMPLER seq=1 PROFILE valid=1 frames=1 cp_valid=1 cpu_snapshot_coherent=1 final=0 cpu_cp_ms=0\n"
                f"DRAW_STATS frames={span_frames} draws={draws}\n"
                f"SAMPLER seq=2 PROFILE valid=1 frames={span_frames + 1} cp_valid=1 cpu_snapshot_coherent=1 final=0 cpu_cp_ms=2000\n",
                encoding="utf-8",
            )
        if slow_frames_ms is not None:
            lines = [
                json.dumps({"frame": i + 1, "t_s": 10.0 + i, "total_ms": val})
                for i, val in enumerate(slow_frames_ms)
            ]
            (run_dir / "slow-frames.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")

    def test_extract_draw_stats_and_slow_low1(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            run_dir = Path(tmp) / "r1"
            self._write_run(
                run_dir,
                ms_pub=20.0,
                frames=100,
                draws=50000,
                slow_frames_ms=[30.0, 40.0, 50.0, 60.0],
            )
            ds = informe._extract_draw_stats(run_dir, {"frame_start_exact": 1, "frame_end_exact": 101})
            self.assertEqual(ds["draws"], 50000)
            self.assertEqual(ds["draws_per_pub"], 500.0)
            self.assertEqual(ds["us_per_draw"], 40.0)

            slow = informe._extract_slow_stats(run_dir, {"frame_start_exact": 1, "frame_end_exact": 100})
            self.assertIsNotNone(slow["low1_ms"])

    def test_generate_report_abba_pairs_mean_and_spread(self) -> None:
        from unittest import mock

        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp) / "tanda_abba"
            r_a1 = base / "ctrl_a" / "run1"
            r_a2 = base / "ctrl_a" / "run2"
            r_b1 = base / "ctrl_b" / "run1"
            r_b2 = base / "ctrl_b" / "run2"
            self._write_run(r_a1, ms_pub=100.0, frames=100, draws=10000, slow_frames_ms=[120.0, 140.0])
            self._write_run(r_a2, ms_pub=102.0, frames=100, draws=10000, slow_frames_ms=[122.0, 142.0])
            self._write_run(r_b1, ms_pub=95.0, frames=100, draws=10000, slow_frames_ms=[110.0, 130.0])
            self._write_run(r_b2, ms_pub=99.0, frames=100, draws=10000, slow_frames_ms=[112.0, 132.0])

            groups = [
                {"name": "ctrl_a", "build_id": "bid-a", "is_control": True, "run_dirs": [r_a1, r_a2]},
                {"name": "ctrl_b", "build_id": "bid-b", "is_control": False, "run_dirs": [r_b1, r_b2]},
            ]
            metrics_map = {
                r_a1: tanda.RunMetrics(run_dir=r_a1, arranca=True, reason="ok", ms_pub=100.0, fps=10.0, frames=100, window={"frame_start_exact": 1, "frame_end_exact": 101}),
                r_a2: tanda.RunMetrics(run_dir=r_a2, arranca=True, reason="ok", ms_pub=102.0, fps=9.8, frames=100, window={"frame_start_exact": 1, "frame_end_exact": 101}),
                r_b1: tanda.RunMetrics(run_dir=r_b1, arranca=True, reason="ok", ms_pub=95.0, fps=10.53, frames=100, window={"frame_start_exact": 1, "frame_end_exact": 101}),
                r_b2: tanda.RunMetrics(run_dir=r_b2, arranca=True, reason="ok", ms_pub=99.0, fps=10.1, frames=100, window={"frame_start_exact": 1, "frame_end_exact": 101}),
            }

            def _fake_analyze_group(_base: Path, g: dict, _meta: dict | None, _forced: bool) -> list[tanda.RunMetrics]:
                return [metrics_map[rd] for rd in g["run_dirs"]]

            with (
                mock.patch.object(informe.tanda, "discover_run_groups", return_value=groups),
                mock.patch.object(informe.tanda, "analyze_group_runs", side_effect=_fake_analyze_group),
                mock.patch.object(informe.tanda, "_pick_representative_ppms", return_value={}),
            ):
                report, txt_path, _ = informe.generate_report(
                    base,
                    control_hint="ctrl_a",
                    comparar_controles=True,
                )
            abba = report.get("abba")
            self.assertIsNotNone(abba)
            self.assertTrue(abba["disponible"])
            self.assertEqual(abba["b1_a1_ms"], -5.0)
            self.assertEqual(abba["b2_a2_ms"], -3.0)
            self.assertEqual(abba["mean_ms"], -4.0)
            self.assertEqual(abba["spread_ms"], 2.0)

            txt = txt_path.read_text(encoding="utf-8")
            self.assertIn("== ABBA (comparar controles) ==", txt)
            self.assertIn("draws/pub=100.00", txt)
            self.assertIn("1%low=", txt)


if __name__ == "__main__":
    unittest.main()
