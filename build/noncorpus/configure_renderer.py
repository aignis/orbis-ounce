"""Centralize the effective selected T3602 renderer configuration."""
import hashlib, json, os
from pathlib import Path
R = Path(os.environ.get('O2O_ROOT', Path(__file__).resolve().parents[2])).resolve()
HERE = Path(__file__).resolve().parent
p = HERE/'config.json'; config = json.loads(p.read_text())
rp = R/'out/t3602/objects/backend.cpp.o.receipt.json'; rec = json.loads(rp.read_text())
up = '/home/icasula/e3-t5-f952-20261123/upstream'
oldbuild = '/home/icasula/e3-t5-f952-20261123/build'
prefix = '/tmp/me1-build/t3602/objects/source'
base = '{source}/third_party/noncorpus/'
maps = {prefix+'/header-overlay': '{overlay}', prefix: '{source}', oldbuild+'/_deps/fmt-src': base+'fmt', oldbuild+'/include': base+'generated/include', oldbuild+'/externals/glslang': base+'generated/glslang-build', oldbuild+'/externals/miniz': base+'generated/include'}
for name in ['glslang', 'sirit', 'spdlog', 'miniz']: maps[up+'/externals/'+name] = base+name
for name in ['ext-boost', 'half', 'magic_enum', 'robin-map', 'tracy', 'vma', 'vulkan-headers', 'xxhash']: maps[up+'/externals/'+name] = base+'headers/'+name
def remap(path):
    for old, new in sorted(maps.items(), key=lambda x: -len(x[0])):
        if path == old or path.startswith(old+'/'): return new+path[len(old):]
    if path.startswith('/opt/devkitpro/'): return path
    return None
cmd = rec['command']; flags = []; dropped = []; index = 1
while index < len(cmd):
    token = cmd[index]
    if token in ['-c', '-o', '-MF']: index += 2; continue
    if token in ['-MD', '-MMD', '-MP']: index += 1; continue
    if token.startswith('-I'):
        mapped = remap(token[2:])
        if mapped: flags.append('-I'+mapped)
        else: dropped.append(token[2:])
        index += 1; continue
    if token == '-include':
        mapped = remap(cmd[index+1]); assert mapped
        flags += ['-include', mapped]; index += 2; continue
    if token.startswith('-fmacro-prefix-map='):
        old, virtual = token[len('-fmacro-prefix-map='):].split('=', 1)
        mapped = remap(old); assert mapped
        flags.append('-fmacro-prefix-map='+mapped+'='+virtual)
        index += 1; continue
    assert '/tmp/' not in token and '/home/' not in token, token
    flags.append(token); index += 1
count = 0
for row in config['sources']:
    if row['profile'] == 'renderer': row.pop('flags_template', None); count += 1
config['profiles']['renderer']['flags_template'] = flags
config['renderer_header_aliases'] = {h['local_path'].split('/header-overlay/')[1]: h['git_path'] for h in rec['headers'] if '/header-overlay/' in h['local_path']}
assert len(config['renderer_header_aliases']) == 3
config['renderer_configuration_reference'] = dict(receipt='out/t3602/objects/backend.cpp.o.receipt.json', sha256=hashlib.sha256(rp.read_bytes()).hexdigest(), units=count, flags=flags, removed_unused_search_roots=dropped, policy='Selected T3602 effective options and search order. Header aliases use current commit bytes. External header dependencies use exact historical pins; async OFF selected separately. Virtual macro paths preserved.')
p.write_text(json.dumps(config, indent=2)+'\n')
print('Configured', count, 'renderer units, three header aliases and selected effective options')
