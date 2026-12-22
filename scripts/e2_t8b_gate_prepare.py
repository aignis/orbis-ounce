#!/usr/bin/env python3
"""Build separate host gate binaries from the previously validated ext4 corpus."""
import json, os, subprocess, sys
from pathlib import Path
root=Path(__file__).resolve().parents[1]
source=Path(sys.argv[1]).resolve()
base=Path(sys.argv[2]).resolve()
if base.exists(): raise SystemExit('output already exists')
manifest=base.parent/(base.name+'-corpus.map')
paths=sorted((source/'corpus').glob('code_*.o'))+[source/'corpus/guest_modules_synth.o']
if len(paths)!=466: raise SystemExit('expected 466 corpus objects')
manifest.write_text(''.join('LOAD '+str(p)+'\n' for p in paths))
args=[sys.executable,str(root/'scripts/e2_ext4_bench.py'),'--root',str(root),'--artifacts',str(source/'artifacts'),'--map',str(manifest),'--image',str(source/'guest_image.bin'),'--dir',str(base),'--jobs','2','--revision','e2-t8b-switch2-requirements+working','setup']
print('SETUP',json.dumps(args),flush=True); subprocess.run(args,check=True)
result=json.loads((base/'build.json').read_text()); command=result['command'][:]
command=[x.replace(str(base/'build'),str(base/'mock-build')) if x.startswith('BUILD=') else x for x in command]
command.append('VC_MOCK=1')
(base/'mock-build').mkdir(exist_ok=True)
print('MOCK_BUILD',json.dumps(command),flush=True)
with (base/'mock-build.log').open('w') as f: subprocess.run(command,cwd=base/'src/runtime/host',stdout=f,stderr=subprocess.STDOUT,check=True)
print('PREPARE_PASS',flush=True)
