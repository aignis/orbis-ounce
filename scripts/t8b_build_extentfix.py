"""Validate backend.cpp swapchain GetExtent() + eLinear blit fix on PC (flip_2268 & flip_1686)
and rebuild ONLY backend.cpp.o into libshadps4_videocore_sw2.a over accepted 1fa45bbe (2fffd9c9...).
"""
from pathlib import Path
import hashlib, json, os, shutil, subprocess, sys

project = Path(__file__).resolve().parents[1]
base = Path.home() / 'e3-t8-videocore-20261123'
accepted_tls = Path.home() / 'e3-t8b-tlsfix-library-20261123'
accepted_fetch = Path.home() / 'e3-t8b-fetchfix-20261123'
nodrain_native = Path.home() / 'e3-t8b-nodrain-native-20261123'
t5_build = Path.home() / 'e3-t5-f952-20261123/build'

root = Path(sys.argv[1]).resolve()
assert not root.exists(), f'Choose a new ext4 output directory: {root}'
assert str(root).startswith(str(Path.home()) + '/'), root
root.mkdir(parents=True)

env = dict(
    os.environ,
    TMPDIR=str(root),
    DEVKITPRO='/opt/devkitpro',
    DEVKITA64='/opt/devkitpro/devkitA64',
)
commands = []

def run(cmd, label, cwd=None, extra_env=None):
    cmd = [str(x) for x in cmd]
    e = dict(env)
    if extra_env:
        e.update(extra_env)
    commands.append(dict(label=label, cwd=str(cwd) if cwd else None, command=cmd))
    (root / 'commands.json').write_text(json.dumps(commands, indent=2))
    p = subprocess.run(cmd, env=e, cwd=cwd, capture_output=True, text=True)
    (root / (label + '.log')).write_text(p.stdout + p.stderr)
    if p.returncode != 0:
        sys.stderr.write(f'FAILED {label} rc={p.returncode}\n{p.stdout}{p.stderr}\n')
        raise SystemExit(p.returncode)
    return p.stdout

