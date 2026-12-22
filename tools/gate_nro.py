#!/usr/bin/env python3
"""Unified NRO gate: check_nro + PC QEMU/hosrun boot + tools/audit_isa.py."""
import argparse
import hashlib
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

MARKERS = [
    'HOS_AFFINITY',
    'application budget 0x140000000',
    'LIFT_NATIVE_POLICY',
    'LIFT_VC_WINDOW',
    'T8_BRIDGE',
    'T3059',
    'sceKernelIsNeoMode=false; PS4 capture mode',
    'LIFT_ABORT',
    'svcExitProcess',
]


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def infer_task(nro_path):
    for part in [nro_path.name] + list(reversed(nro_path.parts)):
        m = re.search(r'(t\d+)', part, re.IGNORECASE)
        if m:
            return m.group(1).lower()
    return 'gate'


def resolve_out(out_arg, nro_path):
    if out_arg:
        p = Path(out_arg).resolve()
        if p.suffix == '.json':
            return p, p.parent
        return p / 'gate.json', p
    task = infer_task(nro_path)
    out_dir = (Path.cwd() / 'out' / task).resolve()
    return out_dir / 'gate.json', out_dir


def resolve_existing(explicit, candidates):
    if explicit:
        return Path(explicit).resolve()
    for c in candidates:
        if c.exists():
            return c.resolve()
    return candidates[0].resolve()


def run_check_nro(tools_dir, repo_root, nro, out_dir):
    script = resolve_existing(None, [
        repo_root / 'scripts/check_nro.py',
        tools_dir.parent / 'scripts/check_nro.py',
    ])
    cn = subprocess.run([sys.executable, str(script), str(nro)], capture_output=True, text=True)
    log_path = out_dir / 'check_nro.log'
    log_path.write_text(cn.stdout + cn.stderr, encoding='utf-8')
    passed = (cn.returncode == 0 and 'FAIL' not in cn.stdout)
    return passed, {
        'status': 'PASS' if passed else 'FAIL',
        'rc': cn.returncode,
        'log': str(log_path),
    }


def guest_progress(terminal_path):
    entered = returned = False
    flips = set()
    with terminal_path.open(encoding='utf-8', errors='replace') as log:
        for line in log:
            event = re.match(r'^TERMINAL .*? event=(\w+)(?=\s|$)', line)
            if not event:
                continue
            name = event[1]
            if name == 'guest_main_enter':
                entered = True
            elif entered and name in ('guest_main_return', 'main_return'):
                returned = True
            elif name == 'pc_null_flip':
                # The guest can complete a flip even if its entry event was dropped.
                flip = re.search(r' payload=\s*a=(0x[0-9a-f]+)(?=\s|$)', line)
                if flip:
                    flips.add(int(flip[1], 16))
    return {
        'log': str(terminal_path),
        'guest_main_enter': entered,
        'flip_samples': len(flips),
        'flips': max(flips, default=0),
        'guest_return': returned,
    }


def run_guest(cmd, log_path, runs, min_flips, timeout):
    deadline = time.monotonic() + timeout
    stop_reason = 'exit'
    with log_path.open('w') as log, subprocess.Popen(
        cmd, stdout=log, stderr=subprocess.STDOUT,
    ) as process:
        try:
            while process.poll() is None:
                if any(guest_progress(path)['flips'] >= min_flips
                       for path in runs.glob('*/*/terminal.log')):
                    stop_reason = 'min_flips'
                    break
                if time.monotonic() >= deadline:
                    stop_reason = 'timeout'
                    break
                time.sleep(0.1)
        finally:
            if process.poll() is None:
                if stop_reason == 'timeout':
                    process.kill()
                else:
                    process.terminate()
                    try:
                        process.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        process.kill()
                process.wait()
    return process.returncode, stop_reason


def run_pc_gate(args, repo_root, nro, out_dir):
    passed, detail = run_pc_attempt(args, repo_root, nro, out_dir)
    if args.guest and detail['rc'] in (139, -signal.SIGSEGV) and (
        detail['last_flip'] < args.min_flips
    ):
        retry_dir = out_dir / 'retry'
        retry_dir.mkdir(exist_ok=True)
        passed, retry = run_pc_attempt(args, repo_root, nro, retry_dir, sd_suffix='-retry')
        return passed, {**retry, 'first_attempt': detail}
    return passed, detail


