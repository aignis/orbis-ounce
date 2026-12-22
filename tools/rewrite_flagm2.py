#!/usr/bin/env python3
"""Generate a separate ELF assembly corpus without FEAT_FlagM2 (AXFLAG/XAFLAG).

Usage: python tools/rewrite_flagm2.py out/lift-elf out/lift-elf-noflagm2 [--check-only]
Only code_*.s is copied; the output directory must not already exist; the input is not modified.
Assemble afterwards with: ELF_DIR=out/lift-elf-noflagm2 bash scripts/assemble-lift-parallel.sh

AXFLAG (Arm ARM): N=0, Z=Z|V, C=C&~V, V=0.
XAFLAG (Arm ARM): N=~C&~Z, Z=Z&C, C=C|Z, V=~C&Z.
Both are replaced by ARMv8.0 sequences that only use the lifter scratch registers x7, x16
and x17 (x8-x15 hold guest R8-R15 and must not be touched).  Before rewriting, every site is
checked with a backward liveness analysis over the function CFG (local labels, conditional
branches, calls kept transparent): the scratch registers it clobbers must be dead after it.
Any live site aborts.  --entry-stats also checks that no function needs x7/x16/x17 on entry,
which is what makes leaving the function (ret, tail b) safe to treat as dead.
The 0x60000000 mask keeps only Z and C (NZCV bits other than 28-31 are RES0).
"""
import argparse
from collections import Counter
from pathlib import Path
import re
import sys

AXFLAG_SEQ = [
    "mrs x17, nzcv",
    "and x7, x17, #0x10000000",       # V
    "orr x17, x17, x7, lsl #2",       # Z |= V
    "bic x17, x17, x7, lsl #1",       # C &= ~V
    "and x17, x17, #0x60000000",      # N = V = 0
    "msr nzcv, x17",
]
# x7 = Z (bit 30), x16 = C (bit 29) moved to bit 0; the result is built in x17.
XAFLAG_SEQ = [
    "mrs x17, nzcv",
    "ubfx x7, x17, #30, #1",          # Z
    "ubfx x16, x17, #29, #1",         # C
    "orr x17, x7, x16",               # C' = C | Z
    "lsl x17, x17, #29",
    "bfi x17, x7, #28, #1",           # V' = Z & ~C
    "bic x17, x17, x16, lsl #28",
    "and x7, x7, x16",                # Z' = Z & C
    "bfi x17, x7, #30, #1",
    "ubfx x7, x17, #29, #1",          # N' = ~(C | Z) = ~C'
    "eor x7, x7, #1",
    "bfi x17, x7, #31, #1",
    "msr nzcv, x17",
]
CLOBBER = {"axflag": {"7", "17"}, "xaflag": {"7", "16", "17"}}
SITE = re.compile(r"^(\s*)(axflag|xaflag)\s*(//.*)?$", re.I)
REG = re.compile(r"\b[wx](\d+)\b")
TRACK = {"7": 1, "16": 2, "17": 4}
MASK = {"axflag": 1 | 4, "xaflag": 1 | 2 | 4}
NO_DEST = {"str", "strb", "strh", "stp", "stnp", "stur", "sturb", "sturh", "stlr", "stlrb", "stlrh",
           "cmp", "cmn", "tst", "msr", "fcmp", "fcmpe", "ccmp", "ccmn", "rmif", "setf8", "setf16",
           "prfm", "dmb", "dsb", "isb", "stxr", "stlxr", "stadd", "staddl", "brk", "udf", "nop",
           "axflag", "xaflag", "cfinv"}
PAIR_LOAD = {"ldp", "ldnp", "ldxp", "ldaxp", "ldpsw"}
LSE_RMW = re.compile(r"^(ld(add|clr|eor|set|smax|smin|umax|umin)|swp)(a|al|l)?(b|h)?$")
FUNC = re.compile(r"^(_fn_0x[0-9a-fA-F]+):\s*$")


def bits(text):
    m = 0
    for r in REG.findall(text):
        m |= TRACK.get(r, 0)
    return m


def parse(s):
    """-> (op, uses, defs, target_label or None, kind) with kind in seq|cond|jump|exit|call."""
    op, _, rest = s.partition(" ")
    op = op.lower()
    rest = rest.split("//")[0].strip()
    ops = [o.strip() for o in rest.split(",")] if rest else []
    if op == "b":
        return op, 0, 0, ops[0] if ops else None, "jump"
    if op.startswith("b."):
        return op, 0, 0, ops[0], "cond"
    if op in ("cbz", "cbnz"):
        return op, bits(ops[0]), 0, ops[-1], "cond"
    if op in ("tbz", "tbnz"):
        return op, bits(ops[0]), 0, ops[-1], "cond"
    if op in ("ret", "br"):
        return op, bits(rest), 0, None, "exit"
    if op in ("bl", "blr"):
        # Transparent on purpose: a value live across a call keeps the site conservative.
        return op, bits(rest) if op == "blr" else 0, 0, None, "call"
    if op in NO_DEST or not ops:
        return op, bits(rest), 0, None, "seq"
    if LSE_RMW.match(op) and len(ops) >= 3:
        # ld<op>/swp Rs, Rt, [Xn]: Rs and Xn are read, Rt is written.
        return op, bits(ops[0]) | bits(",".join(ops[2:])), bits(ops[1]), None, "seq"
    if op.startswith("cas"):
        # cas Rs, Rt, [Xn] (casp: Rs, Rs+1, Rt, Rt+1): everything read, the Rs operands written.
        n = 2 if op.startswith("casp") else 1
        return op, bits(rest), bits(",".join(ops[:n])), None, "seq"
    if op in PAIR_LOAD and len(ops) > 2:
        return op, bits(",".join(ops[2:])), bits(ops[0]) | bits(ops[1]), None, "seq"
    uses = bits(",".join(ops[1:]))
    if op in ("bfi", "bfxil", "movk"):
        uses |= bits(ops[0])  # read-modify-write of the destination
    d = REG.fullmatch(ops[0])
    defs = TRACK.get(d.group(1), 0) if d else 0
    return op, uses, defs, None, "seq"


