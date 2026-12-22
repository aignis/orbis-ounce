#!/usr/bin/env python3
"""Compact, reproducible analyzer for console runs (no build, no deps).

Reads one run folder (or two: control + B) and reports, for the benchmark
window, ms/publication, p99, 1% low and frames over 50 ms; when a CpProf
profile exists it also lists the top-20 scopes in us/draw. With two runs it
compares B against control in the same window.

Window: scene-mark.json marker.timestamp_ns (ms) + off-autobench.jsonl DONE
elapsed_ms (fallback MARK duration_ms, else 100000). Override with
--start-ms/--duration-ms.

ms/pub: PROFILE valid=1 samples (terminal.log first, else t8-telemetry.log):
frames and F_ns are linearly interpolated at window start/end, then
ms/pub = dF_ns / dFrames.

p99 / 1% low / >50 ms: slow-frames.jsonl (all frames with total_ms > 50) in
the same frame range. k = ceil(1% of window frames); p99 = k-th slowest frame,
1% low = mean of the k slowest.

top20: r0-cp-top20.json (schema 1) top20[] entries, us_per_draw per scope.
"""
import argparse
import json
import math
import re
import statistics
import sys
from pathlib import Path


def _num(line, key):
    m = re.search(r'(?:^|\s)' + re.escape(key) + r'=(-?\d+(?:\.\d+)?)', line)
    return float(m.group(1)) if m else None


def read_profiles(run):
    """PROFILE valid=1 samples from terminal.log, else t8-telemetry.log."""
    for name in ('terminal.log', 't8-telemetry.log'):
        p = run / name
        if not p.is_file():
            continue
        rows = []
        for line in p.read_text(errors='replace').splitlines():
            if 'PROFILE valid=1' not in line:
                continue
            tick = _num(line, 'tick')
            frames = _num(line, 'frames')
            f_ns = _num(line, 'F_ns')
            if tick is None or frames is None or f_ns is None:
                continue
            rows.append(dict(tick=int(tick), frames=int(frames), f_ns=int(f_ns)))
        if rows:
            rows.sort(key=lambda r: r['tick'])
            return name, rows
    return None, []


def interp(series, tick, key):
    if not series:
        return None
    if tick <= series[0]['tick']:
        return series[0][key]
    for a, b in zip(series, series[1:]):
        if a['tick'] <= tick <= b['tick']:
            if b['tick'] == a['tick']:
                return a[key]
            f = (tick - a['tick']) / (b['tick'] - a['tick'])
            return a[key] + f * (b[key] - a[key])
    return series[-1][key]


def resolve_window(run, args):
    src = []
    start = args.start_ms
    if start is None:
        try:
            mark = json.loads((run / 'scene-mark.json').read_text())
            start = mark['marker']['timestamp_ns'] / 1e6
            src.append('scene-mark.json')
        except (OSError, ValueError, KeyError, TypeError):
            return None, None, src
    dur = args.duration_ms
    if dur is None:
        dur = 100000
        p = run / 'off-autobench.jsonl'
        if p.is_file():
            for line in p.read_text(errors='replace').splitlines():
                try:
                    d = json.loads(line)
                except ValueError:
                    continue
                if d.get('event') == 'DONE' and isinstance(d.get('elapsed_ms'), (int, float)):
                    dur = d['elapsed_ms']
            src.append('off-autobench.jsonl')
        if dur == 100000:
            try:
                mark = json.loads((run / 'scene-mark.json').read_text())
                dur = (mark.get('duration_ms') or dur)
            except (OSError, ValueError):
                pass
    return start, dur, src


def window_metrics(run, args):
    name, series = read_profiles(run)
    start, dur, wsrc = resolve_window(run, args)
    out = dict(profiles_source=name, profile_samples=len(series),
               window_start_ms=start, window_duration_ms=dur, window_source='+'.join(wsrc) or None)
    if start is None or not series:
        out.update(note='no window or no PROFILE samples', ms_pub=None)
        return out
    end = start + dur
    f0 = interp(series, start, 'frames')
    f1 = interp(series, end, 'frames')
    n0 = interp(series, start, 'f_ns')
    n1 = interp(series, end, 'f_ns')
    out.update(frame_start=int(round(f0)), frame_end=int(round(f1)),
               frame_start_exact=f0, frame_end_exact=f1)
    frames = f1 - f0
    if frames <= 0 or n1 <= n0:
        out.update(note='empty window', frames=0, ms_pub=None)
        return out
    ms_pub = (n1 - n0) / 1e6 / frames
    out.update(frames=int(round(frames)), ms_pub=round(ms_pub, 3),
               fps=round(1000.0 / ms_pub, 2),
               r_ns_delta=int(n1 - n0), f_ns_delta=int(n1 - n0))
    return out