def run_pc_attempt(args, repo_root, nro, out_dir, sd_suffix=''):
    root = Path(os.environ.get('O2O_INPUT_ROOT', repo_root / 'NO-BORRAR')) / 'gate'
    loader = resolve_existing(args.hosrun, [root / 'hosrun'])
    lib_dir = resolve_existing(args.lib_dir, [root])
    guest = Path(args.guest_image or root / 'guest_image.bin').resolve()
    for path in (loader, lib_dir, guest):
        if not Path(path).resolve().is_relative_to(root.resolve()):
            raise ValueError(f'Gate input outside NO-BORRAR/gate: {path}')
    sd = Path(args.sdmc_dir).resolve() / (nro.stem + sd_suffix)
    if sd.exists():
        shutil.rmtree(sd)
    (sd / 'switch').mkdir(parents=True)
    shutil.copy2(nro, sd / 'switch' / nro.name)
    (sd / 'me1').mkdir()
    try:
        os.link(guest, sd / 'me1/guest_image.bin')
    except OSError:
        shutil.copy2(guest, sd / 'me1/guest_image.bin')
    if args.guest:
        (sd / 'me1/ME1').symlink_to(args.guest_assets, target_is_directory=True)

    cmd = [
        '/usr/bin/qemu-aarch64-static', '-L', '/usr/aarch64-linux-gnu',
        *(['-cpu', 'neoverse-v1,sve=off'] if args.guest else []),
        '-E', 'HOS_CPU_CORES=6',
        '-E', f'LD_LIBRARY_PATH={lib_dir}',
        '-E', 'HOS_LOG_LEVEL=info',
        '-E', f'HOS_ARGV=sdmc:/switch/{nro.name}',
        '-E', 'HOS_BANK_MEMORY_SIZE=0x140000000',
        str(loader), '--sdmc', str(sd), str(nro),
    ]
    log_path = out_dir / 'pc-gate.log'
    base = sd / 'me1/runs'
    if args.guest:
        rc, stop_reason = run_guest(cmd, log_path, base, args.min_flips, args.timeout)
        text = log_path.read_text(encoding='utf-8', errors='replace')
    else:
        cmd = ['timeout', '-k', '3', '-s', 'KILL', f'{args.timeout}s', *cmd]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=args.timeout + 30)
        rc = r.returncode
        text = r.stdout + r.stderr
        log_path.write_text(text, encoding='utf-8')

    runs_dir = out_dir / 'runs'
    run_dirs = []
    if base.is_dir():
        evidence_name = 'terminal.log' if args.guest else 't8-fatal.log'
        for evidence in sorted(base.rglob(evidence_name)):
            run_dir = evidence.parent
            dest = runs_dir / run_dir.relative_to(sd)
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(run_dir, dest, dirs_exist_ok=True)
            run_dirs.append(dest)

    fatal_text = ''
    for d in run_dirs:
        f = d / 't8-fatal.log'
        if f.is_file():
            fatal_text += f.read_text(errors='replace')

    fatal_line = next(
        (ln.strip() for ln in fatal_text.splitlines() if 'phase=vk_instance' in ln),
        next((ln.strip() for ln in fatal_text.splitlines() if 'schema=1' in ln), ''),
    )
    markers = {m: (m in text or m in fatal_text) for m in MARKERS}
    vk = 'phase=vk_instance' in fatal_text
    passed = (rc == 0 and vk and all(markers.values()))
    guest_runs = []
    if args.guest:
        guest_runs = [guest_progress(d / 'terminal.log') for d in run_dirs]
        last_flip = max((run['flips'] for run in guest_runs), default=0)
        passed = (
            stop_reason != 'timeout'
            and (rc == 0 or (stop_reason == 'min_flips' and rc in (-signal.SIGTERM, -getattr(signal, 'SIGKILL', 9))))
            and not re.search(r'^FAILURE schema=', fatal_text, re.MULTILINE)
            and last_flip >= args.min_flips
        )
    return passed, {
        'status': 'PASS' if passed else 'FAIL',
        'rc': rc,
        'vk_instance_phase': vk,
        'markers_passed': sum(1 for v in markers.values() if v),
        'markers_total': len(markers),
        'markers': markers,
        't8_fatal_first_failure': fatal_line,
        'log': str(log_path),
        'run_dirs': [str(d) for d in run_dirs],
        **({'guest_runs': guest_runs, 'stop_reason': stop_reason,
            'min_flips': args.min_flips, 'last_flip': last_flip,
            'cpu': 'neoverse-v1,sve=off'} if args.guest else {}),
    }


def run_audit_isa(tools_dir, args, nro, out_dir):
    manifest = Path(args.manifest).resolve() if args.manifest else (nro.parent / 'configured-inputs.json')
    isa_json = out_dir / 'isa.json'
    if not manifest.is_file():
        return False, {
            'status': 'FAIL',
            'error': f'missing manifest: {manifest}',
            'json': str(isa_json),
        }
    cmd = [
        sys.executable, str(tools_dir / 'audit_isa.py'),
        str(manifest), '--binary', str(nro), '--trace', args.trace, '--out', str(isa_json),
    ]
    if args.ref:
        cmd.extend(['--ref', str(Path(args.ref).resolve())])
    if args.full_isa:
        cmd.append('--full-isa')
    p = subprocess.run(cmd, capture_output=True, text=True)
    log_path = out_dir / 'audit_isa.log'
    log_path.write_text(p.stdout + p.stderr, encoding='utf-8')
    passed = (p.returncode == 0)
    detail = {
        'status': 'PASS' if passed else 'FAIL',
        'rc': p.returncode,
        'manifest': str(manifest),
        'ref': str(Path(args.ref).resolve()) if args.ref else None,
        'trace': args.trace,
        'json': str(isa_json),
        'log': str(log_path),
    }
    if isa_json.is_file():
        try:
            doc = json.loads(isa_json.read_text(encoding='utf-8'))
            detail['failures'] = doc.get('failures', [])
            detail['binary_flagm2'] = doc.get('binary_flagm2')
            detail['warnings'] = doc.get('warnings', [])
            detail['flags'] = doc.get('flags', {})
            if 'isa_cache' in doc:
                detail['isa_cache'] = doc['isa_cache']
        except ValueError:
            pass
    return passed, detail