def sha256(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()

# --- PART 1: Native PC validation (flip_2268 & flip_1686, poison + negative/positive invalidate) ---
native = root / 'native'
native.mkdir()
shutil.copytree(nodrain_native / 'src', native / 'src')
shutil.copy2(project / 'renderer/switch_videocore/abi/backend.cpp', native / 'src/backend.cpp')
for obj_name in ['main.o', 'readback.o']:
    shutil.copy2(nodrain_native / obj_name, native / obj_name)

native_cmds = json.loads((nodrain_native / 'commands.json').read_text())
compile_backend = [
    x.replace(str(nodrain_native), str(native)) for x in native_cmds[0]['command']
]
link_native = [
    x.replace(str(nodrain_native), str(native)) for x in native_cmds[3]['command']
]
run(compile_backend, 'native-compile-backend', cwd=t5_build)
run(link_native, 'native-link', cwd=t5_build)

expected_frames = {
    '2268': {
        'manifest': Path.home() / 'e3-t5-f952-20261123/capture/manifest-ext4.json',
        'ref_rgba': nodrain_native / 'color-2268/present-1.rgba',
        'max_diff_pixels': 200,
        'max_channel_delta': 16,
        'inv_png': '99ee16370b136156215c24ac7182f4747f0ddb37d4224bceb6919476568f3d6e',
    },
    '1686': {
        'manifest': Path.home() / 'e3-t5-f952-20261123/generic-1686-v1/manifest.json',
        'ref_rgba': nodrain_native / 'color-1686/present-1.rgba',
        'max_diff_pixels': 21,
        'max_channel_delta': 1,
        'inv_png': '99ee16370b136156215c24ac7182f4747f0ddb37d4224bceb6919476568f3d6e',
    },
}
native_results = {}
for frame, spec in expected_frames.items():
    rdir = native / f'color-{frame}'
    rdir.mkdir()
    (rdir / 'user-data').mkdir()
    cmd = [
        'xvfb-run', '-a',
        '-e', str(rdir / 'xvfb.log'),
        '-s', '-screen 0 1280x720x24 -extension GLX',
        str(native / 'native-replay'),
        str(spec['manifest']),
        '0x56420000',
    ]
    out = run(
        cmd,
        f'native-run-{frame}',
        cwd=rdir,
        extra_env={
            'T8B_SUBMIT_PROBE': '0',
            'XDG_DATA_HOME': str(rdir / 'user-data'),
            'SDL_AUDIO_DRIVER': 'dummy',
            'SDL_VIDEODRIVER': 'x11',
            'LP_NUM_THREADS': '1',
        },
    )
    assert 'T8B_ERROR' not in out, out
    traces = [l for l in out.splitlines() if 'T8B_' in l]
    assert out.count('T8B_DRAIN CPU_CP_IDLE GPU_DEVICE_IDLE') == 6
    assert (rdir / 'submit-0.rgba').read_bytes() == (rdir / 'present-1.rgba').read_bytes()
    assert (rdir / 'present-1.rgba').read_bytes() == (rdir / 'present-2.rgba').read_bytes()
    assert (rdir / 'present-3.rgba').read_bytes() == bytes([64, 64, 64, 255]) * (1920 * 1080)
    cur = (rdir / 'present-1.rgba').read_bytes()
    ref = spec['ref_rgba'].read_bytes()
    assert len(cur) == len(ref)
    diff_pixels = 0
    max_delta = 0
    for i in range(0, len(cur), 4):
        d = max(abs(cur[i] - ref[i]), abs(cur[i + 1] - ref[i + 1]), abs(cur[i + 2] - ref[i + 2]))
        if d:
            diff_pixels += 1
            if d > max_delta:
                max_delta = d
    assert diff_pixels <= spec['max_diff_pixels'] and max_delta <= spec['max_channel_delta'], (
        frame, diff_pixels, max_delta
    )
    pngs = {name: sha256(rdir / name) for name in ['submit-0.png', 'present-1.png', 'present-2.png', 'present-3.png']}
    assert pngs['submit-0.png'] == pngs['present-1.png'] == pngs['present-2.png']
    assert pngs['present-3.png'] == spec['inv_png'], (frame, 'present-3 pos-inv', pngs['present-3.png'])
    native_results[frame] = dict(
        pngs=pngs,
        diff_rgb_pixels=diff_pixels,
        max_channel_delta=max_delta,
        gpu_drain_count=6,
        pass_all=True,
    )

# --- PART 2: Switch 2 library rebuild (ONLY backend.cpp.o) ---
src_archive = accepted_fetch / 'libshadps4_videocore_sw2.a'
src_sha = sha256(src_archive)
assert src_sha == '2fffd9c90acca126f84068441c1a5b605c3f186a3560c277ec75dae95a51e52a', src_sha

c = json.loads((base / 'toolchain-flags.json').read_text())
cc = c['cc']
abi_dir = root / 'abi'
abi_dir.mkdir()
for name in ['backend.cpp', 'lift_videocore_abi.h']:
    shutil.copy2(project / 'renderer/switch_videocore/abi' / name, abi_dir / name)

abi_flags = c['flags'] + ['-D__SWITCH2__', '-include', str(base / 'include/t8_guest_memory.h'), '-I' + str(abi_dir)]
obj_backend = root / 'backend.cpp.o'
run([cc, *abi_flags, '-c', abi_dir / 'backend.cpp', '-o', obj_backend], 'switch-compile-backend')

archive = root / 'libshadps4_videocore_sw2.a'
shutil.copy2(src_archive, archive)
prefix = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
run([prefix + 'ar', 'rD', archive, obj_backend], 'archive-replace')
run([prefix + 'ranlib', '-D', archive], 'ranlib')

prior = json.loads((accepted_tls / 'commands.json').read_text())
cmd = next(x['command'] for x in prior if '-Wl,--whole-archive' in x['command'])
cmd = [
    x.replace(str(accepted_tls / 'abi-link-bank'), str(root / 'abi-link-bank'))
     .replace(str(accepted_tls / archive.name), str(archive))
    for x in cmd
]
run(cmd, 'whole-archive')
undef = run([prefix + 'nm', '-u', root / 'abi-link-bank.elf'], 'bank-undefined').strip()
assert not undef, undef

defs = run([prefix + 'nm', '-g', '--defined-only', '-P', archive], 'defined-symbols').splitlines()
required = [
    'lift_vc_init',
    'lift_vc_register_buffers',
    'lift_vc_submit_gfx',
    'lift_vc_present',
    'lift_vc_invalidate_memory',
    'lift_vc_shutdown',
]
for sym in required:
    assert any(line.startswith(sym + ' T ') for line in defs), sym

run(['python3', project / 'scripts/t8b_audit_switch_tls.py', archive, root / 'tls-audit.json', '--require-clean'], 'tls-audit')

dist_dir = project / 'dist'
dist_dir.mkdir(exist_ok=True)
dist_archive = dist_dir / 'libshadps4_videocore_sw2.a'
shutil.copy2(archive, dist_archive)

ext4_bytes = archive.stat().st_size
ext4_sha = sha256(archive)
dist_bytes = dist_archive.stat().st_size
dist_sha = sha256(dist_archive)
assert ext4_bytes == dist_bytes and ext4_sha == dist_sha

summary = dict(
    base_archive_sha256=src_sha,
    archive_ext4=str(archive),
    archive_dist=str(dist_archive),
    bytes=dist_bytes,
    sha256=dist_sha,
    rebuilt_objects=['backend.cpp.o'],
    bank_undefined=[],
    required_symbols=required,
    native_pc=native_results,
    tls_audit=json.loads((root / 'tls-audit.json').read_text()),
)
(root / 'summary.json').write_text(json.dumps(summary, indent=2))
print('EXTENTFIX_READY', dist_bytes, dist_sha, flush=True)
print(json.dumps(dict(native_pc=native_results, tls_audit=summary['tls_audit']), indent=2), flush=True)
