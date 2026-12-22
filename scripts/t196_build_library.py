#!/usr/bin/env python3
"""Compose diagnostic library for19 from exact18 archive, changing three TUs.
Inputs are the18 final/ordinary overlays and its commands.json; these remain
read-only. Rebuild/link the NRO normally; lift_session runtime is unchanged.
"""
import argparse,hashlib,json,subprocess,shutil,sys
from pathlib import Path
p=argparse.ArgumentParser()
for name in ['source','cache-source','commands','archive','output']:p.add_argument('--'+name,type=Path,required=True)
a=p.parse_args();r=Path(__file__).resolve().parents[1];a.output.mkdir(parents=True,exist_ok=False)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
assert sha(a.archive)=='6a23b7f43e3fed942dffd605e67908924e621e82be9e2027f13787ffebde2d38', 'expected exact18 archive'
def run(cmd,**kw):return subprocess.run([str(x) for x in cmd],check=True,**kw)
run([sys.executable,r/'scripts/t196_buffer_overlay.py','--source',a.source,'--cache-source',a.cache_source,'--output',a.output/'overlay'])
commands=json.loads(a.commands.read_text());base=next(x['command'] for x in commands if x['name']=='src__video_core__cache_storage.cpp.o');flags=base[1:base.index('-c')]
flags=['-I'+str(r/'renderer/switch_videocore/diagnostics'),*flags]
objects=[];receipts=[]
for rel in ['buffer_cache/buffer_cache.cpp','buffer_cache/buffer.cpp','renderer_vulkan/vk_instance.cpp']:
 obj=a.output/('src__video_core__'+rel.replace('/','__')+'.o');source=a.output/'overlay/src/video_core'/rel
 cmd=[base[0],*flags,'-c',str(source),'-o',str(obj)]
 with (a.output/(obj.name+'.log')).open('w') as f:run(cmd,stdout=f,stderr=subprocess.STDOUT)
 objects.append(obj);receipts.append({'source':str(source),'source_sha256':sha(source),'object_sha256':sha(obj),'command':cmd})
ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar';lib=a.output/'libshadps4_videocore_sw2.a';shutil.copyfile(a.archive,lib)
names=subprocess.check_output([ar,'t',str(lib)],text=True).splitlines();assert all(obj.name in names for obj in objects)
run([ar,'r',lib,*objects]);run([ar,'s',lib]);assert names==subprocess.check_output([ar,'t',str(lib)],text=True).splitlines()
changed=[]
for name in names:
 before=subprocess.check_output([ar,'p',str(a.archive),name]);after=subprocess.check_output([ar,'p',str(lib),name])
 if before!=after:changed.append(name)
assert sorted(changed)==sorted(obj.name for obj in objects)
manifest={'base_sha256':sha(a.archive),'archive_sha256':sha(lib),'changed_members':changed,'objects':receipts}
(a.output/'manifest.json').write_text(json.dumps(manifest,indent=2));print(json.dumps(manifest,indent=2))
