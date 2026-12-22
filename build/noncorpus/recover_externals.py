"""Import the exact selected external sources and pinned generated headers."""
import hashlib, json, os, subprocess
from pathlib import Path

W = Path(__file__).resolve().parents[2]
R = Path(os.environ.get('O2O_ROOT', W)).resolve()
U = Path('/home/icasula/e3-t5-f952-20261123/upstream')
BUILD = U.parent/'build'
DEST = W/'third_party/noncorpus'
pins = dict(glslang='ba1640446f3826a518721d1f083f3a8cca1120c3', sirit='282083a595dcca86814dedab2f2b0363ef38f1ec', spdlog='b8944a4bcd478ee03375c9c50dc8d6c741f43f7b', miniz='174573d60290f447c13a2b1b3405de2b96e27d6c')
def sha(b): return hashlib.sha256(b).hexdigest()
def git(repo, *args): return subprocess.check_output(['git', '-C', str(repo), *args])
def load(p): return json.loads(Path(p).read_text())
plan = load(R/'out/t3621/plan.json')
units = [u for u in plan['units'] if str(U/'externals')+'/' in u['source']]
assert len(units) == 82
inputs = load(R/'out/t1958-rebuild/final-inputs.json')['inputs']
rows = []; repos = dict(pins)
def put(rel, data, **origin):
    dest = DEST/rel; dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists(): assert dest.read_bytes() == data, ('existing different import', rel)
    else: dest.write_bytes(data)
    rows.append(dict(path=str(dest.relative_to(W)), sha256=sha(data), **origin))
for name, commit in pins.items():
    repo = U/'externals'/name
    assert git(repo, 'rev-parse', 'HEAD').decode().strip() == commit
    sources = {str(Path(u['source']).relative_to(repo)) for u in units if Path(u['source']).is_relative_to(repo)}
    files = git(repo, 'ls-tree', '-r', '--name-only', commit).decode().splitlines()
    chosen = [f for f in files if f in sources or Path(f).suffix in ('.h', '.hpp', '.hxx', '.inc', '.inl') or any(s in Path(f).name.lower() for s in ('license', 'copying', 'copyright'))]
    for f in chosen:
        blob = git(repo, 'show', commit+':'+f)
        assert (repo/f).read_bytes() == blob, ('dirty external input', name, f)
        put(name+'/'+f, blob, upstream_repo=str(repo), upstream_commit=commit, upstream_path=f)
    for u in units:
        if Path(u['source']).is_relative_to(repo): assert sha(Path(u['source']).read_bytes()) == u['source_sha256'], u['name']
# The nested SPIR-V dependency is separately versioned; preserve its license and exact used headers.
spirv = U/'externals/sirit/externals/SPIRV-Headers'
commit = git(spirv, 'rev-parse', 'HEAD').decode().strip(); repos['SPIRV-Headers'] = commit
files = git(spirv, 'ls-tree', '-r', '--name-only', commit).decode().splitlines()
for f in files:
    if f.startswith('include/') or any(s in Path(f).name.lower() for s in ('license', 'copying', 'copyright')):
        b = git(spirv, 'show', commit+':'+f)
        put('sirit/externals/SPIRV-Headers/'+f, b, upstream_repo=str(spirv), upstream_commit=commit, upstream_path=f)
special = [i for i in inputs if any(s in i['path'] for s in ('/fmt-src/include/fmt/', '/cmake_pch.hxx', '/miniz_export.h', '/glslang/build_info.h'))]
assert len(special) == 11
for item in special:
    path = Path(item['path']); b = path.read_bytes(); assert sha(b) == item['sha256_before'] == item['sha256_after']
    if '/fmt-src/' in str(path): rel = 'fmt/'+str(path).split('/fmt-src/')[1]
    elif path.name == 'build_info.h': rel = 'generated/include/glslang/build_info.h'
    elif path.name == 'miniz_export.h': rel = 'generated/include/miniz_export.h'
    else:
        rel = 'generated/include/glslang_pch.hxx'
        original = b
        b = b.replace((str(U/'externals/glslang')+'/').encode(), b'')
        put('generated/original/cmake_pch.hxx', original, historical_path=str(path), historical_sha256=sha(original))
    put(rel, b, historical_path=str(path), historical_sha256=item['sha256_after'], transformation='absolute glslang include prefix removed' if path.name=='cmake_pch.hxx' else 'exact bytes')
fmt = BUILD/'_deps/fmt-src'
for f in fmt.iterdir():
    if f.is_file() and any(s in f.name.lower() for s in ('license', 'copying', 'copyright')): put('fmt/'+f.name, f.read_bytes(), historical_path=str(f))
# Check all historical header pins under imported trees, not just the eleven special inputs.
checked = 0
for item in inputs:
    path = Path(item['path'])
    for name in pins:
        repo = U/'externals'/name
        if path.is_relative_to(repo):
            imported = DEST/name/path.relative_to(repo)
            assert imported.exists() and sha(imported.read_bytes()) == item['sha256_after'], str(path)
            checked += 1
report = dict(upstream_pins=repos, files=rows, selected_units=82, historical_header_pins_checked=checked, special_inputs=11, fmt_headers=8, corpus_regenerated=False)
(W/'build/noncorpus/external-pins.json').write_text(json.dumps(report, indent=2)+'\n')
print(json.dumps(dict(files=len(rows), upstream_pins=repos, historical_header_pins_checked=checked)))
