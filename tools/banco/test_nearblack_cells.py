#!/usr/bin/env python3
"""Tests unitarios para la deteccion de manchas casi negras por celdas 20x20 en PPM P6."""
from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import tanda  # noqa: E402


def _write_ppm_p6(path: Path, width: int, height: int, rgb: bytearray) -> Path:
    assert len(rgb) == width * height * 3
    header = f"P6\n{width} {height}\n255\n".encode("ascii")
    path.write_bytes(header + bytes(rgb))
    return path


def _make_solid_rgb(width: int, height: int, color: tuple[int, int, int]) -> bytearray:
    r, g, b = color
    return bytearray([r, g, b] * (width * height))


def _set_pixel(buf: bytearray, width: int, x: int, y: int, color: tuple[int, int, int]) -> None:
    idx = (y * width + x) * 3
    buf[idx] = color[0]
    buf[idx + 1] = color[1]
    buf[idx + 2] = color[2]


class NearBlackCellsTest(unittest.TestCase):
    def test_black_spot_50pp_triggers_alert(self) -> None:
        w, h = 160, 120
        ctrl_buf = _make_solid_rgb(w, h, (120, 120, 120))
        cand_buf = bytearray(ctrl_buf)

        # Mancha casi negra de +50 pp (200 de 400 px) dentro de la celda (40, 20).
        # Globalmente es solo 200 / 19200 = 1.04% de pixeles (MAE ~ 1.25), por debajo de MAE/diff_pct.
        for y in range(20, 30):
            for x in range(40, 60):
                _set_pixel(cand_buf, w, x, y, (8, 12, 16))

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            ctrl_p = _write_ppm_p6(tmp_dir / "ctrl_40s.ppm", w, h, ctrl_buf)
            cand_p = _write_ppm_p6(tmp_dir / "cand_40s.ppm", w, h, cand_buf)

            mae, diff_pct, dim_err = tanda.compare_ppm_p6(ctrl_p, cand_p)
            self.assertFalse(dim_err)
            self.assertLessEqual(mae, tanda.PPM_MAX_MAE)
            self.assertLessEqual(diff_pct, tanda.PPM_MAX_DIFF_PCT)

            res = tanda.compare_ppm_nearblack_cells(ctrl_p, cand_p)
            self.assertFalse(res["dim_mismatch"])
            self.assertAlmostEqual(res["max_cell_nearblack_delta_pp"], 50.0, places=2)
            self.assertEqual(res["max_cell_coords"], [40, 20])
            self.assertTrue(res["exceeds"])

            img_lbl, img_bad, cap_lbl = tanda._judge_images({40: ctrl_p}, {40: cand_p}, is_control=False)
            self.assertTrue(img_bad)
            self.assertIn("REVISAR_IMAGEN", img_lbl)
            self.assertIn("nearblack_cell=+50.00pp@(40,20)", img_lbl)
            self.assertIn("REVISAR_IMAGEN", cap_lbl)

    def test_identical_and_small_variation_pass_clean(self) -> None:
        w, h = 80, 60
        ctrl_buf = _make_solid_rgb(w, h, (110, 115, 120))
        same_buf = bytearray(ctrl_buf)
        small_buf = bytearray(ctrl_buf)

        # Pequeña variacion: 24 pixeles casi negros en celda (20, 20) = 6.0 pp (< 10 pp y < 30 pp)
        for idx_px in range(24):
            _set_pixel(small_buf, w, 20 + (idx_px % 20), 20 + (idx_px // 20), (16, 10, 0))

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            ctrl_p = _write_ppm_p6(tmp_dir / "ctrl_40s.ppm", w, h, ctrl_buf)
            same_p = _write_ppm_p6(tmp_dir / "same_40s.ppm", w, h, same_buf)
            small_p = _write_ppm_p6(tmp_dir / "small_40s.ppm", w, h, small_buf)

            res_same = tanda.compare_ppm_nearblack_cells(ctrl_p, same_p)
            self.assertEqual(res_same["max_cell_nearblack_delta_pp"], 0.0)
            self.assertFalse(res_same["exceeds"])
            img_lbl, img_bad, cap_lbl = tanda._judge_images({40: ctrl_p}, {40: same_p}, is_control=False)
            self.assertFalse(img_bad)
            self.assertTrue(img_lbl.startswith("IMAGEN_OK"))
            self.assertEqual(cap_lbl, "OK")

            res_small = tanda.compare_ppm_nearblack_cells(ctrl_p, small_p)
            self.assertAlmostEqual(res_small["max_cell_nearblack_delta_pp"], 6.0, places=2)
            self.assertEqual(res_small["max_cell_coords"], [20, 20])
            self.assertFalse(res_small["exceeds"])
            img_lbl2, img_bad2, cap_lbl2 = tanda._judge_images({40: ctrl_p}, {40: small_p}, is_control=False)
            self.assertFalse(img_bad2)
            self.assertTrue(img_lbl2.startswith("IMAGEN_OK"))
            self.assertEqual(cap_lbl2, "OK")

    def test_nearblack_threshold_boundary_and_summary(self) -> None:
        w, h = 40, 40
        ctrl_buf = _make_solid_rgb(w, h, (100, 100, 100))
        cand_ok = bytearray(ctrl_buf)
        cand_bad = bytearray(ctrl_buf)

        # (17, 0, 0) tiene max(R,G,B) == 17 > 16 => NO es casi negro
        for y in range(20):
            for x in range(20):
                _set_pixel(cand_ok, w, x, y, (17, 0, 0))

        # (16, 16, 16) en celda (20, 20) => +100 pp
        for y in range(20, 40):
            for x in range(20, 40):
                _set_pixel(cand_bad, w, x, y, (16, 16, 16))

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            c20 = _write_ppm_p6(tmp_dir / "c20.ppm", w, h, ctrl_buf)
            c40 = _write_ppm_p6(tmp_dir / "c40.ppm", w, h, ctrl_buf)
            b20 = _write_ppm_p6(tmp_dir / "b20.ppm", w, h, cand_ok)
            b40 = _write_ppm_p6(tmp_dir / "b40.ppm", w, h, cand_bad)

            res_ok = tanda.compare_ppm_nearblack_cells(c20, b20)
            self.assertEqual(res_ok["max_cell_nearblack_delta_pp"], 0.0)
            self.assertFalse(res_ok["exceeds"])

            summary = tanda.summarize_nearblack_cells({20: c20, 40: c40}, {20: b20, 40: b40})
            assert summary is not None
            self.assertEqual(summary["max_cell_nearblack_delta_pp"], 100.0)
            self.assertEqual(summary["max_cell_nearblack_coords"], [20, 20])
            self.assertEqual(summary["max_cell_nearblack_slot"], 40)
            self.assertTrue(summary["exceeds"])


if __name__ == "__main__":
    unittest.main()
