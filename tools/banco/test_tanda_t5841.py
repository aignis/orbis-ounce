"""Tests T5839/T5841: fallback de _resolve_launcher_ref_path y traceback en tanda.log en main()."""
from __future__ import annotations

import contextlib
import io
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import tanda


class TandaT5841Tests(unittest.TestCase):
    def test_resolve_launcher_ref_path_fallback_to_main_repo(self):
        for remote_path, _expected_size, candidates in tanda.LAUNCHER_NRO_SPECS:
            resolved = tanda._resolve_launcher_ref_path(candidates)
            self.assertTrue(resolved.is_file(), f"No encontrado para {remote_path}: {resolved}")

    def test_main_writes_traceback_to_tanda_log_and_returns_1(self):
        with tempfile.TemporaryDirectory() as td:
            out_root = Path(td)
            tanda_name = "t5841-boom"
            out_dir = out_root / tanda_name
            fake_nro = out_root / "CTRL.nro"
            fake_nro.write_bytes(b"NRO0" + b"\x00" * 64)

            spec = tanda.NroSpec(
                local_path=fake_nro,
                remote_name="CTRL.nro",
                remote_path="/switch/CTRL.nro",
                build_id="da7b0000",
                sha256="0" * 64,
                size=68,
                is_control=True,
            )

            argv = [
                "--tanda", tanda_name,
                "--out-root", str(out_root),
                "--foreground",
                "--no-restore-save",
                "--orden", "C",
                "--c", str(fake_nro),
            ]
            err_buf = io.StringIO()
            with (
                mock.patch.object(tanda, "resolve_orden_specs", return_value=[spec]),
                mock.patch.object(tanda, "acquire_global_tanda_lock"),
                mock.patch.object(tanda, "release_global_tanda_lock"),
                mock.patch.object(tanda, "acquire_tanda_lock"),
                mock.patch.object(tanda, "release_tanda_lock"),
                mock.patch.object(tanda, "write_tanda_state") as m_state,
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "preparar", side_effect=RuntimeError("boom-t5841")),
                contextlib.redirect_stdout(io.StringIO()),
                contextlib.redirect_stderr(err_buf),
            ):
                rc = tanda.main(argv)

            self.assertEqual(rc, 1)
            log_text = (out_dir / "tanda.log").read_text(encoding="utf-8")
            self.assertIn("Traceback (most recent call last):", log_text)
            self.assertIn("RuntimeError: boom-t5841", log_text)
            self.assertEqual(m_state.call_args.kwargs["status"], "failed")
            self.assertEqual(m_state.call_args.kwargs["returncode"], 1)


if __name__ == "__main__":
    unittest.main()
