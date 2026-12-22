"""Tests unitarios para /switch/tanda/manual.flag en tools/banco/tanda.py."""

import contextlib
import ftplib
import io
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tanda  # noqa: E402


class FakeFTP:
    def __init__(self, payload: bytes | None = None, mdtm: str | None = None):
        self.payload = payload
        self.mdtm = mdtm

    def retrbinary(self, cmd: str, callback) -> str:
        if cmd != f"RETR {tanda.REMOTE_MANUAL_FLAG}" or self.payload is None:
            raise ftplib.error_perm("550 File not found")
        callback(self.payload)
        return "226 Transfer complete"

    def voidcmd(self, cmd: str) -> str:
        if cmd == f"MDTM {tanda.REMOTE_MANUAL_FLAG}" and self.mdtm is not None:
            return f"213 {self.mdtm}"
        raise ftplib.error_perm("550 Not available")


class TestManualFlag(unittest.TestCase):
    def _mock_sw2(self, fake_ftp: FakeFTP):
        sw2 = mock.MagicMock()

        @contextlib.contextmanager
        def _connect(host, port, timeout):
            yield fake_ftp

        sw2.ftp_connect.side_effect = _connect
        return sw2

    def test_no_flag_allows_run(self):
        fake = FakeFTP(payload=None)
        with mock.patch.object(tanda, "load_sw2_ftp", return_value=self._mock_sw2(fake)):
            res = tanda.ensure_no_manual_mode("127.0.0.1", 5000, 5.0, now=1734100000.0)
        self.assertFalse(res["present"])
        self.assertFalse(res["active"])
        self.assertFalse(res["expired"])

    def test_live_flag_utc_blocks_run(self):
        fake = FakeFTP(payload=b"utc=1734099800\nuptime_s=120\n")
        with mock.patch.object(tanda, "load_sw2_ftp", return_value=self._mock_sw2(fake)):
            with self.assertRaises(RuntimeError) as ctx:
                tanda.ensure_no_manual_mode("127.0.0.1", 5000, 5.0, now=1734100000.0)
        self.assertIn("Modo manual activo", str(ctx.exception))

    def test_live_flag_simple_epoch_blocks_run(self):
        fake = FakeFTP(payload=b"1734099900\n")
        res = tanda.check_manual_flag(fake, now=1734100000.0)
        self.assertTrue(res["present"])
        self.assertTrue(res["active"])
        self.assertEqual(res["source"], "content")
        self.assertAlmostEqual(res["age_s"], 100.0)

    def test_live_flag_empty_uses_mdtm_fallback(self):
        # 2024-12-13 14:26:40 UTC -> epoch 1734100000
        fake = FakeFTP(payload=b"", mdtm="20241213142500")
        res = tanda.check_manual_flag(fake, now=1734100000.0)
        self.assertTrue(res["present"])
        self.assertTrue(res["active"])
        self.assertEqual(res["source"], "mdtm")
        self.assertAlmostEqual(res["age_s"], 100.0)

    def test_expired_flag_warns_and_continues(self):
        fake = FakeFTP(payload=b"utc=1734099500\nuptime_s=45\n")
        buf = io.StringIO()
        with mock.patch.object(tanda, "load_sw2_ftp", return_value=self._mock_sw2(fake)):
            with contextlib.redirect_stdout(buf):
                res = tanda.ensure_no_manual_mode("127.0.0.1", 5000, 5.0, now=1734100000.0)
        self.assertTrue(res["present"])
        self.assertFalse(res["active"])
        self.assertTrue(res["expired"])
        self.assertAlmostEqual(res["age_s"], 500.0)
        self.assertIn("caducada", buf.getvalue())


if __name__ == "__main__":
    unittest.main()