def main():
    ap = argparse.ArgumentParser(description='Unified NRO gate (check_nro, PC QEMU/hosrun, audit_isa)')
    ap.add_argument('nro', help='Path to .nro file')
    ap.add_argument('--trace', choices=('on', 'off'), required=True, help='Expected PRESENT_TRACE state')
    ap.add_argument('--out', default=None, help='Output gate.json path or directory (default: out/<task>/gate.json)')
    ap.add_argument('--ref', default=None, help='Optional reference configured-inputs.json for audit_isa.py')
    ap.add_argument('--manifest', default=None, help='Optional configured-inputs.json path (default: <nro_dir>/configured-inputs.json)')
    ap.add_argument('--hosrun', default=None, help='Path to hosrun loader')
    ap.add_argument('--lib-dir', default=None, help='Directory containing libhos_cpu.so')
    ap.add_argument('--guest-image', default=None, help='Path to guest_image.bin')
    ap.add_argument('--sdmc-dir', default='/home/icasula/me1-build/gate-sdmc', help='Base directory for temporary sdmc')
    ap.add_argument('--guest', action='store_true', help='Require the requested number of completed guest flips in terminal.log')
    ap.add_argument('--guest-assets', type=Path, help='Local ME1 directory containing BioGame, exposed as sdmc:/me1/ME1 with --guest')
    ap.add_argument('--min-flips', type=int, default=16, help='Stop guest gate after at least this many reported flips (default: 16)')
    ap.add_argument('--timeout', type=int, default=60, help='QEMU/hosrun timeout in seconds (default: 60)')
    ap.add_argument('--full-isa', action='store_true', help='Force legacy full uncached ISA disassembly in audit_isa.py')
    args = ap.parse_args()
    if args.guest:
        if args.min_flips < 1:
            ap.error('--min-flips must be positive')
        if args.guest_assets is None:
            ap.error('--guest requires --guest-assets pointing to the local ME1 directory')
        args.guest_assets = args.guest_assets.resolve()
        if not (args.guest_assets / 'BioGame/OrbisTOC.bin').is_file():
            ap.error(f'--guest-assets must contain BioGame/OrbisTOC.bin: {args.guest_assets}')

    nro = Path(args.nro).resolve()
    if not nro.is_file():
        sys.exit(f'FAIL: NRO not found: {nro}')

    tools_dir = Path(__file__).resolve().parent
    repo_root = tools_dir.parent
    gate_json, out_dir = resolve_out(args.out, nro)
    out_dir.mkdir(parents=True, exist_ok=True)

    build_id = nro.read_bytes()[:0x50][0x40:0x50].hex()
    nro_sha = sha256_file(nro)

    check_ok, check_detail = run_check_nro(tools_dir, repo_root, nro, out_dir)
    pc_ok, pc_detail = run_pc_gate(args, repo_root, nro, out_dir)
    isa_ok, isa_detail = run_audit_isa(tools_dir, args, nro, out_dir)

    overall = check_ok and pc_ok and isa_ok
    gate_doc = {
        'status': 'PASS' if overall else 'FAIL',
        'nro': str(nro),
        'build_id': build_id,
        'sha256': nro_sha,
        'bytes': nro.stat().st_size,
        'trace': args.trace,
        'check_nro': check_detail,
        'pc_gate': pc_detail,
        'audit_isa': isa_detail,
    }
    gate_json.write_text(json.dumps(gate_doc, indent=2) + '\n', encoding='utf-8')

    print(f"GATE {gate_doc['status']} {nro.name} trace={args.trace}")
    print(f"build_id={build_id} sha256={nro_sha}")
    print(f"check_nro: {check_detail['status']}")
    print(f"pc_gate: {pc_detail['status']} rc={pc_detail['rc']} vk_instance={pc_detail['vk_instance_phase']} markers={pc_detail['markers_passed']}/{pc_detail['markers_total']}")
    if args.guest:
        if 'first_attempt' in pc_detail:
            first = pc_detail['first_attempt']
            print(f"pc_gate first attempt: rc={first['rc']} last_flip={first['last_flip']}")
        print(f"pc_gate guest: cpu={pc_detail['cpu']} last_flip={pc_detail['last_flip']} stop={pc_detail['stop_reason']}")
    print(f"audit_isa: {isa_detail['status']} trace={args.trace}")
    print(f"json: {gate_json}")
    return 0 if overall else 1


if __name__ == '__main__':
    sys.exit(main())
