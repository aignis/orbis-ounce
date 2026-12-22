#!/usr/bin/env python3
"""For every DISPATCH in a frame.me1cap, print COMPUTE_USER_DATA_0..13 and decode them.

    python -I tools/cap_compute_vsharp.py frame.me1cap

Layout seen in ME1 (verified against capture): ud0..7 = two V# (4 dw each) or one T# (8 dw),
ud8..11 = V#, ud12/13 = 64-bit pointer to a table of V# (4 dw) in guest memory.
Validity: base+stride*num_records fits in a captured range and first bytes are non-zero.
"""
import mmap, struct, sys

def main(path):
    f = open(path, 'rb')
    m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    _, _, ver, nsub, nr, _ = struct.unpack_from('<6I', m, 0)
    subs = [struct.unpack_from('<4Q', m, 24 + 32 * i) for i in range(nsub)]
    off = 24 + 32 * nsub
    ranges = []
    for _ in range(nr):
        a, s = struct.unpack_from('<2Q', m, off); off += 16
        ranges.append((a, s, off)); off += s
    print(f'nsub={nsub} nrange={nr} filesize={len(m)} expected={off}')

    def cap_end(addr):
        for a, s, o in ranges:
            if a <= addr < a + s:
                return min(a + s, a + (len(m) - o))   # truncated tail excluded
        return None

    def rd(addr, n):
        e = cap_end(addr)
        if e is None or addr + n > e: return None
        for a, s, o in ranges:
            if a <= addr < a + s: return m[o + addr - a:o + addr - a + n]

    def vsharp(w):
        base = w[0] | ((w[1] & 0xfff) << 32)
        stride = (w[1] >> 16) & 0x3fff
        num = w[2]
        size = (num if stride == 0 else num * stride)
        e = cap_end(base)
        ok = e is not None and base + size <= e
        data = rd(base, 16) if e is not None else None
        nz = bool(data and any(data))
        return base, stride, num, size, ok, nz

    def tsharp(w):
        base = (w[0] | ((w[1] & 0xff) << 32)) << 8
        wd = (w[2] & 0x3fff) + 1; ht = ((w[2] >> 14) & 0x3fff) + 1
        return base, wd, ht

    def fmt_v(w):
        b, st, n, sz, ok, nz = vsharp(w)
        return f'V# base={b:#x} stride={st} num={n:#x} bytes={sz:#x} w3={w[3]:#010x} in_cap={ok} nonzero={nz}'

    for si, (da, ds, ca, cs) in enumerate(subs):
        raw = rd(da, ds)
        w = struct.unpack(f'<{len(raw)//4}I', raw)
        ud = {}; n = 0; i = 0
        while i < len(w):
            h = w[i]
            if h >> 30 != 3: i += 1; continue
            op = (h >> 8) & 0xff; cnt = ((h >> 16) & 0x3fff) + 1
            b = w[i+1:i+1+cnt]
            if op == 0x76 and b:
                for k, v in enumerate(b[1:]): ud[(b[0] & 0xffff) + k] = v
            elif op in (0x15, 0x16):
                n += 1
                u = [ud.get(0x240 + k, 0) for k in range(14)]
                tbl = u[12] | (u[13] << 32)
                print(f'dispatch #{n} dims={b[:3]} pgm={ud.get(0x20c,0):#x}00 ud12/13 table={tbl:#x}')
                tw = rd(tbl, 0x30) if tbl else None
                if u[3] >> 28 in (0x9, 0xd) or (u[3] >> 30) == 2 or u[1] & 0xc0000000:
                    pass
                # ud0..7: T# if resolution matches dims, else two V#
                t = tsharp(u[:8]); wd, ht = t[1], t[2]
                if (wd, ht) != (1, 1) and wd % 8 == 0 and (u[2] & 0x3fff) != 0 and ((u[2] >> 14) & 0x3fff) and u[3] >> 28 in (0x9,):
                    print(f'  ud0-7 T# base={t[0]:#x} {wd}x{ht} live w1={u[1]:#x}')
                    if tw: 
                        tt = struct.unpack('<8I', rd(tbl, 32)); print(f'  table[0..7] T# base={tsharp(tt)[0]:#x} {tsharp(tt)[1]}x{tsharp(tt)[2]} w1={tt[1]:#x}')
                else:
                    print('  ud0-3 ' + fmt_v(u[0:4])); print('  ud4-7 ' + fmt_v(u[4:8]))
                print('  ud8-11 ' + fmt_v(u[8:12]))
                if tw is None: print('  table not captured')
                else:
                    for k in range(0, 0x30, 16):
                        q = struct.unpack('<4I', rd(tbl + k, 16)); print(f'  tbl+{k:#x} ' + fmt_v(q))
            i += 1 + cnt
        print(f'dispatches={n}')

main(sys.argv[1])
