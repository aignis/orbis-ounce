import signal
import sys
import tempfile
import unittest
from pathlib import Path

from gate_nro import guest_progress, run_guest


class GuestGateTests(unittest.TestCase):
    def test_flip_samples_report_completed_count_without_entry_event(self):
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / 'terminal.log'
            log.write_text(
                'TERMINAL schema=1 event=pc_null_flip payload= a=0x8\n'
                'TERMINAL schema=1 event=pc_null_flip payload= a=0x10\n'
                'TERMINAL schema=1 event=pc_null_flip payload= a=0x10\n',
                encoding='utf-8',
            )
            progress = guest_progress(log)
            self.assertFalse(progress['guest_main_enter'])
            self.assertEqual(progress['flips'], 16)
            self.assertEqual(progress['flip_samples'], 2)

    @unittest.skipUnless(sys.platform == 'linux', 'QEMU gate runs on Linux')
    def test_runner_stops_at_threshold(self):
        with tempfile.TemporaryDirectory() as directory:
            runs = Path(directory)
            terminal = runs / 'build' / 'run' / 'terminal.log'
            terminal.parent.mkdir(parents=True)
            child = (
                'from pathlib import Path; import sys, time; '
                "Path(sys.argv[1]).write_text('TERMINAL schema=1 "
                "event=pc_null_flip payload= a=0x10\\n'); time.sleep(60)"
            )
            rc, reason = run_guest(
                [sys.executable, '-c', child, str(terminal)],
                runs / 'pc-gate.log', runs, min_flips=16, timeout=5,
            )
            self.assertEqual(reason, 'min_flips')
            self.assertEqual(rc, -signal.SIGTERM)


if __name__ == '__main__':
    unittest.main()
