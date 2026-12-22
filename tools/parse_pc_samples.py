#!/usr/bin/env python3
"""Parse pc-samples.bin (ME1P) against switch-nx2.elf and report top _fn_0x... and C functions."""
import argparse
from bisect import bisect_right
from collections import Counter
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess

HEADER_FMT = '<4sIIIQQ'
HEADER_SIZE = struct.calcsize(HEADER_FMT)
RECORD_FORMATS = {
    1: struct.Struct('<QQiI'),
    2: struct.Struct('<QQiIQ'),
    3: struct.Struct('<QQiIQQB7x'),
}
WW_SYMBOL = 'svcWaitProcessWideKeyAtomic'
CP_WAIT_SYMBOLS = {WW_SYMBOL, 'svcWaitSynchronization', 'svcSleepThread'}
CP_TOP = 25
WAIT_SITES = {0: 'other', 1: 'equeue', 2: 'videoout'}
CALLER_TARGETS = {
    'mutexLock', 'mutexUnlock', '_recomp_guest_context_v2',
    WW_SYMBOL, '_recomp_call_shim',
}
ANCHOR_SYMBOL = 'lift_session_start'
_LOC_RE = re.compile(r'^L(_fn_0x[0-9a-fA-F]+)_loc_.*$')
_MAPPING_EXACT = {'$x', '$d', '$a', '$t'}
_MAPPING_PREFIX = ('$x.', '$d.', '$a.', '$t.')
_HEX_KV_RE = re.compile(r'\b(anchor|pc|lr)=0x([0-9a-fA-F]+)')


def _is_mapping_symbol(name: str) -> bool:
    return name in _MAPPING_EXACT or name.startswith(_MAPPING_PREFIX)


def normalize_symbol(name: str) -> str:
    m = _LOC_RE.match(name)
    return m.group(1) if m else name


def _read_cstr(blob: bytes, off: int) -> str:
    if off < 0 or off >= len(blob):
        return ''
    end = blob.find(b'\x00', off)
    if end < 0:
        end = len(blob)
    return blob[off:end].decode('utf-8', errors='replace')


def _load_symbols_elf64(elf_path: Path):
    """Read ELF64 .symtab once and return (anchor_addr, sorted [(addr, size, name)])."""
    with elf_path.open('rb') as f:
        ehdr = f.read(64)
        if len(ehdr) < 64 or ehdr[:4] != b'\x7fELF' or ehdr[4] != 2 or ehdr[5] != 1:
            return None, None
        e_shoff, = struct.unpack_from('<Q', ehdr, 40)
        e_shentsize, e_shnum = struct.unpack_from('<HH', ehdr, 58)
        if not e_shoff or not e_shnum or e_shentsize < 64:
            return None, None
        f.seek(e_shoff)
        sh_raw = f.read(e_shentsize * e_shnum)
        sections = [struct.unpack_from('<IIQQQQIIQQ', sh_raw, i * e_shentsize) for i in range(e_shnum)]
        symtab = next((s for s in sections if s[1] == 2), None)  # SHT_SYMTAB = 2
        if symtab is None:
            return None, None
        _, _, _, _, sh_off, sh_size, sh_link, _, _, sh_entsize = symtab
        if sh_link >= len(sections) or sh_entsize < 24:
            return None, None
        str_off, str_size = sections[sh_link][4], sections[sh_link][5]
        f.seek(str_off)
        strtab = f.read(str_size)
        f.seek(sh_off)
        symraw = f.read(sh_size)

    anchor = None
    funcs = []
    count = len(symraw) // sh_entsize
    for i in range(count):
        st_name, st_info, _, st_shndx, st_value, st_size = struct.unpack_from('<IBBHQQ', symraw, i * sh_entsize)
        if st_shndx == 0 or st_value == 0:
            continue
        name = _read_cstr(strtab, st_name)
        if not name or _is_mapping_symbol(name):
            continue
        if name == ANCHOR_SYMBOL:
            anchor = st_value
        stype = st_info & 0xF
        if stype in (0, 2):  # STT_NOTYPE or STT_FUNC
            funcs.append((st_value, st_size, name))

    if not funcs:
        return anchor, None
    funcs.sort(key=lambda item: (item[0], -item[1], item[2]))
    return anchor, funcs


