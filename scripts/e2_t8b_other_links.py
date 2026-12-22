#!/usr/bin/env python3
"""Rebuild both established replay configurations in a separate snapshot."""
import hashlib,json,os,shutil,subprocess,sys
from pathlib import Path
root=Path(__file__).resolve().parents[1];old=Path('/var/tmp/e1-unified-nro-20261123/src');base=Path(sys.argv[1]).resolve()
if base.exists():raise SystemExit('output already exists')
base.mkdir(parents=True);src=base/'src'
subprocess.run(['cp','-a','--reflink=auto',str(old),str(src)],check=True)
for d in ('runtime','scripts','tools'):
 shutil.copytree(root/d,src/d,dirs_exist_ok=True,ignore=shutil.ignore_patterns('build*','__pycache__'))
env=dict(os.environ,DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64',TMPDIR=str(base));env['PATH']='/opt/devkitpro/devkitA64/bin:'+env['PATH']
common=['make','-f','Makefile.runtime-lift','-j2','GFX=1','GFX_BACKEND=replay','HEAP=1','NORING=1','DEFINES=-DLIFT_NOLOG -DME1_FAST_HLE=1','SWITCH_CORPUS_RSP=/mnt/v/masseffect/me1-sw2/out/t1-generic-spin-switch-corpus-20261123/switch-corpus.rsp','DUMP_ME1=/mnt/v/masseffect/UP0006-CUSA19500_00-METR000000000000-A0100-V0100/ME1']
results=[]
for name,ceiling,memtrace in [('ceiling',1,0),('replay',0,1)]:
 target='ME1-integration-'+('ceiling' if ceiling else 'gfx')
 cmd=common+[f'GFX_TARGET={target}',f'CEILING_SINK={ceiling}',f'MEMTRACE={memtrace}']
 with (base/(name+'-build.log')).open('w') as log:p=subprocess.run(cmd,cwd=src/'runtime/switch',env=env,stdout=log,stderr=subprocess.STDOUT)
 if p.returncode:raise SystemExit(f'{name} build failed: {p.returncode}')
 nro=src/'dist'/(target+'.nro')
 with (base/(name+'-check.log')).open('w') as log:p=subprocess.run([sys.executable,str(root/'scripts/check_nro.py'),str(nro)],stdout=log,stderr=subprocess.STDOUT)
 if p.returncode:raise SystemExit(f'{name} check_nro failed')
 h=hashlib.sha256()
 with nro.open('rb') as f:
  for b in iter(lambda:f.read(1048576),b''):h.update(b)
 results.append(dict(name=name,command=cmd,bytes=nro.stat().st_size,sha256=h.hexdigest(),check_nro='PASS'))
 print(name,'PASS',flush=True)
(base/'result.json').write_text(json.dumps(results,indent=2)+'\n')
