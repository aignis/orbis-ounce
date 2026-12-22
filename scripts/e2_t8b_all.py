#!/usr/bin/env python3
"""Keep WSL alive for the /tmp bank and persist evidence before exiting."""
import hashlib, json, shutil, subprocess, sys, traceback
from pathlib import Path
root=Path(__file__).resolve().parents[1];source=Path(sys.argv[1]);base=Path(sys.argv[2]);evidence=Path(sys.argv[3]);evidence.mkdir(parents=True,exist_ok=False)
def run(name,args):
 with (evidence/(name+'.log')).open('w') as f:
  p=subprocess.run([sys.executable,str(root/'scripts'/args[0]),*map(str,args[1:])],stdout=f,stderr=subprocess.STDOUT)
 if p.returncode:raise RuntimeError(f'{name} failed with {p.returncode}')
try:
 run('prepare',['e2_t8b_gate_prepare.py',source,base])
 run('dispatch',['e2_t8b_dispatch_run.py',base])
 run('gate',['e2_t8b_gate_run.py',base,'validated-run'])
except Exception:
 (evidence/'error.txt').write_text(traceback.format_exc());raise
finally:
 for name in ['build.json','build.log','mock-build.log','dispatch-test/tier0.log','dispatch-test/tier1.log','dispatch-test/tier0.trace','dispatch-test/tier1.trace','validated-run/gate/0/qemu.log','validated-run/gate/0/result.json','validated-run/gate/summary.json']:
  f=base/name
  if f.exists():
   dest=evidence/name;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(f,dest)
 for name in ['build/lift-host','mock-build/lift-host','validated-run/gate/0/lift-host','guest_image.bin']:
  f=base/name
  if f.exists():
   h=hashlib.sha256()
   with f.open('rb') as src:
    for block in iter(lambda:src.read(1024*1024),b''):h.update(block)
   (evidence/(name.replace('/','_')+'.sha256')).write_text(h.hexdigest()+'\n')