def _load_symbols_nm(elf_path: Path):
    """Fallback symbol loader using nm -n --defined-only."""
    nm_bin = shutil.which('aarch64-none-elf-nm') or shutil.which('nm')
    if nm_bin:
        cmd = [nm_bin, '-n', '--defined-only', str(elf_path)]
    else:
        cmd = ['wsl', '-d', 'Ubuntu', '--', '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm',
               '-n', '--defined-only', str(elf_path)]
    out = subprocess.check_output(cmd, text=True)
    anchor = None
    funcs = []
    for line in out.splitlines():
        parts = line.split(None, 2)
        if len(parts) != 3:
            continue
        addr = int(parts[0], 16)
        sym_type, name = parts[1], parts[2]
        if not name or _is_mapping_symbol(name):
            continue
        if name == ANCHOR_SYMBOL:
            anchor = addr
        if sym_type in ('t', 'T', 'w', 'W'):
            funcs.append((addr, 0, name))
    funcs.sort(key=lambda item: (item[0], item[2]))
    return anchor, funcs


def load_symbols(elf_path: Path):
    anchor, funcs = _load_symbols_elf64(elf_path)
    if funcs is None:
        anchor, funcs = _load_symbols_nm(elf_path)
    if anchor is None:
        raise RuntimeError(f'{ANCHOR_SYMBOL} not found in {elf_path}')
    addrs = [item[0] for item in funcs]
    return anchor, addrs, funcs


def resolve_pc(link_pc: int, addrs, funcs) -> str:
    idx = bisect_right(addrs, link_pc) - 1
    if idx < 0:
        return f'<unmapped:0x{link_pc:x}>'
    addr, size, name = funcs[idx]
    if size > 0 and link_pc >= addr + size:
        for j in range(idx - 1, max(-1, idx - 8), -1):
            a2, s2, n2 = funcs[j]
            if s2 > 0 and a2 <= link_pc < a2 + s2:
                return normalize_symbol(n2)
        return f'<unmapped:0x{link_pc:x}>'
    if size == 0 and link_pc - addr > 0x40000:
        return f'<unmapped:0x{link_pc:x}>'
    return normalize_symbol(name)


