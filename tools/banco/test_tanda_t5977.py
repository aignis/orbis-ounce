import tempfile
import unittest
from pathlib import Path
from unittest import mock

from tools.banco import tanda


class TestTandaCrashLog(unittest.TestCase):
    def test_main_writes_crash_log_before_tanda_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            out_root = Path(tmp) / "banco"
            argv = [
                "--tanda", "t5977-crash",
                "--p", str(Path(tmp) / "fake.nro"),
                "--eden-pan",
                "--foreground",
                "--out-root", str(out_root),
            ]
            with self.assertRaises(ValueError):
                tanda.main(argv)
            crash_log = out_root / "_tanda_crash.log"
            self.assertTrue(crash_log.is_file())
            txt = crash_log.read_text(encoding="utf-8")
            self.assertIn("ValueError", txt)
            self.assertIn("t5977-crash", txt)
            self.assertFalse((out_root / "t5977-crash" / "tanda.log").exists())

    def test_main_writes_crash_log_on_early_runtime_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            out_root = Path(tmp) / "banco"
            argv = ["--tanda", "t5977-err", "--out-root", str(out_root)]
            with mock.patch.object(tanda, "_load_informe", side_effect=RuntimeError("boom")):
                with self.assertRaises(RuntimeError):
                    tanda.main(argv)
            crash_log = out_root / "_tanda_crash.log"
            self.assertTrue(crash_log.is_file())
            self.assertIn("RuntimeError: boom", crash_log.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
