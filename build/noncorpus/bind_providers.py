"""Bind fresh T3637 provider builds and existing T3640 tests; never rerun QEMU."""
import hashlib, json, os, subprocess
from pathlib import Path
R = Path(os.environ.get('O2O_ROOT', Path(__file__).resolve().parents[2])).resolve()
HERE = Path(__file__).resolve().parent
def sha(path):
    with Path(path).open('rb') as stream: return hashlib.file_digest(stream, 'sha256').hexdigest()
def load(path): return json.loads(Path(path).read_text())
O = R/'out/t3637'; d = load(O/'receipt.json'); q = load(R/'out/t3640/receipt.json')
assert d['status'] == 'PASS_TARGETED_REBUILD' and q['status'] == 'PASS' and q['returncode'] == 0
assert q['object_sha256'] == d['libgcc']['object_sha256'] == sha(O/'libgcc/unwind-dw2.o') == '588e7f462093ff5d7bdb1100bfaadef570925ccfa1980ea7b5248c4ea5378303'
assert q['archive_sha256'] == d['libgcc']['private_sha256'] == sha(O/'libgcc/libgcc.a')
assert d['libgcc']['changed_members'] == ['unwind-dw2.o/'] and d['libgcc']['unchanged_members'] == 407
assert d['libgcc_historical_allocated_sections_equal'] and d['libgcc_historical_defined_symbols_equal']
for path, row in d['sources'].items():
    blob = subprocess.check_output(['git', '--git-dir='+str(R/'.git'), 'show', row['commit']+':'+row['path']])
    assert sha(path) == row['sha256'] == row['blob_sha256'] == hashlib.sha256(blob).hexdigest()
for row in d['profiler']:
    assert sha(O/row['member']) == row['sha256']
    assert row['allocated_sections_equal'] and row['defined_symbols_equal']
    for dep in row['dependencies']: assert sha(dep['path']) == dep['sha256']
for dep in d['libgcc_dependencies']: assert sha(dep['path']) == dep['sha256']
assert sha(O/'libguest_profiler_switch.a') == d['profiler_sha256']
assert not d['configuration']['enabled']
providers = {
    'libguest_profiler_switch.a': dict(path=str(O/'libguest_profiler_switch.a'), sha256=d['profiler_sha256'], scope='Four fresh compiled members; loaded sections and exports equal control OFF profiler', source_commits=sorted({r['source']['commit'] for r in d['profiler']})),
    'libgcc.a': dict(path=str(O/'libgcc/libgcc.a'), sha256=q['archive_sha256'], scope='Fresh unwind-dw2.o; 407 unmodified installed SDK members explicitly frozen', changed_member_sha256=q['object_sha256'], installed_sdk_sha256=d['libgcc']['installed_sha256']),
}
result = dict(status='PASS_TWO_PROVIDER_BINDINGS_ONLY', providers=providers, build_recipe='scripts/t3637/build.py', rebuild_recipe_commit='27269f451372c3245ba1ea8195eb983d2fc41f78', build_receipt=dict(path=str(O/'receipt.json'), sha256=sha(O/'receipt.json')), unwinder_tests=dict(path=str(R/'out/t3640/receipt.json'), sha256=sha(R/'out/t3640/receipt.json'), commit='5ba5efde3b08322497d666c17216cbf128882d90', repeated=False), pending=['libouncevk.a'], full_build=False)
ounce_path = HERE/'ouncevk-provider.json'
if ounce_path.exists():
    ounce = load(ounce_path); assert ounce['status'] == 'PASS_OUNCEVK_BINDING_ONLY'
    assert sha(ounce['provider']['path']) == ounce['provider']['sha256'] == 'a6ac6f045b11006cf4cee14b6280e424ee8fdba0f146f348329c6e51ac6bc84e'
    result['providers']['libouncevk.a'] = ounce['provider']
    result.update(status='PASS_THREE_PROVIDER_BINDINGS_ONLY', pending=[], ouncevk_binding=dict(path=str(R/'out/t3622/r1/ouncevk-binding.json'), sha256=sha(R/'out/t3622/r1/ouncevk-binding.json')))
(HERE/'providers.json').write_text(json.dumps(result, indent=2)+'\n')
out = R/'out/t3622/r1/providers.json'; out.write_text(json.dumps(result, indent=2)+'\n')
print('PASS provider bindings', len(result['providers']), 'pending', result['pending'], '; existing tests reused')
