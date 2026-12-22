#!/usr/bin/env python3
"""Generate a separate ELF assembly corpus without unaligned LDAPR/STLR.

Usage: python tools/rewrite_acquire_release.py out/lift-elf out/lift-elf-nolse2
Only code_*.s is copied. The output directory must not already exist.
Unaligned LDR/STR may tear; LSE read-modify-write operations are left intact.
"""
import argparse
from collections import Counter
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
LINE = re.compile(r"^(\s*)(ldapr|stlr)(\s+)([wx]\d+|wzr|xzr)(\s*,\s*\[[^\]\n]+\])(\s*(?://.*)?)$", re.I)
ATOMIC = re.compile(r"^\s*(ldaddal\w*|swpal\w*|caspal\w*)\s", re.I)


def rewrite(text):
    counts = Counter()
    result = []
    for line in text.splitlines(keepends=True):
        ending = "\n" if line.endswith("\n") else ""
        raw = line.rstrip("\r\n")
        atomic = ATOMIC.match(raw)
        if atomic:
            counts[atomic.group(1).lower()] += 1
        m = LINE.match(raw)
        if not m:
            result.append(line)
            continue
        indent, op, space, reg, address, comment = m.groups()
        op = op.lower()
        counts[op + "_" + reg[0].lower()] += 1
        if op == "ldapr":
            result.append(f"{indent}ldr{space}{reg}{address}{comment}\n{indent}dmb ishld{ending}")
        else:
            result.append(f"{indent}dmb ish\n{indent}str{space}{reg}{address}{comment}{ending}")
    return "".join(result), counts


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("source", type=Path)
    ap.add_argument("destination", type=Path)
    args = ap.parse_args()
    source, dest = args.source.resolve(), args.destination.resolve()
    if ROOT not in source.parents or ROOT not in dest.parents or dest == source:
        ap.error("source and destination must be distinct directories inside the workspace")
    files = sorted(source.glob("code_*.s"))
    if not files or dest.exists():
        ap.error("source must contain code_*.s and destination must not exist")
    dest.mkdir(parents=True)
    total = Counter()
    for path in files:
        converted, counts = rewrite(path.read_text(encoding="utf-8"))
        (dest / path.name).write_text(converted, encoding="utf-8", newline="\n")
        total.update(counts)
    print("files=%d %s" % (len(files), " ".join(f"{k}={v}" for k, v in sorted(total.items()))))


if __name__ == "__main__":
    main()
