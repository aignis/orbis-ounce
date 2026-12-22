#!/usr/bin/env python3
"""Tests unitarios para --savedata-dir (segundo escenario, ej. Eden Prime) en tools/banco/tanda.py."""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from contextlib import nullcontext
from pathlib import Path
from unittest import mock

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import informe  # noqa: E402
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


class SavedataDirTest(unittest.TestCase):
    def test_without_savedata_dir_behavior_intact(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x11)
            out_dir = tmp_dir / "out"
            backup_dir = out_dir / "savedata-backup"
            backup_dir.mkdir(parents=True)
            (backup_dir / "Save_Normandy.pcsav").write_bytes(b"normandy")

            fake_sw2 = _make_fake_sw2()
            restore_calls: list[Path] = []

            def fake_backup(out_d, host, port, timeout, remote_root=tanda.REMOTE_SAVEDATA_ROOT, backup_dir=None):
                target = backup_dir or (out_d / "savedata-backup")
                return {
                    "status": "ok",
                    "remote": remote_root,
                    "backup_dir": str(target),
                    "file_count": 1,
                    "total_bytes": 8,
                }

            def fake_restore(bdir, host, port, timeout, remote_root=tanda.REMOTE_SAVEDATA_ROOT):
                restore_calls.append(Path(bdir))
                return {"status": "ok", "remote": remote_root, "backup_dir": str(bdir), "file_count": 1, "total_bytes": 8}

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "backup_savedata", side_effect=fake_backup),
                mock.patch.object(tanda, "restore_savedata", side_effect=fake_restore),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(
                    tanda,
                    "esperar",
                    return_value={"finished": True, "hung_builds": [], "recovered_builds": [], "recoveries": [], "seen_sessions": {}},
                ),
            ):
                specs = tanda.inspect_nros([nro], "tanda")
                meta = tanda.preparar(
                    tanda_name="t-default",
                    specs=specs,
                    modo="tanda",
                    reps=2,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    restore_save=True,
                )
                self.assertIsNone(meta["savedata_dir"])
                self.assertTrue(meta["defer_per_run"])

                res = tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=specs,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    restore_save=True,
                )
                self.assertTrue(res["finished"])

            # Solo 2 restauraciones (una por run, desde el backup inicial), sin restauracion extra en finally.
            self.assertEqual(restore_calls, [backup_dir, backup_dir])
            meta_disk = json.loads((out_dir / "tanda-meta.json").read_text(encoding="utf-8"))
            self.assertIsNone(meta_disk["savedata_dir"])

    def test_with_savedata_dir_restores_per_run_and_restores_original_on_success(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x22)
            out_dir = tmp_dir / "out"
            orig_backup_dir = out_dir / "savedata-backup"
            orig_backup_dir.mkdir(parents=True)
            (orig_backup_dir / "Save_Normandy.pcsav").write_bytes(b"normandy")

            eden_dir = tmp_dir / "savedata-eden-prime"
            eden_dir.mkdir()
            (eden_dir / "Save_Eden.pcsav").write_bytes(b"eden-prime")

            fake_sw2 = _make_fake_sw2()
            restore_calls: list[Path] = []

            def fake_backup(out_d, host, port, timeout, remote_root=tanda.REMOTE_SAVEDATA_ROOT, backup_dir=None):
                return {
                    "status": "ok",
                    "remote": remote_root,
                    "backup_dir": str(orig_backup_dir),
                    "file_count": 1,
                    "total_bytes": 8,
                }

            def fake_restore(bdir, host, port, timeout, remote_root=tanda.REMOTE_SAVEDATA_ROOT):
                restore_calls.append(Path(bdir).resolve())
                return {"status": "ok", "remote": remote_root, "backup_dir": str(bdir), "file_count": 1, "total_bytes": 10}

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "backup_savedata", side_effect=fake_backup) as m_backup,
                mock.patch.object(tanda, "restore_savedata", side_effect=fake_restore),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(
                    tanda,
                    "esperar",
                    return_value={"finished": True, "hung_builds": [], "recovered_builds": [], "recoveries": [], "seen_sessions": {}},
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
                    restore_save=True,
                    savedata_dir=eden_dir,
                )
                m_backup.assert_called_once()
                self.assertEqual(meta["savedata_dir"], str(eden_dir.resolve()))
                self.assertTrue(meta["defer_per_run"])

                res = tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=specs,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    restore_save=True,
                    savedata_dir=eden_dir,
                )
                self.assertTrue(res["finished"])

            # 2 runs con Eden Prime + 1 restauracion final del backup original de Normandia.
            self.assertEqual(
                restore_calls,
                [eden_dir.resolve(), eden_dir.resolve(), orig_backup_dir.resolve()],
            )
            meta_disk = json.loads((out_dir / "tanda-meta.json").read_text(encoding="utf-8"))
            self.assertEqual(meta_disk["savedata_dir"], str(eden_dir.resolve()))

            # Verifica que informe.json tambien guarda savedata_dir.
            report, _, json_path = informe.generate_report(out_dir, meta=meta_disk)
            self.assertEqual(report["savedata_dir"], str(eden_dir.resolve()))
            inf_disk = json.loads(json_path.read_text(encoding="utf-8"))
            self.assertEqual(inf_disk["savedata_dir"], str(eden_dir.resolve()))

    def test_with_savedata_dir_restores_original_on_exception(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x33)
            out_dir = tmp_dir / "out"
            orig_backup_dir = out_dir / "savedata-backup"
            orig_backup_dir.mkdir(parents=True)
            (orig_backup_dir / "Save_Normandy.pcsav").write_bytes(b"normandy")

            eden_dir = tmp_dir / "savedata-eden-prime"
            eden_dir.mkdir()
            (eden_dir / "Save_Eden.pcsav").write_bytes(b"eden-prime")

            fake_sw2 = _make_fake_sw2()
            restore_calls: list[Path] = []

            def fake_backup(out_d, host, port, timeout, remote_root=tanda.REMOTE_SAVEDATA_ROOT, backup_dir=None):
                return {
                    "status": "ok",
                    "remote": remote_root,
                    "backup_dir": str(orig_backup_dir),
                    "file_count": 1,
                    "total_bytes": 8,
                }

            def fake_restore(bdir, host, port, timeout, remote_root=tanda.REMOTE_SAVEDATA_ROOT):
                restore_calls.append(Path(bdir).resolve())
                return {"status": "ok", "remote": remote_root, "backup_dir": str(bdir), "file_count": 1, "total_bytes": 10}

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "backup_savedata", side_effect=fake_backup),
                mock.patch.object(tanda, "restore_savedata", side_effect=fake_restore),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(tanda, "esperar", side_effect=RuntimeError("fallo simulado FTP")),
            ):
                specs = tanda.inspect_nros([nro], "tanda")
                meta = tanda.preparar(
                    tanda_name="t-eden-err",
                    specs=specs,
                    modo="tanda",
                    reps=2,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    restore_save=True,
                    savedata_dir=eden_dir,
                )

                with self.assertRaisesRegex(RuntimeError, "fallo simulado FTP"):
                    tanda.ejecutar_con_restore(
                        meta=meta,
                        specs=specs,
                        out_dir=out_dir,
                        host="127.0.0.1",
                        port=5000,
                        timeout=5.0,
                        restore_save=True,
                        savedata_dir=eden_dir,
                    )

            # Run 1 subio Eden Prime y el finally restauro el backup original pese a la excepcion.
            self.assertEqual(restore_calls, [eden_dir.resolve(), orig_backup_dir.resolve()])

    def test_parser_accepts_savedata_dir_option(self) -> None:
        parser = tanda.build_parser()
        args_default = parser.parse_args([])
        self.assertIsNone(args_default.savedata_dir)
        args_set = parser.parse_args(["--savedata-dir", "C:/saves/eden"])
        self.assertEqual(args_set.savedata_dir, Path("C:/saves/eden"))


if __name__ == "__main__":
    unittest.main()
