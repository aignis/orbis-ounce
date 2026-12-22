"""Check compiled renderer configuration, dependency identity and selected ABI."""
import argparse, hashlib, json, os, subprocess
from pathlib import Path
import object_cache
R = Path(os.environ.get('O2O_ROOT', Path(__file__).resolve().parents[2])).resolve()
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--repo', type=Path, default=R)
parser.add_argument('--evidence', type=Path, default=None)
parser.add_argument('--delivery-ref', default='e2/t3622-source-build')
args = parser.parse_args()
R = args.repo.resolve()
O = args.evidence or R/'out/t3622/r1'
def load(p): return json.loads(Path(p).read_text())
def sha(p):
    with Path(p).open('rb') as f: return hashlib.file_digest(f, 'sha256').hexdigest()
manifest = load(O/'configured-inputs.json')
here = Path(__file__).resolve().parent
delivery_config = load(here/'config.json')
snapshot_config = load(Path(manifest['units'][0]['object']).parents[1]/'source/build/noncorpus/config.json')
for key in ('renderer_header_aliases', 'renderer_configuration_reference', 'renderer_final_fallback'):
    assert delivery_config.get(key) == snapshot_config.get(key)
assert delivery_config['profiles']['renderer'] == snapshot_config['profiles']['renderer']
def renderer_roles(cfg):
    return [(u['name'], u['source'], u.get('extra_flags_template', [])) for u in cfg['sources'] if u['profile'] == 'renderer']
assert renderer_roles(delivery_config) == renderer_roles(snapshot_config)
delivery_commit = subprocess.check_output(['git', '--git-dir='+str(R/'.git'), 'rev-parse', args.delivery_ref], text=True).strip()
assert not subprocess.check_output(['git', '--git-dir='+str(R/'.git'), 'diff', '--name-only', manifest['source_commit'], delivery_commit, '--', 'renderer', 'runtime', 'third_party']).strip(), 'delivery sources changed after tested snapshot'
units = [u for u in manifest['units'] if u['source'].startswith('renderer/')]
assert len(units) == 105
headers = {}; proofs = []; objects = []
for u in units:
    rec = load(u['receipt']); assert rec['compile_returncode'] == 0
    assert sha(u['object']) == rec['object']['sha256']
    body = {k:v for k,v in rec.items() if k != 'receipt_digest_sha256'}
    assert hashlib.sha256(json.dumps(body, sort_keys=True, separators=(',', ':'), ensure_ascii=True).encode()).hexdigest() == rec['receipt_digest_sha256']
    for row in rec['sources']+rec['headers']:
        if row['origin'] != 'git': continue
        assert row['commit'] == u.get('compiled_source_commit', manifest['source_commit'])
        assert row['git_blob_sha256'] == row['sha256_before'] == row['sha256_after'] == sha(object_cache.resolve_receipt_path(row, Path(u['object']).parents[1])), row['git_path']
        headers.setdefault(row['git_path'], set()).add(row['git_blob_sha256'])
    proofs.append(dict(name=u['name'], object=u['object'], sha256=sha(u['object']), receipt=u['receipt'], receipt_sha256=sha(u['receipt'])))
    objects.append(u['object'])
assert all(len(hashes) == 1 for hashes in headers.values())
selected = load(R/'out/t3602/objects/backend.cpp.o.receipt.json')
abi = {x['git_path']:x['git_blob_sha256'] for x in selected['headers'] if x['git_path'].endswith(('t8_frame_profile.h', 'lift_vc_profile.h'))}
assert abi and all(headers[path] == {digest} for path,digest in abi.items())
text = subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm', '-A', '-C', '-S', *objects], text=True)
snapshots = [line for line in text.splitlines() if line.endswith(' T8::Profile::snapshots')]
assert snapshots and all(int(line.split()[-3], 16) == 0x480 for line in snapshots), snapshots
providers = [line for line in text.splitlines() if line.endswith(' T lift_vc_presentation_snapshot')]
assert len(providers) == 1
required = ['renderer/base133/layers/01/t3157_hooks.h', 'renderer/base133/layers/01/t3018_profile.h', 'renderer/base133/base/common/types.h']
assert all(path in headers for path in required), [path for path in required if path not in headers]
registry = load(here/'providers.json'); assert not registry['pending']
result = dict(status='PASS_RENDERER_CONFIGURATION_AND_INPUT_ABI_ONLY', source_commit=manifest['source_commit'], units=105, objects=proofs, unique_dependency_paths=len(headers), shared_control_abi=abi, snapshots_bytes=0x480, snapshot_consumers=snapshots, unique_strong_presentation_provider=providers, required_header_identity={path:next(iter(headers[path])) for path in required}, provider_registry_sha256=sha(here/'providers.json'), bound_providers=registry['providers'], pending=['complete source build', 'final clean link and control comparison', 'check_nro and final relocated ISA'], full_build=False, corpus_regenerated=False)
result['delivery_commit'] = delivery_commit
result['delivery_source_and_effective_renderer_configuration_equivalent'] = True
(O/'renderer-contract.json').write_text(json.dumps(result, indent=2)+'\n')
print('PASS renderer configuration, 105 receipts, unique dependency bytes, selected 0x480 ABI and unique strong provider')
