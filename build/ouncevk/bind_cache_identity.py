"""Bind T3678 rebuilt cache-compatible OunceVK; keep other providers unchanged."""
import json,hashlib,subprocess
from pathlib import Path
W=Path(__file__).resolve().parents[2];R=Path('/mnt/v/masseffect/me1-sw2');O=R/'out/t3678/ouncevk-r3'
def load(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
x=load(O/'result.json');identity=load(O/'cache-identity.json');lib=O/'driver/lib/libouncevk.a';assert sha(lib)==x['library_sha256'];assert x['commit']=='68c926c2a31b6cf05e7c10df814d878ef84247cf';assert x['exports_identical']
for p,row in identity['generated'].items():
 assert sha(Path('/tmp/me1-build/t3678-r3/build')/p)==row['sha256'];assert row['content'].split(' ',2)[2].strip().strip('"').encode()+b'\0' in lib.read_bytes()
assert x['git_sha1'].strip()=='#define MESA_GIT_SHA1 " (git-a904c24b81)"'
receipts=load(O/'compile-receipts.json');assert not receipts['missing'];assert all(row['matches_blob'] for row in load(O/'sources.json')['files'])
provider=dict(path=str(lib),sha256=sha(lib),bytes=lib.stat().st_size,source_commit=x['commit'],recipe='build/ouncevk/rebuild.py',scope='T3678 source reconstruction with effective T2602 cache identities; SDK/Rust/generated provenance limits retained')
binding=dict(status='PASS_OUNCEVK_BINDING_ONLY',provider=provider,cache_identity=identity,build_result=x,artifacts={n:sha(O/n) for n in ['result.json','cache-identity.json','compile-receipts.json','sources.json','inputs.json','commands.json','exports.json','cache-contract.json']})
(W/'build/noncorpus/ouncevk-provider.json').write_text(json.dumps(binding,indent=2)+'\n')
p=W/'build/noncorpus/providers.json';c=load(p);old=c['providers']['libouncevk.a'];c['providers']['libouncevk.a']=provider;c['ouncevk_binding']=dict(path=str(O/'binding.json'),sha256=None,previous_provider=old);(O/'binding.json').write_text(json.dumps(binding,indent=2)+'\n');c['ouncevk_binding']['sha256']=sha(O/'binding.json');p.write_text(json.dumps(c,indent=2)+'\n');print('PASS cache-compatible binding',sha(lib))
