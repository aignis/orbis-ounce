#!/usr/bin/env python3
# Independent19-derived candidate: only growth policy + extra range telemetry.
import argparse,hashlib,json,subprocess,shutil,sys
from pathlib import Path
p=argparse.ArgumentParser()
for name in ['source','base-manifest','archive','output']:p.add_argument('--'+name,type=Path,required=True)
a=p.parse_args();r=Path(__file__).resolve().parents[1];a.output.mkdir(parents=True,exist_ok=False)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
assert sha(a.archive)=='04aa67bcc77f4a2db549291b17d43d5202337358a877f08d4d04f1188a746265', 'expected exact19 archive'
def run(cmd,**kw):return subprocess.run([str(x) for x in cmd],check=True,**kw)
run([sys.executable,r/'scripts/t209_growth_overlay.py','--source',a.source,'--output',a.output/'overlay'])
base=json.loads(a.base_manifest.read_text());objects=[];receipts=[]
for rel in ['buffer_cache/buffer_cache.cpp','buffer_cache/buffer.cpp']:
 member='src__video_core__'+rel.replace('/','__')+'.o'
 original=next(x['command'] for x in base['objects'] if x['command'][-1].endswith(member));flags=original[1:original.index('-c')]
 flags=['-I'+str(r/'renderer/switch_videocore/diagnostics'),*flags]
 obj=a.output/member;source=a.output/'overlay/src/video_core'/rel;cmd=[original[0],*flags,'-c',str(source),'-o',str(obj)]
 with (a.output/(member+'.log')).open('w') as f:run(cmd,stdout=f,stderr=subprocess.STDOUT)
 objects.append(obj);receipts.append({'source':str(source),'source_sha256':sha(source),'object_sha256':sha(obj),'command':cmd})
ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar';lib=a.output/'libshadps4_videocore_sw2.a';shutil.copyfile(a.archive,lib)
names=subprocess.check_output([ar,'t',str(lib)],text=True).splitlines();assert all(obj.name in names for obj in objects)
run([ar,'r',lib,*objects]);run([ar,'s',lib]);assert names==subprocess.check_output([ar,'t',str(lib)],text=True).splitlines()
changed=[]
for name in names:
 before=subprocess.check_output([ar,'p',str(a.archive),name]);after=subprocess.check_output([ar,'p',str(lib),name])
 if before!=after:changed.append(name)
assert sorted(changed)==sorted(obj.name for obj in objects)
manifest={'base_sha256':sha(a.archive),'archive_sha256':sha(lib),'changed_members':changed,'objects':receipts,'mechanism':'adaptive optional growth only; no T198 preallocation drain, no active eviction'}
(a.output/'manifest.json').write_text(json.dumps(manifest,indent=2));print(json.dumps({'archive_sha256':manifest['archive_sha256'],'changed_members':changed},indent=2))
