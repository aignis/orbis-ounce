"""Recheck artifacts and record the libgcc header/SDK dependency closure."""
import json,sys,subprocess,hashlib
sys.dont_write_bytecode=True
from pathlib import Path
from build import sha,elf,symbols,TC

o=Path(sys.argv[1]);p=o/'receipt.json';d=json.loads(p.read_text())
assert d['status']=='PASS_TARGETED_REBUILD'
for path,row in d['sources'].items(): assert sha(path)==row['sha256']==row['blob_sha256']
for row in d['profiler']:
    assert sha(o/row['member'])==row['sha256']
    for dep in row['dependencies']: assert sha(dep['path'])==dep['sha256']
    assert row['allocated_sections_equal'] and row['defined_symbols_equal']
assert sha(o/'libguest_profiler_switch.a')==d['profiler_sha256']
lr=d['libgcc'];assert sha(o/'libgcc/libgcc.a')==lr['private_sha256']
assert sha(o/'libgcc/unwind-dw2.o')==lr['object_sha256']
assert lr['changed_members']==['unwind-dw2.o/'] and lr['unchanged_members']==407
cmd=lr['compile'];assert cmd[-4]=='-c' and cmd[-2]=='-o'
deps=subprocess.check_output(cmd[:-4]+['-M',cmd[-3]],text=True).replace('\\\n',' ').split(':',1)[1].split()
d['libgcc_dependencies']=[dict(path=str(Path(x).resolve()),sha256=sha(x)) for x in sorted(set(deps))]
d['libgcc_historical_archive_equal']=lr['private_sha256']=='8c0b9ef883abc9db134c03b50573abf2d509edc93b325978717736dcc087f8d0'
d['libgcc_historical_object_equal']=lr['object_sha256']=='ac30395e6ac9503da227c79b3d65428a069ed659915116f520fdd57af6cbad2b'
historical=Path('/mnt/v/masseffect/me1-sw2/out/t1417-unwinder-nosve/unwind-dw2.o')
assert sha(historical)=='ac30395e6ac9503da227c79b3d65428a069ed659915116f520fdd57af6cbad2b'
assert elf(historical)==elf(o/'libgcc/unwind-dw2.o')
assert symbols(historical)==symbols(o/'libgcc/unwind-dw2.o')
d['libgcc_historical_allocated_sections_equal']=True
d['libgcc_historical_defined_symbols_equal']=True
d['recipe_files']={str(x.relative_to(Path(__file__).parent)):sha(x) for x in Path(__file__).parent.rglob('*') if x.is_file() and '__pycache__' not in str(x)}
p.write_text(json.dumps(d,indent=2)+'\n')
print('PASS artifact and source hashes; SDK closure recorded; no final-link or graphical PASS')
