#!/usr/bin/env python3
"""Tests unitarios para conservacion de M1.John00@03 al inicio y fin de tanda en tanda.py."""
from __future__ import annotations

import ftplib
import posixpath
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


def _populate_normandy_dir(root: Path) -> None:
    (root / "268435457" / "M1.GamerProfile").mkdir(parents=True, exist_ok=True)
    (root / "268435457" / "M1.GamerProfile" / "GamerProfile.ps4sav").write_bytes(b"normandy-profile")
    (root / "268435457" / "M1.John00@01").mkdir(parents=True, exist_ok=True)
    (root / "268435457" / "M1.John00@01" / "John00_01.ps4sav").write_bytes(b"normandy-slot01")


def _populate_eden_dir(root: Path) -> None:
    _populate_normandy_dir(root)
    slot03 = root / "268435457" / "M1.John00@03"
    (slot03 / "sce_sys").mkdir(parents=True, exist_ok=True)
    (slot03 / "John00_03.ps4sav").write_bytes(b"eden-slot03-save")
    (slot03 / "sce_sys" / "param.sfo").write_bytes(b"eden-slot03-sfo")


class _FakeSavedataFTP:
    """Simulador FTP en memoria para arboles de savedata."""

    def __init__(self) -> None:
        self.files: dict[str, bytes] = {}

    def put_file(self, remote_path: str, data: bytes) -> None:
        self.files[posixpath.normpath(remote_path)] = data

    def _children(self, remote_dir: str) -> list[dict]:
        norm_dir = posixpath.normpath(remote_dir).rstrip("/") or "/"
        prefix = "/" if norm_dir == "/" else norm_dir + "/"
        dirs: set[str] = set()
        entries: list[dict] = []
        found = False
        for path, data in sorted(self.files.items()):
            if not path.startswith(prefix):
                continue
            found = True
            rest = path[len(prefix):]
            if "/" in rest:
                dirs.add(rest.split("/", 1)[0])
            else:
                entries.append({"name": rest, "directory": False, "bytes": len(data)})
        if not found:
            raise ftplib.error_perm(f"550 Directory not found: {remote_dir}")
        for d in sorted(dirs):
            entries.append({"name": d, "directory": True, "bytes": 0})
        return entries

    def make_ftp(self) -> mock.MagicMock:
        ftp = mock.MagicMock()

        def _rename(src: str, dst: str) -> None:
            src_n = posixpath.normpath(src).rstrip("/")
            dst_n = posixpath.normpath(dst).rstrip("/")
            src_prefix = src_n + "/"
            moved = {}
            for k in list(self.files):
                if k == src_n:
                    moved[dst_n] = self.files.pop(k)
                elif k.startswith(src_prefix):
                    moved[dst_n + "/" + k[len(src_prefix):]] = self.files.pop(k)
            if not moved:
                raise ftplib.error_perm(f"550 Not found: {src}")
            self.files.update(moved)

        def _retrbinary(cmd: str, callback) -> None:
            assert cmd.startswith("RETR ")
            rpath = posixpath.normpath(cmd[5:].strip())
            if rpath not in self.files:
                raise ftplib.error_perm(f"550 File not found: {rpath}")
            callback(self.files[rpath])

        ftp.rename.side_effect = _rename
        ftp.retrbinary.side_effect = _retrbinary
        return ftp

    def make_sw2(self) -> mock.MagicMock:
        sw2 = mock.MagicMock()
        sw2.DEFAULT_HOST = "127.0.0.1"
        sw2.DEFAULT_PORT = 5000
        sw2.DEFAULT_TIMEOUT = 5.0
        sw2.sha256_file.return_value = "0" * 64
        sw2.ftp_connect.side_effect = lambda *_a, **_kw: nullcontext(self.make_ftp())
        sw2.directory_entries.side_effect = lambda _ftp, rdir: self._children(rdir)
        return sw2

    def run_sw2_ftp(self, args: list[str], *_a, **_kw) -> None:
        if args[0] == "put":
            local_p = Path(args[1])
            remote_p = args[2]
            self.put_file(remote_p, local_p.read_bytes())
        else:
            raise AssertionError(f"Comando sw2_ftp inesperado: {args}")


