"""Verify the existing T3639 build and bind it without rebuilding or testing graphics."""
import ast, hashlib, json, os, struct, subprocess
from pathlib import Path
R = Path(os.environ.get('O2O_ROOT', Path(__file__).resolve().parents[2])).resolve()
HERE = Path(__file__).resolve().parent
O = R/'out/t3639/r4'; E = R/'out/t3622/r1'
def load(p): return json.loads(Path(p).read_text())
def sha(p):
    with Path(p).open('rb') as f: return hashlib.file_digest(f, 'sha256').hexdigest()
def digest(b): return hashlib.sha256(b).hexdigest()
d = load(R/'out/t3639/delivery.json')
assert d['recipe_commit'] == '9a49c9769d6adcc03edd30696465835f9cd7b2bf'
lib = O/'driver/lib/libouncevk.a'
assert sha(lib) == d['library_sha256'] == 'a6ac6f045b11006cf4cee14b6280e424ee8fdba0f146f348329c6e51ac6bc84e'
assert lib.stat().st_size == d['bytes'] == 23118190
for name, expected in d['artifacts'].items(): assert sha(O/name) == expected, name
receipts = load(O/'compile-receipts.json')
assert len(receipts['records']) == d['compile_records'] == 1383
assert sum(row.get('rust', False) for row in receipts['records']) == d['rust_records'] == 16
assert len(receipts['dependencies']) == d['dependencies'] == 2855 and not receipts['missing'] and not d['missing']
assert sha(O/'rebuild-receipt.py') == receipts['recipe_sha256']
same_recipe_ast = ast.dump(ast.parse((O/'rebuild-receipt.py').read_bytes())) == ast.dump(ast.parse((HERE.parent/'ouncevk/rebuild.py').read_bytes()))
assert same_recipe_ast, 'delivered rebuild recipe changed beyond formatting/comments'
lockpath = HERE.parent/'ouncevk/inputs.lock.json'; lock = load(lockpath)
for path, expected in lock['files'].items(): assert sha(path) == expected, path
inputs = load(O/'inputs.json'); sdk = inputs['sdk']; sdkroot = Path(sdk['path'])
assert {str(p.relative_to(sdkroot)) for p in sdkroot.rglob('*') if p.is_file()} == set(sdk['files'])
for path, expected in sdk['files'].items(): assert sha(sdkroot/path) == expected, path
assert sha(sdkroot/'lib/libounce.a') == 'd61f7706841512fef961010114b56d226a0ac2d2a6c12287d2d65ddee929bd71'
# Verify archived source identities from the declared canonical driver Git objects.
source = load(O/'sources.json'); commit = d['driver_commit']
assert commit == source['commit'] == '68c926c2a31b6cf05e7c10df814d878ef84247cf'
repo = Path('/home/icasula/e3-ouncevk'); git = ['git', '-C', str(repo)]
entries = subprocess.check_output(git+['ls-tree', '-r', '-z', commit]).split(b'\0')
tree = {}
for entry in entries:
    if not entry: continue
    head, name = entry.split(b'\t', 1); mode, kind, oid = head.split()
    if kind == b'blob': tree[name.decode()] = (mode.decode(), oid.decode())
