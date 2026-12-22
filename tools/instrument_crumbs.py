#!/usr/bin/env python3
"""Insert numbered SD breadcrumbs into selected lifted functions (diagnostic builds only).

Usage:
  python tools/instrument_crumbs.py OUT_DIR FUNC [FUNC ...]
      [--corpus out/lift-elf] [--first-id 1] [--every 3] [--all]

For every FUNC (e.g. _fn_0x42310) the chunk out/lift-elf/code_NNN.s that defines it is
copied to OUT_DIR/code_NNN.s (several functions in one chunk share the copy) and, inside the
function body, this sequence is inserted before each instruction that can fault (anything but
plain register ALU ops) and at least every --every instructions (--all: before every one):

    stp  x0, x30, [sp, #-16]!
    movz w0, #ID
    bl   lift_crumb_asm        // saves x1-x18, v0-v31 and NZCV; records ID, sp, x16, x26
    ldp  x0, x30, [sp], #16

None of these touch NZCV, so flags live across the crumb are preserved; the helper restores
everything else.  OUT_DIR/crumbs.map.tsv maps ID -> chunk, line, function, the nearest x86
comment and the ARM instruction that follows the crumb.  The original corpus is not modified.
"""
import argparse
import os
import re
import sys

ALU = {
    'mov', 'movz', 'movk', 'movn', 'add', 'adds', 'sub', 'subs', 'and', 'ands', 'orr', 'orn',
    'eor', 'eon', 'bic', 'bics', 'lsl', 'lsr', 'asr', 'ror', 'cmp', 'cmn', 'tst', 'cset', 'csetm',
    'csel', 'csinc', 'csinv', 'csneg', 'cinc', 'cneg', 'bfi', 'bfxil', 'ubfx', 'sbfx', 'ubfiz',
    'sbfiz', 'uxtb', 'uxth', 'uxtw', 'sxtb', 'sxth', 'sxtw', 'mul', 'madd', 'msub', 'neg', 'negs',
    'mvn', 'adc', 'adcs', 'sbc', 'sbcs', 'clz', 'rev', 'rev16', 'rev32', 'rbit', 'extr',
    'umulh', 'smulh', 'umull', 'smull', 'ccmp', 'ccmn', 'adr', 'adrp', 'nop',
}
DEF_RE = re.compile(r'^(_fn_0x[0-9a-fA-F]+):\s*$')


def find_chunk(corpus, func):
    pat = func + ':'
    for name in sorted(os.listdir(corpus)):
        if not (name.startswith('code_') and name.endswith('.s')):
            continue
        with open(os.path.join(corpus, name), encoding='utf-8') as f:
            for line in f:
                if line.rstrip('\r\n') == pat:
                    return name
    return None


def is_insn(line):
    s = line.strip()
    if not s or s.startswith('//') or s.startswith('.') or s.endswith(':'):
        return None
    return s.split()[0].lower()


def instrument(lines, funcs, next_id, every, all_insns, chunk, rows):
    out = []
    cur = None
    since = every  # force a crumb on the first instruction of each function
    x86 = ''
    for no, line in enumerate(lines, 1):
        m = DEF_RE.match(line.rstrip('\r\n'))
        if m:
            cur = m.group(1) if m.group(1) in funcs else None
            since = every
            x86 = ''
        elif line.startswith('.globl '):
            cur = None
        if cur:
            s = line.strip()
            if s.startswith('// 0x'):
                x86 = s[3:]
            op = is_insn(line)
            if op:
                if all_insns or op not in ALU or since >= every:
                    if next_id > 0xFFFF:
                        sys.exit('more than 65535 crumbs')
                    out.append('    stp x0, x30, [sp, #-16]!\n')
                    out.append('    movz w0, #%d\n' % next_id)
                    out.append('    bl lift_crumb_asm\n')
                    out.append('    ldp x0, x30, [sp], #16\n')
                    rows.append((next_id, chunk, no, cur, x86, s))
                    next_id += 1
                    since = 0
                since += 1
            elif s.endswith(':'):
                since = every  # basic-block entry
        out.append(line)
    return out, next_id


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out_dir')
    ap.add_argument('funcs', nargs='+')
    ap.add_argument('--corpus', default='out/lift-elf')
    ap.add_argument('--first-id', type=int, default=1)
    ap.add_argument('--every', type=int, default=3)
    ap.add_argument('--all', action='store_true')
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    by_chunk = {}
    for fn in a.funcs:
        c = find_chunk(a.corpus, fn)
        if not c:
            sys.exit('not found: ' + fn)
        by_chunk.setdefault(c, set()).add(fn)
    rows = []
    nid = a.first_id
    for chunk in sorted(by_chunk):
        with open(os.path.join(a.corpus, chunk), encoding='utf-8', newline='') as f:
            lines = f.readlines()
        out, nid = instrument(lines, by_chunk[chunk], nid, a.every, a.all, chunk, rows)
        with open(os.path.join(a.out_dir, chunk), 'w', encoding='utf-8', newline='') as f:
            f.writelines(out)
    with open(os.path.join(a.out_dir, 'crumbs.map.tsv'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('id\tchunk\tline\tfunc\tx86\tarm\n')
        for r in rows:
            f.write('%d\t%s\t%d\t%s\t%s\t%s\n' % r)
    for chunk, fns in sorted(by_chunk.items()):
        print('%s: %s' % (chunk, ' '.join(sorted(fns))))
    print('crumbs: %d (ids %d..%d)' % (len(rows), a.first_id, nid - 1))


if __name__ == '__main__':
    main()
