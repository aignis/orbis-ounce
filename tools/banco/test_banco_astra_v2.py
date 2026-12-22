import contextlib
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tools.banco import informe, tanda


class _FakeSw2:
    def __init__(self, ftp_obj):
        self._ftp = ftp_obj

    @contextlib.contextmanager
    def ftp_connect(self, host, port, timeout):
        yield self._ftp


class TestTandaAstraV2(unittest.TestCase):
    def _make_spec(self, nro_path: Path, remote_path: str = "/switch/a.nro") -> tanda.NroSpec:
        return tanda.NroSpec(
            local_path=nro_path,
            remote_name=Path(remote_path).name,
            remote_path=remote_path,
            build_id="0123456789abcdef",
            sha256="deadbeef",
            size=nro_path.stat().st_size,
            is_control=True,
        )

    def test_no_restore_save_uses_cached_savedata_ref(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            nro = root / "a.nro"
            nro.write_bytes(b"NRO0")
            out_dir = root / "out"
            ref_dir = root / "savedata-ref"
            ref_dir.mkdir()
            (ref_dir / "save.bin").write_bytes(b"123")

            fake_ftp = mock.MagicMock()
            spec = self._make_spec(nro)

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=_FakeSw2(fake_ftp)),
                mock.patch.object(tanda, "validate_batch_compatibility"),
                mock.patch.object(tanda, "write_variants"),
                mock.patch.object(tanda, "_list_remote_files_sizes", return_value={f"{tanda.REMOTE_SAVEDATA_ROOT}/save.bin": 3}) as m_list,
                mock.patch.object(tanda, "restore_savedata") as m_restore,
                mock.patch.object(tanda, "backup_savedata") as m_backup,
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
            ):
                meta = tanda.preparar(
                    specs=[spec],
                    modo="humo",
                    reps=1,
                    tanda_name="t1",
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=21,
                    timeout=5.0,
                    send_go_flag=False,
                    backup_save=True,
                    restore_save=False,
                    savedata_ref_dir=ref_dir,
                )

            m_backup.assert_not_called()
            m_restore.assert_not_called()
            m_list.assert_called_once_with(fake_ftp, tanda.REMOTE_SAVEDATA_ROOT)
            self.assertEqual(meta["savedata_backup"]["status"], "ref_cached")
            self.assertFalse(meta["savedata_mismatch_restored"])
            self.assertEqual(meta["savedata_mismatch_detail"], [])

    def test_no_restore_save_restores_on_savedata_ref_mismatch(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            nro = root / "a.nro"
            nro.write_bytes(b"NRO0")
            out_dir = root / "out"
            ref_dir = root / "savedata-ref"
            ref_dir.mkdir()
            (ref_dir / "save.bin").write_bytes(b"123")
            (ref_dir / "extra.bin").write_bytes(b"45")

            fake_ftp = mock.MagicMock()
            spec = self._make_spec(nro)

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=_FakeSw2(fake_ftp)),
                mock.patch.object(tanda, "validate_batch_compatibility"),
                mock.patch.object(tanda, "write_variants"),
                mock.patch.object(
                    tanda,
                    "_list_remote_files_sizes",
                    return_value={f"{tanda.REMOTE_SAVEDATA_ROOT}/save.bin": 99},
                ),
                mock.patch.object(
                    tanda,
                    "restore_savedata",
                    return_value={"status": "ok", "backup_dir": str(ref_dir), "file_count": 2, "total_bytes": 5},
                ) as m_restore,
                mock.patch.object(tanda, "backup_savedata") as m_backup,
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
            ):
                meta = tanda.preparar(
                    specs=[spec],
                    modo="humo",
                    reps=1,
                    tanda_name="t1",
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=21,
                    timeout=5.0,
                    send_go_flag=False,
                    backup_save=True,
                    restore_save=False,
                    savedata_ref_dir=ref_dir,
                )

            m_backup.assert_not_called()
            m_restore.assert_called_once_with(ref_dir, "127.0.0.1", 21, 5.0)
            self.assertTrue(meta["savedata_mismatch_restored"])
            self.assertIn("size:save.bin:99!=3", meta["savedata_mismatch_detail"])
            self.assertIn("missing:extra.bin", meta["savedata_mismatch_detail"])

    def test_no_restore_save_creates_savedata_ref_once_when_missing(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            nro = root / "a.nro"
            nro.write_bytes(b"NRO0")
            out_dir = root / "out"
            ref_dir = root / "savedata-ref"

            fake_ftp = mock.MagicMock()
            spec = self._make_spec(nro)

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=_FakeSw2(fake_ftp)),
                mock.patch.object(tanda, "validate_batch_compatibility"),
                mock.patch.object(tanda, "write_variants"),
                mock.patch.object(
                    tanda,
                    "backup_savedata",
                    return_value={"status": "ok", "backup_dir": str(ref_dir), "file_count": 1, "total_bytes": 10},
                ) as m_backup,
                mock.patch.object(tanda, "remote_matches_nro", return_value=True),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
            ):
                meta = tanda.preparar(
                    specs=[spec],
                    modo="humo",
                    reps=1,
                    tanda_name="t1",
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=21,
                    timeout=5.0,
                    send_go_flag=False,
                    backup_save=True,
                    restore_save=False,
                    savedata_ref_dir=ref_dir,
                )

            m_backup.assert_called_once_with(out_dir, "127.0.0.1", 21, 5.0, backup_dir=ref_dir)
            self.assertEqual(meta["savedata_backup"]["status"], "ok")

    def test_deduplicates_nro_upload_in_same_tanda(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            nro = root / "a.nro"
            nro.write_bytes(b"NRO0")
            out_dir = root / "out"
            ref_dir = root / "savedata-ref"
            ref_dir.mkdir()
            (ref_dir / "save.bin").write_bytes(b"123")

            fake_ftp = mock.MagicMock()
            spec1 = self._make_spec(nro, "/switch/a.nro")
            spec2 = self._make_spec(nro, "/switch/a.nro")

            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=_FakeSw2(fake_ftp)),
                mock.patch.object(tanda, "validate_batch_compatibility"),
                mock.patch.object(tanda, "write_variants"),
                mock.patch.object(tanda, "_list_remote_files_sizes", return_value={f"{tanda.REMOTE_SAVEDATA_ROOT}/save.bin": 3}),
                mock.patch.object(tanda, "remote_matches_nro", return_value=False),
                mock.patch.object(tanda, "list_remote_sessions", return_value=[]),
                mock.patch.object(tanda, "run_sw2_ftp") as m_put,
                mock.patch.object(tanda, "_upload_tanda_run_files"),
            ):
                tanda.preparar(
                    specs=[spec1, spec2],
                    modo="humo",
                    reps=1,
                    tanda_name="t1",
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=21,
                    timeout=5.0,
                    send_go_flag=False,
                    backup_save=True,
                    restore_save=False,
                    savedata_ref_dir=ref_dir,
                )

            m_put.assert_called_once_with(
                ["put", str(nro), "/switch/a.nro"],
                "127.0.0.1",
                21,
                5.0,
            )


