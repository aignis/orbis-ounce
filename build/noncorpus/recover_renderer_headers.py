"""Freeze the remaining historical renderer dependency bytes, preserving licenses."""
import hashlib, json, os, subprocess
from pathlib import Path
W = Path(__file__).resolve().parents[2]
R = Path(os.environ.get('O2O_ROOT', W)).resolve()
U = Path('/home/icasula/e3-t5-f952-20261123/upstream')
rows = json.loads((R/'out/t1958-rebuild/final-inputs.json').read_text())['inputs']
imported = {'glslang', 'sirit', 'spdlog', 'miniz'}
records = []; vendors = set()
def put(dest, data, **evidence):
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists(): assert dest.read_bytes() == data, dest
    else: dest.write_bytes(data)
    records.append(dict(path=str(dest.relative_to(W)), sha256=hashlib.sha256(data).hexdigest(), **evidence))
for row in rows:
    old = Path(row['path'])
    if not old.is_relative_to(U/'externals'): continue
    relative = old.relative_to(U/'externals'); name = relative.parts[0]
    if name in imported: continue
    data = old.read_bytes(); assert hashlib.sha256(data).hexdigest() == row['sha256_after'] == row['sha256_before']
    put(W/'third_party/noncorpus/headers'/relative, data, historical_path=str(old), historical_sha256=row['sha256_after'])
    vendors.add(name)
for name in sorted(vendors):
    repo = U/'externals'/name
    for path in repo.iterdir():
        if path.is_file() and any(s in path.name.lower() for s in ('license', 'copying', 'copyright')):
            put(W/'third_party/noncorpus/headers'/name/path.name, path.read_bytes(), historical_path=str(path), role='license')
for row in rows:
    old = Path(row['path'])
    prefix = U.parent/'build/externals/glslang'
    if old.is_relative_to(prefix) and old.name in ('GlslangToSpv.h', 'Logger.h'):
        data = old.read_bytes(); assert hashlib.sha256(data).hexdigest() == row['sha256_after']
        put(W/'third_party/noncorpus/generated/glslang-build'/old.relative_to(prefix), data, historical_path=str(old), historical_sha256=row['sha256_after'])
report = dict(scope='Exact historical header bytes, pinned by T1958 final-inputs; no substitute versions', input_manifest_sha256=hashlib.sha256((R/'out/t1958-rebuild/final-inputs.json').read_bytes()).hexdigest(), vendors=sorted(vendors), files=records)
(W/'build/noncorpus/renderer-header-pins.json').write_text(json.dumps(report, indent=2)+'\n')
print(json.dumps(dict(files=len(records), vendors=sorted(vendors))))