def parse_samples(bin_path: Path):
    raw = bin_path.read_bytes()
    if len(raw) < HEADER_SIZE:
        raise ValueError(f'{bin_path} too small ({len(raw)} bytes)')
    magic, version, rec_size, flags, anchor_addr, sample_count = struct.unpack_from(HEADER_FMT, raw, 0)
    if magic != b'ME1P':
        raise ValueError(f'bad magic {magic!r} (expected b"ME1P")')
    record = RECORD_FORMATS.get(version)
    if record is None or rec_size != record.size:
        raise ValueError(f'unsupported ME1P version={version} record_size={rec_size}')
    sample_count = min(sample_count, (len(raw) - HEADER_SIZE) // rec_size)
    records = [record.unpack_from(raw, HEADER_SIZE + i * rec_size)
               for i in range(sample_count)]
    return dict(version=version, flags=flags, anchor_addr=anchor_addr,
                sample_count=sample_count, records=records)


def summarize_slot(counts: Counter, top_n: int):
    total = sum(counts.values())
    lifted = [(n, c) for n, c in counts.most_common() if n.startswith('_fn_0x')]
    c_syms = [(n, c) for n, c in counts.most_common() if not n.startswith('_fn_0x') and not n.startswith('<unmapped')]
    unmapped = sum(c for n, c in counts.items() if n.startswith('<unmapped'))
    return {
        'total': total,
        'unmapped': unmapped,
        'top_lifted': lifted[:top_n],
        'top_c': c_syms[:top_n],
    }


def symbolize_watchdog_log(log_path: Path, elf_anchor: int, addrs, funcs):
    """Symbolize PC and LR addresses in watchdog-threads.log."""
    slide = 0
    dumps = []
    current = None
    print(f"\n== watchdog-log: {log_path} ==")
    for raw_line in log_path.read_text(encoding='utf-8', errors='replace').splitlines():
        line = raw_line.strip()
        if not line:
            continue
        kvs = {k: int(v, 16) for k, v in _HEX_KV_RE.findall(line)}
        if line.startswith('WATCHDOG_DUMP'):
            anchor = kvs.get('anchor')
            slide = (anchor - elf_anchor) if (anchor is not None and anchor >= elf_anchor) else 0
            current = {
                'header': line,
                'anchor': f"0x{anchor:x}" if anchor is not None else None,
                'slide': f"0x{slide:x}",
                'threads': [],
            }
            dumps.append(current)
            print(f"{line} slide=0x{slide:x}")
            continue
        if line.startswith('thread '):
            entry = {'raw': line}
            syms = []
            for reg in ('pc', 'lr'):
                if reg in kvs:
                    val = kvs[reg]
                    link_val = val - slide if val >= slide else val
                    sym = resolve_pc(link_val, addrs, funcs)
                    entry[reg] = f"0x{val:x}"
                    entry[f'{reg}_link'] = f"0x{link_val:x}"
                    entry[f'{reg}_sym'] = sym
                    syms.append(f"{reg}={sym}")
            if current is None:
                current = {'header': None, 'slide': f"0x{slide:x}", 'threads': []}
                dumps.append(current)
            current['threads'].append(entry)
            suffix = ('  [' + ' '.join(syms) + ']') if syms else ''
            print(f"  {line}{suffix}")
        else:
            print(f"  {line}")
    return dumps


def ww_site_label(site, caller):
    return f'wait_site={site} ({WAIT_SITES.get(site, "unknown")}) caller={caller}'


def summarize_cp(counts, ticks, callers_by_symbol, addrs, funcs):
    summary = summarize_slot(counts, CP_TOP)
    print("\n== cp (slot -2) ==")
    print(f"Total={summary['total']} unmapped={summary['unmapped']}")
    print("Top 25 CP C/C++ symbols:")
    for name, count in summary['top_c']:
        print(f"  {count:6d}  {name}")

    summary['top_callers'] = {}
    for target, _ in counts.most_common():
        if target not in callers_by_symbol:
            continue
        if len(summary['top_callers']) == CP_TOP:
            break
        print(f"Top callers (LR-4) for {target}:")
        rows = []
        for address, count in callers_by_symbol[target].most_common(CP_TOP):
            caller = resolve_pc(address, addrs, funcs)
            print(f"  {count:6d}  0x{address:x}  {caller}")
            rows.append(dict(address=f'0x{address:x}', symbol=caller, count=count))
        summary['top_callers'][target] = rows

    matrix = {key: {'active': 0, 'waiting': 0} for key in ('AA', 'AW', 'WA', 'WW')}
    ww_cp = Counter()
    for samples in ticks.values():
        if not {-1, 21, -2} <= samples.keys():
            continue
        main, t21, cp = (samples[slot] for slot in (-1, 21, -2))
        activity = ''.join('W' if name == WW_SYMBOL else 'A' for name in (main, t21))
        if activity == 'WW':
            ww_cp[cp] += 1
        if any(name.startswith('<unmapped') for name in (main, t21, cp)):
            continue
        matrix[activity]['waiting' if cp in CP_WAIT_SYMBOLS else 'active'] += 1

    summary['ww'] = summarize_slot(ww_cp, CP_TOP)
    print(f"Top 25 CP symbols on WW ticks (total={summary['ww']['total']}):")
    for name, count in summary['ww']['top_c']:
        print(f"  {count:6d}  {name}")
    summary['activity'] = matrix
    print("Main/t21 activity | CP active | CP waiting")
    for key, row in matrix.items():
        print(f"  {key}               {row['active']:9d}  {row['waiting']:10d}")
    return summary


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('samples', nargs='?', type=Path, help='Path to pc-samples.bin')
    ap.add_argument('--watchdog-log', type=Path, help='Path to watchdog-threads.log')
    ap.add_argument('--elf', type=Path, required=True, help='Path to switch-nx2.elf')
    ap.add_argument('--top', type=int, default=20, help='Rows per table (default: 20)')
    ap.add_argument('--json', type=Path, help='Optional JSON summary path')
    args = ap.parse_args()

    if not args.samples and not args.watchdog_log:
        ap.error('Provide samples and/or --watchdog-log')

    elf_anchor, addrs, funcs = load_symbols(args.elf)
    report = {'elf_anchor': f"0x{elf_anchor:x}"}

    if args.samples:
        parsed = parse_samples(args.samples)
        slide = parsed['anchor_addr'] - elf_anchor

        by_slot = {-1: Counter(), 21: Counter()}
        callers_by_slot = {}
        ww_by_slot = {-1: Counter(), 21: Counter()}
        ww_ticks = {}
        activity_ticks = {}
        for ts, pc, slot, _, *registers in parsed['records']:
            link_pc = pc - slide if pc >= slide else pc
            name = resolve_pc(link_pc, addrs, funcs)
            by_slot.setdefault(slot, Counter())[name] += 1
            if parsed['version'] == 3 and slot in (-1, 21, -2):
                activity_ticks.setdefault(ts, {})[slot] = name
            if parsed['version'] == 3 and name == WW_SYMBOL and slot in ww_by_slot:
                _, caller_lr, site = registers
                caller = '<unavailable>'
                if caller_lr >= 4 and caller_lr - 4 >= slide:
                    addr = caller_lr - 4 - slide
                    caller = f'0x{addr:x} {resolve_pc(addr, addrs, funcs)}'
                wait = (site, caller)
                ww_by_slot[slot][wait] += 1
                ww_ticks.setdefault(ts, {})[slot] = wait
            caller_target = name in CALLER_TARGETS
            if slot == -2:
                caller_target = name in CP_WAIT_SYMBOLS or 'vk' in name.lower() or 'vulkan' in name.lower()
            if registers and caller_target:
                lr = registers[0]
                if lr >= 4 and lr - 4 >= slide:
                    callsite = lr - 4 - slide
                    callers = callers_by_slot.setdefault(slot, {}).setdefault(name, Counter())
                    callers[callsite] += 1

        print(f"ME1P samples={parsed['sample_count']} auto_off={parsed['flags'] & 1} "
              f"anchor=0x{parsed['anchor_addr']:x} elf_anchor=0x{elf_anchor:x} slide=0x{slide:x}")

        report.update({
            'samples': parsed['sample_count'],
            'auto_off': bool(parsed['flags'] & 1),
            'anchor_addr': f"0x{parsed['anchor_addr']:x}",
            'slide': f"0x{slide:x}",
            'slots': {},
        })
        for slot, label in ((-1, 'main (slot -1)'), (21, 't21 (slot 21)')):
            s = summarize_slot(by_slot.get(slot, Counter()), args.top)
            total = s['total'] or 1
            print(f"\n== {label}: total={s['total']} unmapped={s['unmapped']} ==")
            print("Top _fn_0x... (lifted):")
            for name, cnt in s['top_lifted']:
                print(f"  {cnt:6d}  ({100.0 * cnt / total:5.2f}%)  {name}")
            print("Top C/runtime:")
            for name, cnt in s['top_c']:
                print(f"  {cnt:6d}  ({100.0 * cnt / total:5.2f}%)  {name}")
            if parsed['version'] >= 2:
                s['top_callers'] = {}
                for target, callers in sorted(callers_by_slot.get(slot, {}).items()):
                    print(f"Top callers (LR-4) for {target}:")
                    rows = []
                    for callsite, count in callers.most_common(args.top):
                        caller = resolve_pc(callsite, addrs, funcs)
                        print(f"  {count:6d}  0x{callsite:x}  {caller}")
                        rows.append({'address': f'0x{callsite:x}', 'symbol': caller, 'count': count})
                    s['top_callers'][target] = rows
            if parsed['version'] == 3:
                print(f"{WW_SYMBOL} by wait_site and caller (caller_lr-4):")
                s['ww_wait_sites'] = []
                for (site, caller), count in ww_by_slot[slot].most_common():
                    print(f"  {count:6d}  {ww_site_label(site, caller)}")
                    s['ww_wait_sites'].append(dict(wait_site=site, caller=caller, count=count))
            report['slots'][str(slot)] = s

        if parsed['version'] == 3:
            pairs = Counter((waits[-1], waits[21]) for waits in ww_ticks.values()
                            if -1 in waits and 21 in waits)
            print(f"\n== WW pairs in the same tick: total={sum(pairs.values())} ==")
            report['ww_pairs'] = []
            for (main, t21), count in pairs.most_common():
                print(f"  {count:6d}  main {ww_site_label(*main)} | t21 {ww_site_label(*t21)}")
                report['ww_pairs'].append(dict(main_site=main[0], main_caller=main[1],
                                               t21_site=t21[0], t21_caller=t21[1], count=count))

        if parsed['version'] == 3 and -2 in by_slot:
            report['slots']['-2'] = summarize_cp(
                by_slot[-2], activity_ticks, callers_by_slot.get(-2, {}), addrs, funcs)

    if args.watchdog_log:
        report['watchdog'] = symbolize_watchdog_log(args.watchdog_log, elf_anchor, addrs, funcs)

    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
