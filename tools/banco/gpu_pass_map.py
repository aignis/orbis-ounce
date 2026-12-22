#!/usr/bin/env python3
"""Resumen de [GPU_PASS_MAP], [PASS_MAP_TOP] y [L2_PASS_TIMING] en t8-telemetry.log (T4939/T4971, L4).

[GPU_PASS_MAP] final=0 frame= submit= pass= rt_fmt= ds_fmt= w= h= draws= t0_ns= t1_ns= [cp_ns= queries=]
(una por pase; cp_ns/queries opcionales, defecto 0). Huecos/span se calculan DENTRO de cada frame
(los frames muestreados 60,180,... no suman el hueco entre frames); *_per_frame = media por frame.
[PASS_MAP_TOP] ... frame= by= rank= ... passes= draws= queries= cp_ns= gpu_ns= : se resume el ultimo frame.
[L2_PASS_TIMING] ... match= nomatch= hooks=(..) per_sub=(..) dt_*_us=(n:,avg:,..): se resume la ultima linea.
Uso: gpu_pass_map.py t8-telemetry.log [--top N] [--json]
"""
import re, sys, json, argparse
from collections import defaultdict

LINE = re.compile(r'\[GPU_PASS_MAP\]\s+(.*)')
TOP = re.compile(r'\[PASS_MAP_TOP\]\s+(.*)')
L2 = re.compile(r'\[L2_PASS_TIMING\]\s+(.*)')
KV = re.compile(r'(\w+)=(\([^)]*\)|\S+)')
KEYS = ('frame', 'submit', 'pass', 'rt_fmt', 'ds_fmt', 'w', 'h', 'draws', 't0_ns', 't1_ns')
OPT = ('cp_ns', 'queries')
TOPKEYS = ('frame', 'rank', 'rt_fmt', 'ds_fmt', 'w', 'h', 'passes', 'draws', 'queries', 'cp_ns', 'gpu_ns')


def parse(lines):
    out = []
    for ln in lines:
        m = LINE.search(ln)
        if not m:
            continue
        kv = dict(p.split('=', 1) for p in m.group(1).split() if '=' in p)
        try:
            r = {k: int(kv[k]) for k in KEYS}
            for k in OPT:
                try:
                    r[k] = int(kv.get(k, 0))
                except ValueError:
                    r[k] = 0
            out.append(r)
        except (KeyError, ValueError):
            continue
    return out


def _tuple(v):
    d = {}
    for p in v.strip('()').split(','):
        if ':' in p:
            k, x = p.split(':', 1)
            d[k] = x
    return d


def parse_extra(lines):
    """{'top_frame', 'top': {by: [filas rank]}, 'l2': dict|None} del ultimo frame / ultima linea."""
    tops, l2 = [], None
    for ln in lines:
        m = TOP.search(ln)
        if m:
            kv = dict(KV.findall(m.group(1)))
            try:
                t = {k: int(kv[k]) for k in TOPKEYS}
                t['by'] = kv['by']
                tops.append(t)
            except (KeyError, ValueError):
                pass
            continue
        m = L2.search(ln)
        if m:
            kv = dict(KV.findall(m.group(1)))
            if 'match' in kv and 'nomatch' in kv:
                l2 = kv
    res = {'top': {}, 'l2': None}
    if tops:
        last = max(t['frame'] for t in tops)
        res['top_frame'] = last
        for t in tops:
            if t['frame'] == last:
                res['top'].setdefault(t['by'], []).append(t)
        for v in res['top'].values():
            v.sort(key=lambda t: t['rank'])
    if l2:
        def avg(k):
            try:
                return int(_tuple(l2.get(k, '()')).get('avg', 0))
            except ValueError:
                return 0
        try:
            res['l2'] = {'match': int(l2['match']), 'nomatch': int(l2['nomatch']),
                         'hooks': l2.get('hooks', ''), 'per_sub': l2.get('per_sub', ''),
                         'dt_first_us': avg('dt_first_close_us'), 'dt_mid_us': avg('dt_mid_close_us'),
                         'dt_last_us': avg('dt_last_end_us')}
        except ValueError:
            pass
    return res


