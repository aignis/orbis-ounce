"""Rebuild the fetch TU and exercise the actual parser on a relocated host arena.
Requires the accepted T8/TLS ext4 build inputs; writes only a new ext4 directory.
"""
from pathlib import Path
import json, os, shutil, subprocess, sys
project = Path(__file__).resolve().parents[1]
base = Path.home() / 'e3-t8-videocore-20261123'
accepted = Path.home() / 'e3-t8b-tlsfix-library-20261123'
up = Path.home() / 'e3-t5-f952-20261123/upstream'
root = Path(sys.argv[1]).resolve()
assert not root.exists(), 'Choose a new ext4 output directory'
assert str(root).startswith(str(Path.home()) + '/')
root.mkdir()
env = dict(os.environ, T8_OVERLAY_ROOT=str(root), TMPDIR=str(root), DEVKITPRO='/opt/devkitpro', DEVKITA64='/opt/devkitpro/devkitA64')
commands = []
def run(cmd, label):
    cmd = [str(x) for x in cmd]
    commands.append(cmd)
    (root/'commands.json').write_text(json.dumps(commands, indent=2))
    p = subprocess.run(cmd, env=env, capture_output=True, text=True)
    (root/(label+'.log')).write_text(p.stdout+p.stderr)
    assert p.returncode == 0, (label, p.returncode)
    return p.stdout
run(['python3', project/'scripts/t8_prepare_overlay.py'], 'overlay')
c = json.loads((base/'toolchain-flags.json').read_text())
flags = [x.replace(str(base/'include'),str(root/'include')) for x in c['flags']]
flags += ['-D__SWITCH2__', '-include', str(root/'include/t8_guest_memory.h')]
source = root/'src/shader_recompiler/frontend/fetch_shader.cpp'
obj = root/'src__shader_recompiler__frontend__fetch_shader.cpp.o'
run([c['cc'], *flags, '-c', source, '-o', obj], 'switch-compile')
host = [x for x in flags if not x.startswith(('-mcpu=', '-mtp=', '-fPIE', '-fmax-errors='))]
for name, src in [('fetch', source), ('decode', up/'src/shader_recompiler/frontend/decode.cpp')]:
    run(['g++', *host, '-c', src, '-o', root/(name+'-host.o')], name+'-host')
tests = project/'renderer/switch_videocore/tests'
spd = [p for p in (up/'externals/spdlog/src').rglob('*.cpp') if p.name not in ['os_windows.cpp','wincolor_sink.cpp']]
run(['g++', *host, '-pthread', tests/'fetch_shader_relocated.cpp', tests/'fetch_shader_host_support.cpp', root/'fetch-host.o', root/'decode-host.o', up/'src/shader_recompiler/frontend/format.cpp', *spd, '-Wl,--gc-sections', '-o', root/'test'], 'host-link')
run([root/'test'], 'host-test')
archive = root/'libshadps4_videocore_sw2.a'
shutil.copy2(accepted/archive.name, archive)
prefix = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
run([prefix+'ar', 'rD', archive, obj], 'archive')
prior = json.loads((accepted/'commands.json').read_text())
cmd = next(x['command'] for x in prior if '-Wl,--whole-archive' in x['command'])
cmd = [x.replace(str(accepted/'abi-link-bank'),str(root/'abi-link-bank')).replace(str(accepted/archive.name),str(archive)) for x in cmd]
run(cmd, 'whole-archive')
assert not run([prefix+'nm', '-u', root/'abi-link-bank.elf'], 'bank-undefined').strip()
run(['python3', project/'scripts/t8b_audit_switch_tls.py', archive, root/'tls-audit.json', '--require-clean'], 'tls-audit')
print((root/'tls-audit.json').read_text())
