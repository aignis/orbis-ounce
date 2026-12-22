import argparse,json,hashlib,subprocess,shutil
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True);p.add_argument('--gc',choices=['0','1'],default='1');p.add_argument('--budget-mib',choices=['0','2816','3072'],default='0');a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
r=Path(__file__).resolve().parents[1];base=Path('/home/icasula/e2-t272-nro27/out/t272/library-final');manifest=json.loads((base/'manifest.json').read_text());sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest();assert sha(base/'libshadps4_videocore_sw2.a')=='d17cba6b9ccb312c9c94efa9d3229c3f99d88f759cc6a59a6308c27808edb2bb'
rels=['buffer_cache/buffer_cache.cpp','renderer_vulkan/vk_instance.cpp','texture_cache/texture_cache.cpp']
subprocess.run(['python3',str(r/'scripts/t292_overlay.py'),'--source',str(base/'overlay'),'--output',str(a.output/'overlay')],check=True)
receipts=[];objects=[]
flags=manifest['objects'][0]['command'];flags=flags[1:flags.index('-c')];flags=['-I'+str(r/'renderer/switch_videocore/diagnostics'),*flags]
flags += ['-DT292_BUFFER_GC='+a.gc, '-DT292_BUDGET_MIB='+a.budget_mib]
for rel in rels:
 dst=a.output/'overlay/src/video_core'/rel
 member='src__video_core__'+rel.replace('/','__')+'.o';obj=a.output/member
 c=['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-g++',*flags,'-c',str(dst),'-o',str(obj)]
 with (a.output/(member+'.log')).open('w') as f:subprocess.run(c,stdout=f,stderr=f,check=True)
 objects.append(obj);receipts.append(dict(source=str(dst),source_sha256=sha(dst),object_sha256=sha(obj),command=c))
lib=a.output/'libshadps4_videocore_sw2.a';shutil.copyfile(base/lib.name,lib);ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar';subprocess.run([ar,'r',str(lib),*map(str,objects)],check=True);subprocess.run([ar,'s',str(lib)],check=True)
names=subprocess.check_output([ar,'t',str(lib)],text=True).splitlines();assert names==subprocess.check_output([ar,'t',str(base/lib.name)],text=True).splitlines()
changed=[n for n in names if subprocess.check_output([ar,'p',str(lib),n])!=subprocess.check_output([ar,'p',str(base/lib.name),n])];assert sorted(changed)==sorted(x.name for x in objects)
(a.output/'manifest.json').write_text(json.dumps(dict(base_archive_sha256=sha(base/lib.name),archive_sha256=sha(lib),changed_members=changed,objects=receipts,diagnostic_headers={p.name:sha(p) for p in (r/'renderer/switch_videocore/diagnostics').glob('*.h')}),indent=2))
print('PASS diagnostic archive',sha(lib))