def liveness(insns, labels):
    """insns: [(line_index, op, uses, defs, target, kind)] of one function -> live-out masks.
    Leaving the function (ret, br, b to a non-local label) is taken as dead for x7/x16/x17;
    entry_live() checks that no function needs them live on entry."""
    n = len(insns)
    succ = []
    for i, (_, _, _, _, tgt, kind) in enumerate(insns):
        s = []
        if kind in ("seq", "call", "cond") and i + 1 < n:
            s.append(i + 1)
        if kind in ("jump", "cond") and tgt in labels:
            s.append(labels[tgt])
        succ.append(s)
    live_in = [0] * n
    live_out = [0] * n
    changed = True
    while changed:
        changed = False
        for i in range(n - 1, -1, -1):
            out = 0
            for j in succ[i]:
                out |= live_in[j]
            _, _, uses, defs, _, _ = insns[i]
            inn = uses | (out & ~defs)
            if out != live_out[i] or inn != live_in[i]:
                live_out[i], live_in[i] = out, inn
                changed = True
    return live_in, live_out


def functions(lines):
    """Yield (name, [(line_index, op, uses, defs, target, kind)], {label: insn_index})."""
    name, insns, labels = None, [], {}
    for idx, raw in enumerate(lines):
        s = raw.strip()
        m = FUNC.match(s)
        if m or s.startswith(".globl"):
            if name and insns:
                yield name, insns, labels
            name, insns, labels = (m.group(1) if m else None), [], {}
            continue
        if not s or s.startswith("//") or s.startswith("."):
            continue
        if s.endswith(":"):
            labels[s[:-1]] = len(insns)
            continue
        if name:
            insns.append((idx,) + parse(s))
    if name and insns:
        yield name, insns, labels


def rewrite(text, name, stats, problems, entry=None):
    lines = text.splitlines(keepends=True)
    stripped = [l.rstrip("\r\n") for l in lines]
    verdict = {}
    for fn, insns, labels in functions(stripped):
        sites = [k for k, ins in enumerate(insns) if ins[1] in ("axflag", "xaflag")]
        if not sites and entry is None:
            continue
        live_in, live_out = liveness(insns, labels)
        if entry is not None and live_in and live_in[0]:
            entry[fn] = live_in[0]
        for k in sites:
            op = insns[k][1]
            bad = live_out[k] & MASK[op]
            verdict[insns[k][0]] = (op, bad)
    out = []
    for i, line in enumerate(lines):
        m = SITE.match(stripped[i])
        if not m:
            out.append(line)
            continue
        indent, op = m.group(1), m.group(2).lower()
        op_v, bad = verdict.get(i, (op, -1))
        if bad == -1:
            stats[op + " outside-function"] += 1
            problems.append("%s:%d %s outside a _fn_ body" % (name, i + 1, op))
        elif bad:
            stats[op + " live"] += 1
            regs = [r for r, b in TRACK.items() if bad & b]
            problems.append("%s:%d %s live scratch x%s" % (name, i + 1, op, ",x".join(regs)))
        else:
            stats[op + " dead"] += 1
        seq = AXFLAG_SEQ if op == "axflag" else XAFLAG_SEQ
        out.append("%s// %s (FEAT_FlagM2) -> ARMv8.0\n" % (indent, op))
        out.extend("%s%s\n" % (indent, s) for s in seq)
    return "".join(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src")
    ap.add_argument("dst")
    ap.add_argument("--check-only", action="store_true")
    ap.add_argument("--entry-stats", action="store_true", help="also report functions with x7/x16/x17 live on entry")
    a = ap.parse_args()
    src, dst = Path(a.src), Path(a.dst)
    if not src.is_dir():
        sys.exit("no source dir: %s" % src)
    if src.resolve() == dst.resolve() or src.resolve().name == "lift":
        sys.exit("refusing to write into the source corpus")
    if not a.check_only:
        if dst.exists():
            sys.exit("output exists: %s" % dst)
        dst.mkdir(parents=True)
    stats, problems = Counter(), []
    entry = {} if a.entry_stats else None
    files = sorted(src.glob("code_*.s"))
    for p in files:
        text = p.read_text(encoding="utf-8")
        new = rewrite(text, p.name, stats, problems, entry)
        if not a.check_only:
            (dst / p.name).write_text(new, encoding="utf-8", newline="")
    for k, v in sorted(stats.items()):
        print("%-28s %d" % (k, v))
    print("chunks=%d sites=%d live=%d" % (len(files), sum(stats.values()), len(problems)))
    if entry is not None:
        for r, b in TRACK.items():
            fns = [f for f, m in entry.items() if m & b]
            print("entry-live x%s: %d functions %s" % (r, len(fns), " ".join(fns[:8])))
    for pr in problems[:20]:
        print("LIVE " + pr)
    if problems:
        sys.exit(1)


if __name__ == "__main__":
    main()
