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

import tanda


def _make_fake_nro(path: Path, build_id: str) -> Path:
    data = bytearray(0x80)
    data[0:4] = b"NRO0"
    data[0x40:0x60] = bytes.fromhex(build_id.ljust(64, "0")[:64])
    path.write_bytes(bytes(data))
    return path


def _make_ppm(path: Path, rgb: tuple[int, int, int] = (40, 120, 80), w: int = 32, h: int = 32) -> None:
    header = f"P6\n{w} {h}\n255\n".encode("ascii")
    body = bytes(rgb) * (w * h)
    path.write_bytes(header + body)


def _populate_run_dir(run_dir: Path, ms_pub: float, rgb: tuple[int, int, int] = (40, 120, 80)) -> None:
    run_dir.mkdir(parents=True, exist_ok=True)
    recs = [
        {"t_s": 5.0, "frames": 30, "ms_pub": 15.0},
        {"t_s": 15.0, "frames": 30, "ms_pub": 15.0},
        {"t_s": 45.0, "frames": 60, "ms_pub": ms_pub},
        {"t_s": 70.0, "frames": 60, "ms_pub": ms_pub},
        {"t_s": 95.0, "frames": 60, "ms_pub": ms_pub},
        {"t_s": 110.0, "frames": 60, "ms_pub": ms_pub},
    ]
    (run_dir / "fps.jsonl").write_text("\n".join(json.dumps(r) for r in recs) + "\n", encoding="utf-8")
    telem_lines = [
        "[ORBIS_OK] tick=1000 frames=10",
        "PROFILE tick=15000 frames=100 r_ns=15000000000",
        f"PROFILE tick=95000 frames=1100 r_ns={15000000000 + int(1000 * ms_pub * 1_000_000)}",
    ]
    (run_dir / "t8-telemetry.log").write_text("\n".join(telem_lines) + "\n", encoding="utf-8")
    (run_dir / "run_end.txt").write_text("end=ok\n", encoding="utf-8")
    for idx, sec in enumerate(tanda.PPM_CAPTURE_SECONDS):
        per_sec_rgb = (min(255, rgb[0] + idx), rgb[1], rgb[2])
        _make_ppm(run_dir / f"cap_{sec}s.ppm", rgb=per_sec_rgb)


def _write_pub_times_over50(run_dir: Path, over50_count: int) -> None:
    vals_ms = [16.0] * 500 + [60.0] * over50_count + [16.0] * max(0, 600 - over50_count)
    vals_us = [int(round(ms * 1000.0)) for ms in vals_ms]
    (run_dir / "pub-times.bin").write_bytes(struct.pack(f"<{len(vals_us)}I", *vals_us))


