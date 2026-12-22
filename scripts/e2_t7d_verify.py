#!/usr/bin/env python3
"""Verify the two isolated Tier 2 gates and report comparable observations."""
import argparse, hashlib, json, re
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('--dir',type=Path,required=True)
a=p.parse_args(); root=a.dir
results=[]
for label,rel,expect in [('base','base-clean/ab-base-on/0',0),('tier2','tier2-final/ab-tier2-on/0',1)]:
    d=root/rel; result=json.loads((d/'result.json').read_text()); raw=(d/'qemu.log').read_bytes(); log=raw.decode(errors='replace')
    assert hashlib.sha256(raw).hexdigest()==result['log_sha256'],label
    assert result['returncode']==124 and not result['contaminated_pids'] and result['ime_data'],label
    assert 'IME_NAME opened backend=internal' in log and all(not x for x in result['failures'].values()),label
    assert f'ME1_FAST_TIER2={expect}' in result['command'] and 'ME1_FAST_HLE=1' in result['command'],label
    samples=[tuple(map(int,x)) for x in re.findall(r'E2_PROGRESS mono_ns=(\d+) blocks=(\d+) flips=(\d+) fast=(\d+)',log)]
    assert len(samples)>2,label
    flat=0.0; maxflat=0.0
    for a,b in zip(samples,samples[1:]):
        assert b[0]>a[0] and b[1]>=a[1] and b[2]>=a[2],label
        flat=flat+(b[0]-a[0])/1e9 if b[1:3]==a[1:3] else 0
        maxflat=max(maxflat,flat)
    assert maxflat<60,(label,maxflat)
    fast={k:int(v) for k,v in re.findall(r'E2_T7D_FAST name=(\S+) calls=(\d+)',log)}
    slow=[{'rank':int(rank),'name':name,'calls':int(n)} for rank,name,n in re.findall(r'E2_T7D_SLOW rank=(\d+) name=(\S+) calls=(\d+)',log)]
    assert len(fast)==7 and len(slow)==10,label
    assert (sum(fast.values())>0)==bool(expect),(label,fast)
    presses=len(re.findall(r'PAD_PERIODIC us=\d+ mask=0x4000',log));assert presses,label
    build=json.loads((d.parents[1]/'build.json').read_text())
    results.append({'name':label,'ime_seconds':result['ime_seconds'],'flips':result['ime_data']['flips'],
        'fast_total':result['ime_data']['fast_calls'],'tier2_calls':fast,'slow_top10':slow,
        'presses':presses,'max_flat_seconds':maxflat,'elf_sha256':build['exe_sha256'],
        'image_sha256':build['image_sha256'],'map_sha256':build['map_sha256'],'log_sha256':result['log_sha256']})
# Confirm both runs used byte-identical corpus objects, and audit the runtime-source delta.
def sha(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda:f.read(1024*1024),b''): h.update(chunk)
    return h.hexdigest()
base_corpus=root/'base-clean/corpus'; new_corpus=root/'tier2-final/corpus'
base_files=sorted(x.name for x in base_corpus.glob('*.o'))
assert len(base_files)==466 and base_files==sorted(x.name for x in new_corpus.glob('*.o'))
for name in base_files: assert sha(base_corpus/name)==sha(new_corpus/name),name
base_src=root/'base-clean/src/runtime'; new_src=root/'tier2-final/src/runtime'
files=sorted(x.relative_to(base_src) for x in base_src.rglob('*') if x.is_file())
assert files==sorted(x.relative_to(new_src) for x in new_src.rglob('*') if x.is_file())
delta=[str(x).replace('\\','/') for x in files if sha(base_src/x)!=sha(new_src/x)]
assert delta==['switch/source/lift_dispatch.c','switch/source/lift_fast_libc.c','switch/source/lift_heap.c'],delta
candidate=Path(__file__).resolve().parents[1]
for name in ('lift_fast_libc.c','lift_heap.c'):
    assert sha(candidate/'runtime/switch/source'/name)==sha(new_src/'switch/source'/name),name
assert sha(candidate/'scripts/gen_fast_trampoline.py')==sha(root/'tier2-final/src/scripts/gen_fast_trampoline.py')
source=(candidate/'runtime/switch/source/lift_dispatch.c').read_text()
old='uint64_t me1_diag_block(uint64_t block) { lift_quota_tick(); return block; }'
new='volatile uint64_t e2_guest_blocks; uint64_t me1_diag_block(uint64_t block) { __atomic_fetch_add(&e2_guest_blocks,1,__ATOMIC_RELAXED); lift_quota_tick(); return block; }'
assert source.count(old)==1 and source.replace(old,new)==(new_src/'switch/source/lift_dispatch.c').read_text()
print('CORPUS_IDENTICAL=466 RUNTIME_DELTA='+','.join(delta))
assert results[0]['image_sha256']==results[1]['image_sha256']
assert results[0]['map_sha256']==results[1]['map_sha256']
(root/'verified-tier2-results.json').write_text(json.dumps(results,indent=2)+'\n')
print(json.dumps(results,indent=2));print('E2_TIER2_AB_PASS')