def _frame_stats(rows):
    rows = sorted(rows, key=lambda r: (r['t0_ns'], r['t1_ns']))
    work = sum(max(0, r['t1_ns'] - r['t0_ns']) for r in rows)
    gaps = sum(max(0, rows[i]['t0_ns'] - rows[i - 1]['t1_ns']) for i in range(1, len(rows)))
    return work, gaps, rows[-1]['t1_ns'] - rows[0]['t0_ns']


def summarize(rows, top=10):
    if not rows:
        return {'passes': 0}
    byf = defaultdict(list)
    for r in rows:
        byf[r['frame']].append(r)
    work = gaps = span = 0
    for fr in byf.values():
        w, gp, sp = _frame_stats(fr)
        work += w; gaps += gp; span += sp
    n = len(byf)
    g = defaultdict(lambda: [0, 0, 0, 0, 0])
    for r in rows:
        a = g[(r['rt_fmt'], r['ds_fmt'], r['w'], r['h'])]
        a[0] += 1; a[1] += r['draws']; a[2] += max(0, r['t1_ns'] - r['t0_ns'])
        a[3] += r.get('cp_ns', 0); a[4] += r.get('queries', 0)
    tops = sorted(g.items(), key=lambda kv: -kv[1][2])[:top]
    return {
        'passes': len(rows), 'frames': n,
        'work_ns': work, 'gaps_ns': gaps, 'span_ns': span,
        'work_ns_per_frame': work / n, 'gaps_ns_per_frame': gaps / n, 'span_ns_per_frame': span / n,
        'top': [{'rt_fmt': k[0], 'ds_fmt': k[1], 'w': k[2], 'h': k[3],
                 'passes': v[0], 'draws': v[1], 'work_ns': v[2], 'cp_ns': v[3], 'queries': v[4],
                 'pct_work': 100.0 * v[2] / work if work else 0.0} for k, v in tops],
    }


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('log'); ap.add_argument('--top', type=int, default=10)
    ap.add_argument('--json', action='store_true')
    a = ap.parse_args(argv)
    with open(a.log, errors='replace') as f:
        lines = f.readlines()
    s = summarize(parse(lines), a.top)
    x = parse_extra(lines)
    s['pass_map_top'] = x['top']; s['pass_map_top_frame'] = x.get('top_frame'); s['l2'] = x['l2']
    if a.json:
        print(json.dumps(s, indent=1)); return 0
    if not s['passes']:
        print('sin lineas [GPU_PASS_MAP]'); return 1
    print(f"pases={s['passes']} frames={s['frames']} trabajo={s['work_ns']/1e6:.3f}ms "
          f"huecos={s['gaps_ns']/1e6:.3f}ms span={s['span_ns']/1e6:.3f}ms "
          f"(por frame: trabajo={s['work_ns_per_frame']/1e6:.3f} huecos={s['gaps_ns_per_frame']/1e6:.3f} "
          f"span={s['span_ns_per_frame']/1e6:.3f} ms)")
    for t in s['top']:
        print(f"  rt={t['rt_fmt']} ds={t['ds_fmt']} {t['w']}x{t['h']} pases={t['passes']} "
              f"draws={t['draws']} {t['work_ns']/1e6:.3f}ms ({t['pct_work']:.1f}%) "
              f"cp={t['cp_ns']/1e6:.3f}ms q={t['queries']}")
    for by, rows in s['pass_map_top'].items():
        print(f"PASS_MAP_TOP frame={s['pass_map_top_frame']} by={by}")
        for t in rows[:a.top]:
            print(f"  #{t['rank']} rt={t['rt_fmt']} ds={t['ds_fmt']} {t['w']}x{t['h']} passes={t['passes']} "
                  f"draws={t['draws']} q={t['queries']} cp={t['cp_ns']/1e6:.3f}ms gpu={t['gpu_ns']/1e6:.3f}ms")
    l = s['l2']
    if l:
        print(f"L2_PASS_TIMING match={l['match']} nomatch={l['nomatch']} hooks={l['hooks']} "
              f"per_sub={l['per_sub']} dt_first/mid/last_us={l['dt_first_us']}/{l['dt_mid_us']}/{l['dt_last_us']}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