class TestTandaFases(unittest.TestCase):
    def test_classify_phase_delta(self) -> None:
        self.assertEqual(tanda.classify_phase_delta(None), "SIN_METRICAS")
        self.assertEqual(tanda.classify_phase_delta(0.31), "EMPEORA")
        self.assertEqual(tanda.classify_phase_delta(0.3), "NEUTRO")
        self.assertEqual(tanda.classify_phase_delta(0.0), "NEUTRO")
        self.assertEqual(tanda.classify_phase_delta(-0.29), "NEUTRO")
        self.assertEqual(tanda.classify_phase_delta(-0.3), "DUDOSO_R2")
        self.assertEqual(tanda.classify_phase_delta(-0.9), "DUDOSO_R2")
        self.assertEqual(tanda.classify_phase_delta(-1.5), "DUDOSO_R2")
        self.assertEqual(tanda.classify_phase_delta(-1.51), "MEJORA_CLARA")

    def _run_fases_mocked(
        self,
        tmp_path: Path,
        scenario: dict,
        criterio: str | None = None,
    ) -> tuple[dict, int, list[tuple[bool, list[str]]]]:
        nro_c = _make_fake_nro(tmp_path / "ctrl.nro", "aa" * 16)
        nro_p = _make_fake_nro(tmp_path / "cand.nro", "bb" * 16)
        out_root = tmp_path / "out_banco"
        calls: list[tuple[bool, list[str]]] = []
        round_counter = {"n": 0}

        def fake_preparar(**kwargs):
            return {
                "tanda": kwargs["tanda_name"],
                "modo": "tanda",
                "reps": 1,
                "defer_per_run": True,
                "eden_pan": kwargs["eden_pan"],
                "orden": list(kwargs["orden"]),
                "lista": [s.remote_path for s in kwargs["specs"]],
                "pre_sessions": {},
                "nros": [
                    {
                        "name": s.remote_name,
                        "remote": s.remote_path,
                        "build_id": s.build_id,
                        "sha256": s.sha256,
                        "size": s.size,
                        "is_control": s.is_control,
                    }
                    for s in kwargs["specs"]
                ],
                "savedata_backup": {"status": "skipped"},
            }

        def fake_exec(**kwargs):
            meta = kwargs["meta"]
            out_dir = kwargs["out_dir"]
            eden_pan = bool(kwargs["eden_pan"])
            orden = list(meta["orden"])
            calls.append((eden_pan, orden))
            round_counter["n"] += 1
            rnum = round_counter["n"]
            scene_key = "eden" if eden_pan else "normandy"
            by_remote = {s.remote_path: s for s in kwargs["specs"]}
            run_sessions = []
            for idx_line, line in enumerate(meta["lista"], 1):
                sp = by_remote[line]
                sid = f"run_{scene_key}_{rnum}_{idx_line}"
                cfg = scenario[(scene_key, "C" if sp.is_control else "P")]
                if cfg.get("hang"):
                    return {
                        "finished": False,
                        "hung_builds": [sp.build_id],
                        "recovered_builds": [],
                        "recoveries": [],
                        "run_sessions": run_sessions,
                    }
                _populate_run_dir(out_dir / sp.build_id / sid, cfg["ms"], rgb=cfg.get("rgb", (40, 120, 80)))
                if "pub_over50" in cfg:
                    _write_pub_times_over50(out_dir / sp.build_id / sid, cfg["pub_over50"])
                if "ppm_fn" in cfg:
                    cfg["ppm_fn"](out_dir / sp.build_id / sid)
                run_sessions.append({"run_index": idx_line, "remote": line, "sessions": [sid]})
            meta["run_sessions"] = run_sessions
            return {
                "finished": True,
                "hung_builds": [],
                "recovered_builds": [],
                "recoveries": [],
                "run_sessions": run_sessions,
            }

        with (
            mock.patch.object(tanda, "acquire_global_tanda_lock"),
            mock.patch.object(tanda, "acquire_tanda_lock"),
            mock.patch.object(tanda, "release_tanda_lock"),
            mock.patch.object(tanda, "release_global_tanda_lock"),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "preparar", side_effect=fake_preparar),
            mock.patch.object(tanda, "ejecutar_con_restore", side_effect=fake_exec),
            mock.patch.object(tanda, "recoger", return_value=[]),
        ):
            cli_args = [
                "--tanda", "t_fases",
                "--c", str(nro_c),
                "--p", str(nro_p),
                "--out-root", str(out_root),
                "--foreground",
            ]
            if criterio is not None:
                cli_args.extend(["--criterio", criterio])
            rc = tanda.main(cli_args)
        summary = json.loads((out_root / "t_fases" / "fases-resumen.json").read_text(encoding="utf-8"))
        return summary, rc, calls

    def test_normandy_worse_gt_03_stops_before_eden(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            summary, rc, calls = self._run_fases_mocked(
                Path(tmp),
                {
                    ("normandy", "C"): {"ms": 30.0},
                    ("normandy", "P"): {"ms": 30.5},
                },
            )
            self.assertEqual(rc, 1)
            self.assertEqual(summary["veredicto_global"], "NO_SE_QUEDA")
            self.assertEqual(calls, [(False, ["C", "P"])])
            self.assertNotIn("eden", summary["scenes"])

    def test_normandy_image_fail_stops_immediately(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            summary, rc, calls = self._run_fases_mocked(
                Path(tmp),
                {
                    ("normandy", "C"): {"ms": 30.0, "rgb": (40, 120, 80)},
                    ("normandy", "P"): {"ms": 27.0, "rgb": (250, 10, 240)},
                },
            )
            self.assertEqual(rc, 1)
            self.assertEqual(summary["veredicto_global"], "IMAGEN_FAIL")
            self.assertEqual(calls, [(False, ["C", "P"])])

    def test_clear_improvement_both_scenes_no_round2(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            summary, rc, calls = self._run_fases_mocked(
                Path(tmp),
                {
                    ("normandy", "C"): {"ms": 30.0},
                    ("normandy", "P"): {"ms": 28.0},
                    ("eden", "C"): {"ms": 35.0},
                    ("eden", "P"): {"ms": 33.0},
                },
            )
            self.assertEqual(rc, 0)
            self.assertEqual(summary["veredicto_global"], "MEJORA_CLARA")
            self.assertEqual(calls, [(False, ["C", "P"]), (True, ["C", "P"])])

    def test_mid_improvement_triggers_round2_only_where_needed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            summary, rc, calls = self._run_fases_mocked(
                Path(tmp),
                {
                    ("normandy", "C"): {"ms": 30.0},
                    ("normandy", "P"): {"ms": 29.2},  # -0.8 -> DUDOSO_R2
                    ("eden", "C"): {"ms": 35.0},
                    ("eden", "P"): {"ms": 33.0},      # -2.0 -> MEJORA_CLARA
                },
            )
            self.assertEqual(rc, 0)
            self.assertEqual(calls, [(False, ["C", "P"]), (True, ["C", "P"]), (False, ["P", "C"])])
            self.assertEqual(summary["scenes"]["normandy"]["rondas"], 2)
            self.assertEqual(summary["scenes"]["eden"]["rondas"], 1)

    def test_revisar_imagen_does_not_stop_and_marks_summary(self) -> None:
        w, h = 80, 60

        def _write_nearblack_cell(run_dir: Path) -> None:
            header = f"P6\n{w} {h}\n255\n".encode("ascii")
            for idx_s, sec in enumerate(tanda.PPM_CAPTURE_SECONDS):
                buf = bytearray(bytes((30 + idx_s, 35, 40)) * (w * h))
                # Celda (40, 20) 20x20: 160/400 pixeles cerca de negro -> +40pp (>30pp), MAE <= 3.0
                for y in range(20, 28):
                    for x in range(40, 60):
                        idx = (y * w + x) * 3
                        buf[idx:idx + 3] = b"\x04\x04\x04"
                (run_dir / f"cap_{sec}s.ppm").write_bytes(header + bytes(buf))

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            summary, rc, calls = self._run_fases_mocked(
                tmp_path,
                {
                    ("normandy", "C"): {"ms": 30.0, "rgb": (30, 35, 40), "ppm_fn": lambda d: [
                        _make_ppm(d / f"cap_{s}s.ppm", rgb=(30 + idx_s, 35, 40), w=w, h=h)
                        for idx_s, s in enumerate(tanda.PPM_CAPTURE_SECONDS)
                    ]},
                    ("normandy", "P"): {"ms": 28.0, "rgb": (30, 35, 40), "ppm_fn": _write_nearblack_cell},
                    ("eden", "C"): {"ms": 35.0},
                    ("eden", "P"): {"ms": 33.0},
                },
            )
            self.assertEqual(rc, 0)
            self.assertEqual(summary["veredicto_global"], "MEJORA_CLARA")
            self.assertEqual(calls, [(False, ["C", "P"]), (True, ["C", "P"])])
            self.assertTrue(summary["revisar_capturas"])
            self.assertTrue(summary["revisar_fable"])
            self.assertEqual(summary["revisar_escenas"], ["normandy"])
            self.assertTrue(summary["scenes"]["normandy"]["revisar_capturas"])
            self.assertFalse(summary["scenes"]["eden"]["revisar_capturas"])
            txt = (tmp_path / "out_banco" / "t_fases" / "fases-resumen.txt").read_text(encoding="utf-8")
            self.assertIn("revisar capturas", txt)
            self.assertIn("Fable", txt)

    def test_distinta_del_control_does_not_stop_and_marks_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            summary, rc, calls = self._run_fases_mocked(
                tmp_path,
                {
                    ("normandy", "C"): {"ms": 30.0, "rgb": (40, 120, 80)},
                    ("normandy", "P"): {"ms": 28.0, "rgb": (60, 140, 100)},
                    ("eden", "C"): {"ms": 35.0},
                    ("eden", "P"): {"ms": 33.0},
                },
            )
            self.assertEqual(rc, 0)
            self.assertEqual(summary["veredicto_global"], "MEJORA_CLARA")
            self.assertEqual(calls, [(False, ["C", "P"]), (True, ["C", "P"])])
            self.assertTrue(summary["revisar_capturas"])
            self.assertTrue(summary["revisar_fable"])
            self.assertEqual(summary["revisar_escenas"], ["normandy"])
            self.assertTrue(summary["scenes"]["normandy"]["revisar_capturas"])
            self.assertFalse(summary["scenes"]["eden"]["revisar_capturas"])
            txt = (tmp_path / "out_banco" / "t_fases" / "fases-resumen.txt").read_text(encoding="utf-8")
            self.assertIn("revisar capturas", txt)
            self.assertIn("Fable", txt)

    def test_black_frozen_and_sin_capturas_stop_immediately(self) -> None:
        scenarios = [
            {
                ("normandy", "C"): {"ms": 30.0, "rgb": (40, 120, 80)},
                ("normandy", "P"): {"ms": 27.0, "rgb": (0, 0, 0)},
            },
            {
                ("normandy", "C"): {"ms": 30.0, "rgb": (40, 120, 80)},
                ("normandy", "P"): {"ms": 27.0, "ppm_fn": lambda d: [
                    _make_ppm(d / f"cap_{s}s.ppm", rgb=(40, 120, 80))
                    for s in tanda.PPM_CAPTURE_SECONDS
                ]},
            },
            {
                ("normandy", "C"): {"ms": 30.0, "rgb": (40, 120, 80)},
                ("normandy", "P"): {"ms": 27.0, "ppm_fn": lambda d: [
                    p.unlink() for p in d.glob("cap_*s.ppm")
                ]},
            },
        ]
        for sc in scenarios:
            with tempfile.TemporaryDirectory() as tmp:
                summary, rc, calls = self._run_fases_mocked(Path(tmp), sc)
                self.assertEqual(rc, 1)
                self.assertEqual(summary["veredicto_global"], "IMAGEN_FAIL")
                self.assertEqual(calls, [(False, ["C", "P"])])

    def test_check_p_smoke_stops_on_sin_capturas_all_marks_and_allows_partial_or_revisar(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            p_dir = Path(tmp) / "p_run"
            _populate_run_dir(p_dir, 28.0)
            for p in p_dir.glob("cap_*s.ppm"):
                p.unlink()
            smoke_ok, smoke_reason, img_lbl = tanda._check_p_smoke_and_image(p_dir, None)
            self.assertFalse(smoke_ok)
            self.assertEqual(smoke_reason, "HUMO_P_IMAGEN_FAIL (SIN_CAPTURAS)")
            self.assertEqual(img_lbl, "SIN_CAPTURAS")

            _make_ppm(p_dir / "cap_20s.ppm", rgb=(40, 120, 80))
            smoke_ok_partial, smoke_reason_partial, img_lbl_partial = tanda._check_p_smoke_and_image(p_dir, None)
            self.assertTrue(smoke_ok_partial)
            self.assertEqual(smoke_reason_partial, "OK")
            self.assertEqual(img_lbl_partial, "SIN_CAPTURAS")

            with mock.patch.object(tanda, "_judge_images", return_value=("REVISAR_IMAGEN", False, "REVISAR_IMAGEN")):
                smoke_ok2, smoke_reason2, img_lbl2 = tanda._check_p_smoke_and_image(p_dir, None)
                self.assertTrue(smoke_ok2)
                self.assertEqual(smoke_reason2, "REVISAR_CAPTURAS")
                self.assertEqual(img_lbl2, "REVISAR_IMAGEN")

    def test_criterio_fluidez_does_not_stop_when_over50_drops(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            summary, rc, calls = self._run_fases_mocked(
                tmp_path,
                {
                    ("normandy", "C"): {"ms": 30.0, "pub_over50": 20},
                    ("normandy", "P"): {"ms": 30.8, "pub_over50": 8},
                    ("eden", "C"): {"ms": 35.0, "pub_over50": 30},
                    ("eden", "P"): {"ms": 35.6, "pub_over50": 12},
                },
                criterio="fluidez",
            )
            self.assertEqual(rc, 0)
            self.assertEqual(summary["criterio"], "fluidez")
            self.assertEqual(summary["veredicto_global"], "MEJORA_FLUIDEZ")
            self.assertEqual(calls, [(False, ["C", "P"]), (True, ["C", "P"])])
            self.assertEqual(summary["scenes"]["normandy"]["status"], "MEJORA_FLUIDEZ")
            self.assertEqual(summary["scenes"]["normandy"]["delta_over50_r1"], -12)
            self.assertEqual(summary["scenes"]["eden"]["status"], "MEJORA_FLUIDEZ")
            self.assertEqual(summary["scenes"]["eden"]["delta_over50_r1"], -18)
            txt = (tmp_path / "out_banco" / "t_fases" / "fases-resumen.txt").read_text(encoding="utf-8")
            self.assertIn("criterio=fluidez", txt)
            self.assertIn("MEJORA_FLUIDEZ", txt)

    def test_criterio_fluidez_stops_when_over50_does_not_drop(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            summary, rc, calls = self._run_fases_mocked(
                tmp_path,
                {
                    ("normandy", "C"): {"ms": 30.0, "pub_over50": 10},
                    ("normandy", "P"): {"ms": 30.8, "pub_over50": 10},
                },
                criterio="fluidez",
            )
            self.assertEqual(rc, 1)
            self.assertEqual(summary["criterio"], "fluidez")
            self.assertEqual(summary["veredicto_global"], "NO_SE_QUEDA")
            self.assertEqual(calls, [(False, ["C", "P"])])
            self.assertNotIn("eden", summary["scenes"])
            txt = (tmp_path / "out_banco" / "t_fases" / "fases-resumen.txt").read_text(encoding="utf-8")
            self.assertIn("criterio=fluidez", txt)


if __name__ == "__main__":
    unittest.main()
