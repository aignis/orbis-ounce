#!/usr/bin/env python3
"""Tests for scripts/gen_lift_table.py.

Run:  python scripts/test_gen_lift_table.py
      python -m unittest scripts.test_gen_lift_table
"""

import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import gen_lift_table as glt


def sym(name, value, defined=True):
    return (name, value, defined)


class BuildEntriesTest(unittest.TestCase):
    def test_sorted_unique_and_offsets(self):
        symbols = [
            sym("__lift_begin", 0x1000),
            sym("__lift_end", 0x1100),
            sym("_fn_0x20", 0x1004),     # offset 4
            sym("_fn_0x80", 0x10f0),     # offset 0xf0
            sym("_fn_0x8", 0x1008),      # offset 8 (unsorted guest order)
        ]
        entries, corpus_size = build_and_check(symbols)
        self.assertEqual(corpus_size, 0x100)
        self.assertEqual([g for g, _ in entries], [0x8, 0x20, 0x80])
        self.assertEqual([o for _, o in entries], [8, 4, 0xF0])

    def test_duplicate_guest_addr_fails(self):
        symbols = [
            sym("__lift_begin", 0x1000),
            sym("__lift_end", 0x2000),
            sym("_fn_0x20", 0x1010),
            sym("_fn_0x20", 0x1020),  # same guest_addr, different vma
        ]
        with self.assertRaises(ValueError) as ctx:
            glt.build_entries(symbols)
        self.assertIn("duplicate", str(ctx.exception))

    def test_offset_out_of_range_fails(self):
        symbols = [
            sym("__lift_begin", 0x1000),
            sym("__lift_end", 0x1100),   # corpus size 0x100
            sym("_fn_0x20", 0x1100),     # offset == corpus_size -> out of range
        ]
        with self.assertRaises(ValueError) as ctx:
            glt.build_entries(symbols)
        self.assertIn("out of range", str(ctx.exception))

    def test_missing_marker_fails(self):
        symbols = [sym("__lift_end", 0x2000), sym("_fn_0x20", 0x1010)]
        with self.assertRaises(ValueError):
            glt.build_entries(symbols)

    def test_undefined_fn_symbol_ignored(self):
        symbols = [
            sym("__lift_begin", 0x1000),
            sym("__lift_end", 0x1100),
            sym("_fn_0x20", 0x1010),
            sym("_fn_0xdead", 0, defined=False),  # undefined -> skip
        ]
        entries, _ = build_and_check(symbols)
        self.assertEqual([g for g, _ in entries], [0x20])


class EmitCTest(unittest.TestCase):
    def test_format_and_count_comment(self):
        entries = [(0x20, 0x4), (0x80, 0xF0)]
        text = glt.emit_c(entries, 0x100)
        self.assertIn("const uint32_t lift_table_n = 2u;", text)
        self.assertIn("n = 2 entradas", text)
        self.assertIn("{0x00000020u, 0x00000004u},", text)
        self.assertIn("{0x00000080u, 0x000000f0u},", text)
        self.assertIn("#include <stdint.h>", text)

    def test_deterministic_byte_identical(self):
        entries = [(0x20, 0x4), (0x80, 0xF0)]
        self.assertEqual(glt.emit_c(entries, 0x100), glt.emit_c(entries, 0x100))


@unittest.skipUnless(os.path.exists(glt.DEFAULT_ELF), "out/me1_arm64.elf not built")
class RealElfTest(unittest.TestCase):
    EXPECTED_N = 75320

    def test_real_elf_table(self):
        symbols = glt.read_elf_symbols(glt.DEFAULT_ELF)
        entries, corpus_size = build_and_check(symbols)
        self.assertEqual(len(entries), self.EXPECTED_N)
        # corpus must be non-empty and every offset strictly inside it
        self.assertGreater(corpus_size, 0)
        for guest_addr, offset in entries:
            self.assertGreaterEqual(offset, 0)
            self.assertLess(offset, corpus_size)

    def test_real_elf_deterministic(self):
        symbols = glt.read_elf_symbols(glt.DEFAULT_ELF)
        entries, corpus_size = glt.build_entries(symbols)
        self.assertEqual(glt.emit_c(entries, corpus_size), glt.emit_c(entries, corpus_size))


def build_and_check(symbols):
    entries, corpus_size = glt.build_entries(symbols)
    guests = [g for g, _ in entries]
    if guests != sorted(guests):
        raise AssertionError("guest_addr not sorted ascending")
    if len(guests) != len(set(guests)):
        raise AssertionError("duplicate guest_addr")
    for _, offset in entries:
        if not (0 <= offset < corpus_size):
            raise AssertionError("offset %d outside corpus size %d" % (offset, corpus_size))
    return entries, corpus_size


if __name__ == "__main__":
    unittest.main(verbosity=2)
