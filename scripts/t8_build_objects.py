"""Incremental devkitA64 object build in ext4; keep per-TU commands/logs."""
from pathlib import Path
import subprocess,json,concurrent.futures,hashlib,os,sys
root=Path.home()/'e3-t8-videocore-20261123';u=Path.home()/'e3-t5-f952-20261123/upstream'
config=json.loads((root/'toolchain-flags.json').read_text());flags=config['flags']+['-D__SWITCH2__'];cc=config['cc']
exclusions={'vk_presenter.cpp','renderdoc.cpp'}
video=[p for p in (u/'src/video_core').rglob('*.cpp') if p.name not in exclusions and 'host_passes' not in p.parts]
shader=list((u/'src/shader_recompiler').rglob('*.cpp'))
sirit=list((u/'externals/sirit/src').rglob('*.cpp'))
sources=video+shader+sirit
if '--with-srt' not in sys.argv:sources=[p for p in sources if p.name!='flatten_extended_userdata_pass.cpp']
if '--failed-only' in sys.argv:
 prior=json.loads((root/'object-results.json').read_text());failed={r['original'] for r in prior if r['exit']!=0};sources=[p for p in sources if str(p) in failed and p.name!='flatten_extended_userdata_pass.cpp']
flags=flags+['-I'+str(u/'externals/sirit/src'),'-include',str(root/'include/t8_guest_memory.h')]
include_digest=hashlib.sha256(b''.join(p.read_bytes() for p in sorted((root/'include').rglob('*.h')))).hexdigest()
(root/'source-manifest.json').write_text(json.dumps(dict(video_core=[str(p.relative_to(u)) for p in video],shader=[str(p.relative_to(u)) for p in shader],sirit=[str(p.relative_to(u)) for p in sirit]),indent=2))
obj=root/'objects';logs=root/'object-logs';obj.mkdir(exist_ok=True);logs.mkdir(exist_ok=True)
results=[]
def compile_one(original):
 rel=original.relative_to(u);overlay=root/str(rel);source=overlay if overlay.exists() else original
 name=str(rel).replace('/','__');output=obj/(name+'.o');log=logs/(name+'.log')
 digest=hashlib.sha256(source.read_bytes()+json.dumps(flags).encode()+include_digest.encode()).hexdigest();stamp=obj/(name+'.sha256')
 if output.exists() and stamp.exists() and stamp.read_text()==digest:return dict(source=str(source),original=str(original),exit=0,cached=True)
 cmd=[cc,*flags,'-MMD','-MP','-c',str(source),'-o',str(output)]
 r=subprocess.run(cmd,capture_output=True,text=True);log.write_text(r.stdout+r.stderr)
 if r.returncode==0:stamp.write_text(digest)
 return dict(source=str(source),original=str(original),command=cmd,exit=r.returncode,log=str(log))
print('sources',len(video),len(shader),len(sirit),flush=True)
with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
 for r in pool.map(compile_one,sources):
  results.append(r);(root/('retry-results.json' if '--failed-only' in sys.argv else 'object-results.json')).write_text(json.dumps(results,indent=2));print(Path(r['source']).name,r['exit'],flush=True)
print('failed',sum(r['exit']!=0 for r in results),flush=True)