class SavedataUserSlotsTest(unittest.TestCase):
    def test_start_tanda_stashes_extra_user_slot_before_measuring(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            base_dir = tmp_dir / "base"
            normandy_dir = base_dir / tanda.DEFAULT_SAVEDATA_NORMANDY_DIR.name
            _populate_normandy_dir(normandy_dir)
            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x44)
            out_dir = tmp_dir / "out"

            sim = _FakeSavedataFTP()
            sim.put_file("/me1/savedata/268435457/M1.GamerProfile/GamerProfile.ps4sav", b"normandy-profile")
            sim.put_file("/me1/savedata/268435457/M1.John00@01/John00_01.ps4sav", b"normandy-slot01")
            sim.put_file("/me1/savedata/268435457/M1.John00@03/John00_03.ps4sav", b"extra-slot03")
            sim.put_file("/me1/savedata/268435457/M1.John00@03/sce_sys/param.sfo", b"extra-sfo")

            fake_sw2 = sim.make_sw2()
            with (
                mock.patch.object(tanda, "_resolve_base_dir", return_value=base_dir),
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "run_sw2_ftp", side_effect=sim.run_sw2_ftp),
                mock.patch.object(tanda, "asegurar_lanzador"),
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
            ):
                specs = tanda.inspect_nros([nro], "tanda")
                meta = tanda.preparar(
                    tanda_name="t-start-clean",
                    specs=specs,
                    modo="tanda",
                    reps=1,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    restore_save=True,
                )

            self.assertTrue(meta["savedata_mismatch_restored"])
            self.assertTrue(any("extra:268435457/M1.John00@03/" in d for d in meta["savedata_mismatch_detail"]))
            active_files = sorted(k for k in sim.files if k.startswith("/me1/savedata/"))
            self.assertEqual(
                active_files,
                [
                    "/me1/savedata/268435457/M1.GamerProfile/GamerProfile.ps4sav",
                    "/me1/savedata/268435457/M1.John00@01/John00_01.ps4sav",
                ],
            )
            self.assertTrue(any(k.startswith("/me1/savedata-old-") and k.endswith("M1.John00@03/John00_03.ps4sav") for k in sim.files))

    def test_end_tanda_restores_missing_user_slot_john03(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            base_dir = tmp_dir / "base"
            normandy_dir = base_dir / tanda.DEFAULT_SAVEDATA_NORMANDY_DIR.name
            eden_dir = base_dir / tanda.DEFAULT_SAVEDATA_EDEN_DIR.name
            _populate_normandy_dir(normandy_dir)
            _populate_eden_dir(eden_dir)

            nro = _make_dummy_nro(tmp_dir / "CTRL.nro", 0x55)
            out_dir = tmp_dir / "out"
            out_dir.mkdir(parents=True)

            sim = _FakeSavedataFTP()
            sim.put_file("/me1/savedata/268435457/M1.GamerProfile/GamerProfile.ps4sav", b"normandy-profile")
            sim.put_file("/me1/savedata/268435457/M1.John00@01/John00_01.ps4sav", b"normandy-slot01")

            fake_sw2 = sim.make_sw2()
            specs = tanda.inspect_nros([nro], "tanda")
            meta = {
                "tanda": "t-end-add",
                "lista": [specs[0].remote_path],
                "pre_sessions": {specs[0].build_id: []},
                "defer_per_run": True,
                "savedata_backup": {"status": "ok", "backup_dir": str(normandy_dir)},
            }

            with (
                mock.patch.object(tanda, "_resolve_base_dir", return_value=base_dir),
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "run_sw2_ftp", side_effect=sim.run_sw2_ftp),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(
                    tanda,
                    "esperar",
                    return_value={"finished": True, "hung_builds": [], "recovered_builds": [], "recoveries": [], "seen_sessions": {}},
                ),
            ):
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
            self.assertEqual(
                sim.files.get("/me1/savedata/268435457/M1.John00@03/John00_03.ps4sav"),
                b"eden-slot03-save",
            )
            self.assertEqual(
                sim.files.get("/me1/savedata/268435457/M1.John00@03/sce_sys/param.sfo"),
                b"eden-slot03-sfo",
            )

    def test_end_tanda_never_overwrites_existing_user_slot_john03(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            base_dir = tmp_dir / "base"
            eden_dir = base_dir / tanda.DEFAULT_SAVEDATA_EDEN_DIR.name
            _populate_eden_dir(eden_dir)

            sim = _FakeSavedataFTP()
            sim.put_file("/me1/savedata/268435457/M1.GamerProfile/GamerProfile.ps4sav", b"normandy-profile")
            sim.put_file("/me1/savedata/268435457/M1.John00@03/John00_03.ps4sav", b"USER_CUSTOM_JOHN03")

            fake_sw2 = sim.make_sw2()
            with (
                mock.patch.object(tanda, "_resolve_base_dir", return_value=base_dir),
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "run_sw2_ftp", side_effect=sim.run_sw2_ftp),
            ):
                res = tanda.restore_missing_user_save_slots("127.0.0.1", 5000, 5.0)

            self.assertEqual(res["status"], "ok")
            self.assertEqual(res["added"], [])
            self.assertEqual(res["skipped_existing"], ["268435457/M1.John00@03"])
            self.assertEqual(res["file_count"], 0)
            self.assertEqual(
                sim.files.get("/me1/savedata/268435457/M1.John00@03/John00_03.ps4sav"),
                b"USER_CUSTOM_JOHN03",
            )
            self.assertNotIn("/me1/savedata/268435457/M1.John00@03/sce_sys/param.sfo", sim.files)


if __name__ == "__main__":
    unittest.main()
