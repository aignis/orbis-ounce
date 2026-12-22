import unittest
from unittest.mock import patch

from parse_g3_trace import HEADER, WW_SYMBOL, analyze, read_trace, tag_joint_waits


class TraceTest(unittest.TestCase):
    def test_chain_and_ww(self):
        events = [
            ("COPY_CLOSE",),
            ("TICKET", 11, 1),
            ("GEN", 11, 3, 1),
            ("CP_BEGIN", 11),
            ("GPU_SUBMIT", 700, 4, 11),
            ("GPU_RETURN", 700, 4, 1),
            ("CP_END", 11),
            ("PUB", 20, 33, 1, 11),
            ("PUB", 21, 34, 1),
            ("WW_WAIT", 1, 1, 300, 5),
            ("GPU_DONE_THROUGH", 700, 5),
            ("FLIP", 20, 33, 1),
            ("WW_DELIVER", 1, 20, 33, 1, 300),
            ("WW_RETURN", 1, 300, 5, 1, 1),
            ("WW_WAIT", 1, 1, 300, 5),
            ("FLIP", 21, 34, 1),
            ("WW_DELIVER", 1, 21, 34, 1, 300),
            ("WW_RETURN", 1, 300, 5, 1, 1),
        ]
        rows = [(i, 1, *event, *([0] * (6 - len(event)))) for i, event in enumerate(events, 1)]
        lines = [HEADER, *("\t".join(map(str, row)) for row in rows), "# end\t18\t0"]
        report = analyze(read_trace(lines))
        chain, = report["cadenas"]
        self.assertEqual((chain["ticket"], chain["gen"], chain["pub"]), (11, 3, 20))
        self.assertEqual((chain["copia_a_cp_ns"], chain["copia_a_flip_ns"]), (3, 11))
        self.assertEqual([wait["resultado"] for wait in report["ww"]], ["N-1", "N"])

    def test_joint_wait_samples(self):
        report = {"ww": [{"inicio_ns": 10, "fin_ns": 20}]}
        records = [(12, 100, -1, 0), (12, 100, 21, 0), (13, 100, -1, 0),
                   (20, 100, -1, 0), (20, 100, 21, 0)]
        with patch("parse_g3_trace.load_symbols", return_value=(0, [], [])), \
             patch("parse_g3_trace.parse_samples", return_value=dict(version=3, anchor_addr=0, records=records)), \
             patch("parse_g3_trace.resolve_pc", return_value=WW_SYMBOL):
            tag_joint_waits(report, None, None)
        self.assertEqual(report["ww"][0]["muestras_ww"], 1)

    def test_reject_loss_and_truncation(self):
        for lines in ([HEADER, "# end\t0\t1"], [HEADER]):
            with self.assertRaises(ValueError):
                read_trace(lines)
