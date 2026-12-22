#!/usr/bin/env python3
"""Print the last crumbs of a runtime-lift-c42 run, resolved against crumbs.map.tsv.

Usage: python tools/read_crumbs.py runtime-lift-c42.c42.txt out/wt-c42/out/c42/crumbs.map.tsv [N]
The .c42.txt file is a ring of fixed 96-byte lines; the highest seq is the last crumb that ran.
id 65535 = armed (after strstr rsi=0x1cf74cb), id 0 = indirect dispatch (x16 = guest block).
"""
import sys


def main():
    log, mp = sys.argv[1], sys.argv[2]
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    names = {}
    with open(mp, encoding='utf-8') as f:
        next(f)
        for line in f:
            p = line.rstrip('\n').split('\t')
            names[int(p[0])] = '%s %s:%s | %s | %s' % (p[3], p[1], p[2], p[4], p[5])
    names[0] = 'DISPATCH (x16 = guest block)'
    names[65535] = 'ARMED'
    rows = []
    with open(log, 'rb') as f:
        data = f.read()
    for i in range(0, len(data) - 95, 96):
        rec = data[i:i + 96].decode('ascii', 'replace').strip()
        if not rec or not rec[0].isdigit():
            continue
        parts = rec.split()
        try:
            seq = int(parts[0])
            cid = int(parts[1].split('=')[1])
        except (IndexError, ValueError):
            continue
        rows.append((seq, cid, rec))
    rows.sort()
    for seq, cid, rec in rows[-n:]:
        print('%s  <- %s' % (rec, names.get(cid, '?')))
    print('records=%d last_seq=%s' % (len(rows), rows[-1][0] if rows else '-'))


if __name__ == '__main__':
    main()