assert len(source['files']) == len(tree) == d['tracked_sources'] == 12939
process = subprocess.Popen(git+['cat-file', '--batch'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
for row in source['files']:
    assert row['matches_blob'] and tree[row['path']] == (row['mode'], row['blob'])
    process.stdin.write((row['blob']+'\n').encode()); process.stdin.flush()
    head = process.stdout.readline().split(); assert head[0].decode() == row['blob'] and head[1] == b'blob'
    data = process.stdout.read(int(head[2])); assert process.stdout.read(1) == b'\n'
    assert digest(data) == row['sha256'], row['path']
process.stdin.close(); assert process.wait() == 0
nm = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm'
def exports(path):
    text = subprocess.check_output([nm, '-g', '--defined-only', str(path)], text=True)
    return sorted(line.split()[-2:] for line in text.splitlines() if len(line.split()) >= 3)
symbols = exports(lib)
assert symbols == load(O/'exports.json')['symbols'] == exports(R/'out/t2602/driver/lib/libouncevk.a')
assert load(O/'exports.json')['identical']
raw = lib.read_bytes(); at = 8; assert raw[:8] == b'!<arch>\n'
while at < len(raw):
    size = int(raw[at+48:at+58]); body = raw[at+60:at+60+size]
    if body.startswith(b'\x7fELF'): break
    at += 60+size+(size&1)
else: raise AssertionError('no packaged ELF member')
off = struct.unpack_from('<Q', body, 40)[0]; ent, num, strings = struct.unpack_from('<HHH', body, 58)
headers = [struct.unpack_from('<IIQQQQIIQQ', body, off+i*ent) for i in range(num)]
h = headers[strings]; names = body[h[4]:h[4]+h[5]]
sections = {names[h[0]:].split(b'\0', 1)[0].decode():body[h[4]:h[4]+h[5]] for h in headers}
cache = {}
for name, opcode in [('native_mem_sync_to_gpu',0xd50b7a20), ('native_mem_sync_from_gpu',0xd50b7e20), ('native_host_mem_sync_to_gpu',0xd50b7a20), ('native_host_mem_sync_from_gpu',0xd50b7e20)]:
    words = [w[0] for w in struct.iter_unpack('<I', sections['.text.'+name])]
    assert any(w&0xffffffe0 == opcode for w in words) and 0xd5033f9f in words, name
    cache[name] = dict(opcode=hex(opcode), dsb_sy=True)
assert cache == load(O/'cache-contract.json') == d['cache_contract']
result = load(O/'result.json'); generated = load(O/'generated.json')
assert digest(result['git_sha1'].encode()) == generated['src/git_sha1.h']
assert '(git-68c926c2a3)' in result['git_sha1'] and '(git-a904c24b81)' in result['old_git_sha1']
assert b'(git-68c926c2a3)' in raw
binding = dict(status='PASS_OUNCEVK_BINDING_ONLY', provider=dict(path=str(lib), sha256=sha(lib), bytes=lib.stat().st_size, source_commit=commit, recipe='build/ouncevk/rebuild.py', recipe_commit=d['recipe_commit'], scope='Source-built T3639 driver; SDK retained and verified by bytes'), delivery_receipt=dict(path=str(R/'out/t3639/delivery.json'), sha256=sha(R/'out/t3639/delivery.json')), archived_artifacts=d['artifacts'], source_blobs_verified=len(tree), compile_records=len(receipts['records']), rust_records=16, dependency_records=2855, locked_files_verified=len(lock['files']), final_lock_sha256=sha(lockpath), recorded_build_lock_sha256=receipts['lock_sha256'], sdk_files_verified=len(sdk['files']), sdk_source_version=lock['sdk_source_version'], exports_identical=True, cache_contract=cache, identity=dict(regenerated=result['git_sha1'].strip(), historical=result['old_git_sha1'].strip(), explanation='git_sha1.h is generated from the declared 68c926c2 driver checkout. The historical package retained a904c24b81 metadata; the rebuild regenerates truthful identity rather than copying that generated header.'), limitations=[d['temporary_loss'], 'Archived intermediate/dependency associations verified by receipt hashes; vanished temporary objects are not independently rehashed', 'SDK byte identity does not establish SDK source provenance', 'Full link, image equivalence and final relocated ISA remain pending'], rebuilt_here=False)
(HERE/'ouncevk-provider.json').write_text(json.dumps(binding, indent=2)+'\n')
(E/'ouncevk-binding.json').write_text(json.dumps(binding, indent=2)+'\n')
print('PASS OunceVK: artifact, 12939 source blobs, SDK bytes, exports and four cache operations; no rebuild')