class TestInformeScanMs(unittest.TestCase):
    def test_extract_draw_stats_includes_scan_ms_per_pub_from_scan_ns(self):
        with tempfile.TemporaryDirectory() as td:
            run_dir = Path(td)
            (run_dir / "t8-telemetry.log").write_text(
                "draws=1000 scan_ns=14500000\ndraws=1000 scan_ns=15500000\n",
                encoding="utf-8",
            )
            stats = informe._extract_draw_stats(run_dir, frames=2, ms_pub=50.0)
            self.assertEqual(stats["draws"], 2000)
            self.assertEqual(stats["draws_per_pub"], 1000.0)
            self.assertEqual(stats["us_per_draw"], 50.0)
            self.assertEqual(stats["scan_ms_per_pub"], 15.0)

    def test_extract_draw_stats_includes_scan_ms_per_pub_from_scan_ms(self):
        with tempfile.TemporaryDirectory() as td:
            run_dir = Path(td)
            (run_dir / "t8-telemetry.log").write_text(
                "scan_ms=12.5\nscan_ms=13.5\n",
                encoding="utf-8",
            )
            stats = informe._extract_draw_stats(run_dir, frames=2, ms_pub=50.0)
            self.assertIsNone(stats["draws"])
            self.assertEqual(stats["scan_ms_per_pub"], 13.0)

    def test_format_report_shows_savedata_mismatch_warning(self):
        report = {
            "tanda": "t1",
            "dir": "out/t1",
            "control": {
                "name": "ctrl",
                "build_id": "0123456789abcdef",
                "inicio": None,
                "fin": None,
                "noise_band_ms": 0.5,
                "noise_band_pct": 1.0,
                "ms_pub": 50.0,
                "drift_ms": 0.0,
                "stdev_ms": 0.1,
            },
            "nros": [],
            "savedata_mismatch_restored": True,
            "savedata_mismatch_detail": ["size:save.bin:99!=3"],
        }
        text = informe._format_report_text(report)
        self.assertIn("AVISO: savedata restaurado desde savedata-ref por discrepancia (size:save.bin:99!=3)", text)


if __name__ == "__main__":
    unittest.main()
