"""Assemble video_core solely from the 189 freshly compiled source unit roles."""
import argparse, hashlib, json, os, shutil, subprocess
from pathlib import Path
import object_cache
ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--build', type=Path, required=True)
ap.add_argument('--evidence', type=Path, required=True)
ap.add_argument('--manifest', type=Path)
a = ap.parse_args()
def load(p): return json.loads(Path(p).read_text())
def sha(p):
    with Path(p).open('rb') as f: return hashlib.file_digest(f, 'sha256').hexdigest()
names = load(Path(__file__).with_name('archives.json'))['videocore']['members']
manifest = load(a.manifest or a.evidence/'configured-inputs.json')
optional_direct_units = {'native_pass_core.o', 'native_pass_vk_backend.o', 'native_pass_vk_resolver.o', 'ue3_native_depth_pass.o', 'me1_depth_to_r32_pass.o'}
units = {u['name']:u for u in manifest['units'] if u['source'].startswith(('renderer/', 'third_party/noncorpus/')) and u['name'] not in optional_direct_units}
assert len(names) == len(set(names)) == len(units) == 189 and set(names) == set(units)
b = a.build.resolve(); assert b.is_relative_to(Path('/home/icasula/me1-build'))
stage = b/'archive-inputs'; stage.mkdir(exist_ok=True)
selected = []
for name in names:
    u = units[name]; source = Path(u['object']).resolve(); assert source.is_relative_to(b/'objects')
    receipt = load(u['receipt']); assert receipt['compile_returncode'] == 0
    assert object_cache.commands_equivalent(receipt, u['command'], b), ('compile options changed', name)
    for row in receipt['sources']+receipt['headers']:
        if row['origin'] == 'git':
            assert row['git_blob_sha256'] == row['sha256_before'] == row['sha256_after'] == sha(object_cache.resolve_receipt_path(row, b)), (name, row['git_path'])
    digest = sha(source); assert digest == receipt['object']['sha256']
    target = stage/name
    if target.exists() and sha(target) != digest: target.unlink()
    if not target.exists(): os.link(source, target)
    selected.append(dict(member=name, source=u['source'], source_object=str(source), sha256=digest, compiled_source_commit=receipt['sources'][0]['commit'], current_snapshot_dependency_bytes_identical=True, compile_receipt=u['receipt'], receipt_sha256=sha(u['receipt'])))
archive = b/'libvideocore-source.a'
ar = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar'
if archive.exists() and subprocess.check_output([ar, 't', str(archive)], text=True).splitlines() != names:
    archive.unlink()
subprocess.run([ar, 'rcsD', str(archive), *[str(stage/name) for name in names]], check=True)
assert subprocess.check_output([ar, 't', str(archive)], text=True).splitlines() == names
final = a.evidence/'libvideocore-source.a'
digest = sha(archive)
if final.exists(): assert sha(final) == digest, 'refuse to overwrite an existing promoted archive'
else: shutil.copyfile(archive, final)
assert sha(final) == digest
result = dict(status='PASS_SOURCE_ARCHIVE_ONLY', source_commit=manifest['source_commit'], archive=str(final), sha256=digest, members=selected, historical_object_inputs=False, control_complete=False, pending=['OunceVK', 'final link and comparison', 'check_nro and final relocated ISA'])
(a.evidence/'archive-receipt.json').write_text(json.dumps(result, indent=2)+'\n')
print('PASS source-only video_core archive, 189 members', digest)