def slow_stats(run, win):
    if 'frame_start_exact' not in win:
        return dict(slow_source=None, frames_over_50=None, p99_ms=None, low1_ms=None)
    lo = int(math.ceil(win['frame_start_exact']))
    hi = int(math.floor(win['frame_end_exact']))
    win['frames'] = hi - lo + 1
    win['frame_start'], win['frame_end'] = lo, hi
    p = run / 'slow-frames.jsonl'
    if not p.is_file():
        return dict(slow_source=None, frames_over_50=None, p99_ms=None, low1_ms=None)
    rows = []
    for line in p.read_text(errors='replace').splitlines():
        try:
            rows.append(json.loads(line))
        except ValueError:
            pass
    slow = [r['total_ms'] for r in rows
            if isinstance(r.get('frame'), int) and lo <= r['frame'] <= hi
            and isinstance(r.get('total_ms'), (int, float)) and r['total_ms'] > 50]
    desc = sorted(slow, reverse=True)
    k = max(1, math.ceil(win['frames'] * 0.01))
    return dict(slow_source='slow-frames.jsonl', frames_over_50=len(slow),
                p99_ms=round(desc[k - 1], 2) if len(desc) >= k else None,
                low1_ms=round(sum(desc[:k]) / k, 2) if len(desc) >= k else None,
                low1_frames=k)


def pct(sorted_vals, q):
    if not sorted_vals:
        return None
    i = max(0, min(len(sorted_vals) - 1, math.ceil(q * len(sorted_vals)) - 1))
    return sorted_vals[i]


def present_stats(run):
    p = run / 'present-waits.jsonl'
    if not p.is_file():
        return None
    vals, overflow, failed, records = [], 0, 0, 0
    for line in p.read_text(errors='replace').splitlines():
        try:
            d = json.loads(line)
        except ValueError:
            continue
        if 'frame' not in d or 'present_ns' not in d:
            continue
        records += 1
        vals.append(d['present_ns'] / 1e6)
        overflow += int(d.get('ticket_overflow', 0) or 0)
        failed += 1 if d.get('result', 0) not in (0, None) else 0
    if not vals:
        return dict(records=0)
    s = sorted(vals)
    return dict(records=records, mean_ms=round(sum(vals) / len(vals), 2),
                p99_ms=round(pct(s, 0.99), 2), max_ms=round(s[-1], 2),
                ticket_overflow=overflow, failed=failed)


def cp_profile(run):
    p = run / 'r0-cp-top20.json'
    if not p.is_file():
        return None
    try:
        d = json.loads(p.read_text())
    except ValueError:
        return None
    top = d.get('top20') or []
    return dict(draws=d.get('draws'), dispatches=d.get('dispatches'),
                submits=d.get('submits'), overflow=d.get('overflow'),
                unmatched=d.get('unmatched'), total_us_per_draw=d.get('total_us_per_draw'),
                top=top)


def label_of(run):
    try:
        m = json.loads((run / 'scene-mark.json').read_text())
        return '%s/%s' % (m.get('build', '?')[:8], m.get('run', '?')[:8])
    except (OSError, ValueError):
        return run.name[:16]


def slow_stage_stats(run):
    p = run / 'slow-frames.jsonl'
    if not p.is_file():
        return None
    fields = (
        ('main_cpu_ns', 'main_cpu'),
        ('cp_cpu_ns', 'cp_cpu'),
        ('scan_ns', 'scan'),
        ('gpu_ns', 'gpu'),
        ('present_ns', 'present_ns'),
        ('ticket_wait_ns', 'ticket_wait_ns'),
    )
    buckets = {k: [] for _, k in fields}
    count = 0
    for line in p.read_text(errors='replace').splitlines():
        try:
            d = json.loads(line)
        except ValueError:
            continue
        if not isinstance(d.get('frame'), int):
            continue
        count += 1
        for src_k, dst_k in fields:
            v = d.get(src_k)
            if isinstance(v, (int, float)):
                buckets[dst_k].append(v / 1e6)
    if not count:
        return None
    out = {'count': count}
    for _, dst_k in fields:
        vals = buckets[dst_k]
        if vals:
            out[dst_k] = {
                'mean': round(statistics.mean(vals), 2),
                'median': round(statistics.median(vals), 2),
            }
    return out


def analyze(run, args):
    win = window_metrics(run, args)
    slow = slow_stats(run, win)
    out = dict(label=label_of(run), path=str(run))
    out.update(win)
    out.update(slow)
    out['slow_stages'] = slow_stage_stats(run)
    out['present'] = present_stats(run)
    out['cp'] = cp_profile(run)
    return out


def fmt(v, nd=2, suffix=''):
    if v is None:
        return 'n/a'
    return ('%.*f%s' % (nd, v, suffix)) if isinstance(v, float) else ('%s%s' % (v, suffix))


