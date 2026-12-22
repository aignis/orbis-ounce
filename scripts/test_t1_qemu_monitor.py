"""Controls for false milestone/stall classifications in the T1 watcher."""
import unittest
from run_t1_baseline_qemu import Progress


class Gates(unittest.TestCase):
    def test_miss_and_lookup_are_not_pass(self):
        p = Progress(0)
        p.consume('[fios] FHOpenSync MISS BIOG_HMM_X.xxx\nLIST_QUERY BIOG_HMM_X.xxx', 4)
        self.assertIsNone(p.decision(4))
        p.consume('[fios] FHOpenSync OK   /app0/BIOG_HMM_X.xxx', 5)
        self.assertEqual(p.decision(5), 'PASS')

    def test_multiline_fios_tokens_across_polls(self):
        p = Progress(0)
        p.consume('[fios] \nFHOpenSync\n MISS \n/app0/BIOG_HMM_X.xxx', 1)
        self.assertIsNone(p.decision(1))
        p.consume('[fios] \nFHOpenSync\n OK   ', 2)
        self.assertIsNone(p.decision(2))
        p.consume('/app0/BIOG_HMM_X.xxx\n gret=0x123', 3)
        self.assertEqual(p.decision(3), 'PASS')

    def test_keyboard_and_fault(self):
        p = Progress(0)
        p.consume('IME_NAME opened backend=internal', 1)
        self.assertEqual(p.decision(1), 'PASS')
        p.consume('HOST_BLOCK_FAULT signal=11', 2)
        self.assertEqual(p.decision(2), 'FAULT')

    def test_stall_requires_fresh_counters_and_both_flat(self):
        p = Progress(0)
        self.assertIsNone(p.decision(61))
        p.consume('HOST_SAMPLE n=1 slot=-1 blocks_main=10 blocks_workers=2', 1)
        self.assertIsNone(p.decision(61))  # stale telemetry
        p.consume('HOST_SAMPLE n=2 slot=-1 blocks_main=10 blocks_workers=2', 61)
        self.assertEqual(p.decision(61), 'STALL')
        p.consume('HOST_SAMPLE n=3 slot=-1 blocks_main=11 blocks_workers=2', 62)
        self.assertIsNone(p.decision(62))
        p.consume('RENDER_FLIP id=8', 121)
        p.consume('HOST_SAMPLE n=4 slot=-1 blocks_main=11 blocks_workers=2', 122)
        self.assertIsNone(p.decision(122))
        p.consume('HOST_SAMPLE n=5 slot=-1 blocks_main=11 blocks_workers=2', 181)
        self.assertEqual(p.decision(181), 'STALL')


if __name__ == '__main__':
    unittest.main()
