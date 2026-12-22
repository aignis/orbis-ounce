"""Compile only the 82 pinned external units with the common Ninja graph."""
import argparse, datetime, json, os, subprocess, time
from pathlib import Path

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--build', type=Path, required=True)
ap.add_argument('--evidence', type=Path, required=True)
ap.add_argument('--jobs', type=int, default=12)
ap.add_argument('--group', choices=['external', 'renderer'], default='external')
ap.add_argument('--object-cache', type=Path)
a = ap.parse_args()
manifest = json.loads((a.evidence/'configured-inputs.json').read_text())
prefix, expected = ('third_party/noncorpus/', 82) if a.group == 'external' else ('renderer/', 105)
units = [u for u in manifest['units'] if u['source'].startswith(prefix)]
assert len(units) == expected
command = ['ninja', '-d', 'keepdepfile', '-C', str(a.build), '-j'+str(a.jobs), '-k0', *[u['object'] for u in units]]
environment = dict(os.environ)
if a.object_cache:
    cache_receipt = json.loads((a.object_cache/'receipt.json').read_text())
    assert cache_receipt['commit'] == manifest['source_commit'] and cache_receipt['tree_identical']
    environment['GIT_OBJECT_DIRECTORY'] = str(a.object_cache.resolve())
    if cache_receipt.get('git_metadata'): environment['GIT_DIR'] = cache_receipt['git_metadata']
start = time.monotonic(); utc = datetime.datetime.now(datetime.timezone.utc).isoformat(); samples = []
with (a.evidence/(a.group+'-build.log')).open('w') as log:
    process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT, env=environment)
    while process.poll() is None:
        present = sum(Path(u['object']).exists() for u in units)
        memory = next(l.strip() for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemAvailable:'))
        sample = dict(elapsed_s=round(time.monotonic()-start, 2), objects_present=present, memory=memory)
        samples.append(sample); print(json.dumps(sample), flush=True)
        try: process.wait(timeout=10)
        except subprocess.TimeoutExpired: pass
passed = []; failures = []
for u in units:
    receipt = Path(u['receipt'])
    if not receipt.exists(): failures.append(u['name']); continue
    rec = json.loads(receipt.read_text())
    if rec['compile_returncode'] != 0: failures.append(u['name']); continue
    assert rec['sources'][0]['commit'] == u.get('compiled_source_commit', manifest['source_commit'])
    assert rec['sources'][0]['git_blob_sha256'] == rec['sources'][0]['sha256_before'] == rec['sources'][0]['sha256_after'] == u['source_sha256']
    passed.append(u['name'])
result = dict(status='PASS_'+a.group.upper()+'_COMPILE_ONLY' if process.returncode == 0 and not failures else 'FAIL_'+a.group.upper()+'_COMPILE', source_commit=manifest['source_commit'], started_utc=utc, compilation_s=time.monotonic()-start, jobs=a.jobs, passed=passed, failed=failures, samples=samples, full_build=False, linked=False, corpus_regenerated=False)
if not failures and process.returncode == 0:
    probe = subprocess.run(['ninja', '-n', '-C', str(a.build), *[u['object'] for u in units]], capture_output=True, text=True)
    assert probe.returncode == 0 and 'no work to do' in probe.stdout, probe.stdout
    result['incremental_noop'] = True
if a.object_cache: result['git_object_cache'] = cache_receipt
(a.evidence/(a.group+'-result.json')).write_text(json.dumps(result, indent=2)+'\n')
print(result['status'], len(passed), 'PASS', len(failures), 'FAIL', flush=True)
raise SystemExit(process.returncode or bool(failures))