def print_run(r):
    print('RUN %s  %s' % (r['label'], r['path']))
    if r.get('window_start_ms') is not None:
        print(' window %.0f..%.0f ms (%s) dur=%s ms  profiles=%s samples=%s' % (
            r['window_start_ms'], r['window_start_ms'] + r['window_duration_ms'],
            r['window_source'], fmt(r['window_duration_ms'], 0), r['profiles_source'],
            r['profile_samples']))
    print(' pub frames=%s  ms/pub=%s  fps=%s' % (
        fmt(r.get('frames')), fmt(r.get('ms_pub'), 3), fmt(r.get('fps'))))
    print(' p99=%s ms  1%% low=%s ms  >50ms=%s/%s  (%s)' % (
        fmt(r.get('p99_ms')), fmt(r.get('low1_ms')), fmt(r.get('frames_over_50')),
        fmt(r.get('frames')), r.get('slow_source') or 'no slow-frames'))
    pr = r.get('present')
    if pr:
        if pr.get('records'):
            print(' present n=%s mean=%s ms p99=%s ms max=%s ms overflow=%s failed=%s' % (
                pr['records'], fmt(pr['mean_ms']), fmt(pr['p99_ms']), fmt(pr['max_ms']),
                pr['ticket_overflow'], pr['failed']))
        else:
            print(' present no records')
    cp = r.get('cp')
    if cp:
        print(' cp-top20 draws=%s dispatches=%s submits=%s overflow=%s unmatched=%s  total_us/draw=%s' % (
            cp['draws'], cp['dispatches'], cp['submits'], cp['overflow'], cp['unmatched'],
            fmt(cp['total_us_per_draw'], 3)))
        for e in cp['top'][:20]:
            print('  %2s %-52s %10s us/draw  calls=%-8s pct=%s%%' % (
                e.get('rank'), (e.get('name') or '')[:52], fmt(e.get('us_per_draw'), 3),
                e.get('calls'), fmt(e.get('pct_self'))))
    if r.get('note'):
        print(' note', r['note'])


METRICS = (('ms_pub', 'ms/pub', 3), ('fps', 'fps', 2), ('p99_ms', 'p99 ms', 2),
           ('low1_ms', '1% low ms', 2), ('frames_over_50', '>50ms frames', 0))


STAGES = (
    ('main_cpu', 'main_cpu ms (m/med)'),
    ('cp_cpu', 'cp_cpu ms (m/med)'),
    ('scan', 'scan ms (m/med)'),
    ('gpu', 'gpu ms (m/med)'),
    ('present_ns', 'present_ns (m/med)'),
    ('ticket_wait_ns', 'ticket_wait (m/med)'),
)


def _fmt_pair(st):
    if not st:
        return 'n/a'
    return '%6.2f/%6.2f' % (st['mean'], st['median'])


def _fmt_pair_delta(sc, sb):
    if not sc or not sb:
        return 'n/a'
    return '%+6.2f/%+6.2f' % (sb['mean'] - sc['mean'], sb['median'] - sc['median'])


def print_compare(ctrl, b):
    print('COMPARE %s vs %s' % (b['label'], ctrl['label']))
    print(' %-20s %14s %14s %18s' % ('metric', 'control', 'B', 'delta'))
    for key, name, nd in METRICS:
        c, v = ctrl.get(key), b.get(key)
        if c is None or v is None:
            print(' %-20s %14s %14s %18s' % (name, fmt(c, nd), fmt(v, nd), 'n/a'))
            continue
        d = v - c
        pct = 100.0 * d / c if c else float('nan')
        print(' %-20s %14.*f %14.*f %+9.*f (%+.2f%%)' % (name, nd, c, nd, v, nd, d, pct))
    sc_all, sb_all = ctrl.get('slow_stages') or {}, b.get('slow_stages') or {}
    for key, label in STAGES:
        sc, sb = sc_all.get(key), sb_all.get(key)
        print(' %-20s %14s %14s %18s' % (label, _fmt_pair(sc), _fmt_pair(sb), _fmt_pair_delta(sc, sb)))


def main():
    ap = argparse.ArgumentParser(description='Console run analyzer (no build)')
    ap.add_argument('runs', nargs='+', type=Path, help='run folder, or control then B')
    ap.add_argument('--start-ms', type=float, default=None, help='window start (uptime ms)')
    ap.add_argument('--duration-ms', type=float, default=None, help='window duration (ms)')
    ap.add_argument('--json', action='store_true', help='machine-readable output')
    ap.add_argument('-v', '--verbose', action='store_true', help='print per-run details when comparing')
    a = ap.parse_args()
    if len(a.runs) > 2:
        ap.error('at most two runs (control, B)')
    results = [analyze(p, a) for p in a.runs]
    if a.json:
        doc = dict(runs=results)
        if len(results) == 2:
            doc['compare'] = dict(control=results[0]['label'], b=results[1]['label'],
                                  metrics={k: (results[1].get(k), results[0].get(k))
                                           for k, _, _ in METRICS})
        print(json.dumps(doc, indent=2))
        return
    if len(results) == 1 or a.verbose:
        for r in results:
            print_run(r)
            print()
    if len(results) == 2:
        print_compare(results[0], results[1])


if __name__ == '__main__':
    sys.exit(main())
