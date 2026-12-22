#!/usr/bin/env python3
"""Tests unitarios para --eden-pan en tools/banco/tanda.py."""
from __future__ import annotations

import sys
import tempfile
import unittest
from contextlib import nullcontext
from pathlib import Path
from unittest import mock

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import tanda  # noqa: E402


def _make_dummy_nro(path: Path, build_byte: int = 0xAA) -> Path:
    data = bytearray(0x60)
    data[0x40:0x50] = bytes([build_byte]) * 16
    path.write_bytes(bytes(data))
    return path


def _make_fake_sw2():
    fake = mock.MagicMock()
    fake.DEFAULT_HOST = "127.0.0.1"
    fake.DEFAULT_PORT = 5000
    fake.DEFAULT_TIMEOUT = 5.0
    fake.ftp_connect.return_value = nullcontext(mock.MagicMock())
    fake.sha256_file.return_value = "0" * 64
    return fake


class EdenPanFlagTest(unittest.TestCase):
    def test_incompatible_with_walk_runs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x11)
            specs = tanda.inspect_nros([nro], "tanda")
            with self.assertRaises(ValueError):
                tanda.preparar(
                    tanda_name="t-bad",
                    specs=specs,
                    modo="tanda",
                    reps=1,
                    out_dir=tmp_dir / "out",
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    walk_runs=[1],
                    eden_pan=True,
                )

    def test_eden_pan_sets_flag_per_run_and_clears_in_finally(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x22)
            out_dir = tmp_dir / "out"
            fake_sw2 = _make_fake_sw2()
            eden_calls: list[bool] = []

            def fake_set_eden(enabled, *, host, port, timeout):
                eden_calls.append(bool(enabled))

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_set_eden_pan_flag", side_effect=fake_set_eden),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(
                    tanda,
                    "esperar",
                    side_effect=[
                        {"finished": True, "hung_builds": [], "recovered_builds": [], "recoveries": [], "seen_sessions": {}},
                        RuntimeError("boom"),
                    ],
                ),
            ):
                specs = tanda.inspect_nros([nro], "tanda")
                meta = tanda.preparar(
                    tanda_name="t-eden",
                    specs=specs,
                    modo="tanda",
                    reps=2,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    backup_save=False,
                    restore_save=False,
                    eden_pan=True,
                )
                self.assertTrue(meta["eden_pan"])
                self.assertTrue(meta["defer_per_run"])
                with self.assertRaises(RuntimeError):
                    tanda.ejecutar_con_restore(
                        meta=meta,
                        specs=specs,
                        out_dir=out_dir,
                        host="127.0.0.1",
                        port=5000,
                        timeout=5.0,
                        restore_save=False,
                        eden_pan=True,
                    )
            self.assertEqual(eden_calls, [True, True, False])


if __name__ == "__main__":
    unittest.main()
