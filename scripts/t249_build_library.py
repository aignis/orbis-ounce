#!/usr/bin/env python3
"""Compose T249 M1 over the exact19 renderer archive: five rebuilt members.

Read-only inputs: exact19 library dir (overlay, manifest, archive) and exact18
platform overlay. Output: overlay, objects, archive copy with only the five members
replaced, manifest with per-member receipts. Runtime (lift_*) is unchanged.
"""
import argparse, hashlib, json, shutil, subprocess, sys
from pathlib import Path

p = argparse.ArgumentParser()
p.add_argument('--library19', type=Path, default=Path('/home/icasula/e2-t200-nro19/out/t200/library'))
p.add_argument('--platform', type=Path, default=Path('/home/icasula/e2-t180-nro18/out/t180/overlay'))
p.add_argument('--output', type=Path, required=True)
a = p.parse_args()
r = Path(__file__).resolve().parents[1]
a.output.mkdir(parents=True, exist_ok=False)
sha = lambda f: hashlib.sha256(Path(f).read_bytes()).hexdigest()
base = a.library19 / 'libshadps4_videocore_sw2.a'
manifest19 = json.loads((a.library19 / 'manifest.json').read_text())
assert sha(base) == manifest19['archive_sha256'], 'library19 archive differs from its manifest'


def run(cmd, log=None):
    cmd = [str(x) for x in cmd]
    if log is None:
        return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout
    with (a.output / log).open('w') as f:
        subprocess.run(cmd, check=True, stdout=f, stderr=subprocess.STDOUT)


run([sys.executable, r / 'scripts/t249_oom_overlay.py', '--source', a.library19 / 'overlay',
     '--platform', a.platform, '--output', a.output / 'overlay'], 'overlay.log')
template = manifest19['objects'][0]['command']
flags = template[1:template.index('-c')]
flags = ['-I' + str(r / 'renderer/switch_videocore/diagnostics'), *flags]
ar = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar'
objects, receipts = [], []
for rel in ['buffer_cache/buffer.cpp', 'buffer_cache/buffer_cache.cpp', 'renderer_vulkan/vk_instance.cpp',
            'renderer_vulkan/vk_scheduler.cpp', 'texture_cache/texture_cache.cpp']:
    obj = a.output / ('src__video_core__' + rel.replace('/', '__') + '.o')
    source = a.output / 'overlay/src/video_core' / rel
    cmd = [template[0], *flags, '-c', str(source), '-o', str(obj)]
    run(cmd, obj.name + '.log')
    objects.append(obj)
    receipts.append({'source': str(source), 'source_sha256': sha(source), 'object_sha256': sha(obj), 'command': cmd})
lib = a.output / 'libshadps4_videocore_sw2.a'
shutil.copyfile(base, lib)
names = run([ar, 't', lib]).splitlines()
assert all(o.name in names for o in objects), [o.name for o in objects if o.name not in names]
run([ar, 'r', lib, *objects])
run([ar, 's', lib])
assert names == run([ar, 't', lib]).splitlines()
changed = []
for n in names:
    before = subprocess.check_output([ar, 'p', str(base), n])
    after = subprocess.check_output([ar, 'p', str(lib), n])
    if before != after:
        changed.append(n)
assert sorted(changed) == sorted(o.name for o in objects), changed
manifest = {'task': 'T249', 'base': '313d3753', 'base_archive_sha256': sha(base),
            'archive_sha256': sha(lib), 'changed_members': changed, 'inherited_members': len(names) - len(changed),
            'objects': receipts}
(a.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
print(json.dumps({k: manifest[k] for k in ['archive_sha256', 'changed_members', 'inherited_members']}, indent=2))
