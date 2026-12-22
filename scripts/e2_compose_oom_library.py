#!/usr/bin/env python3
# Compose from the exact 08 archive; preserve every other member byte-for-byte.
import argparse,hashlib,json,shutil,subprocess
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True);p.add_argument('--base',type=Path,required=True);p.add_argument('--e4-build',type=Path,required=True);p.add_argument('--upstream',type=Path,required=True);a=p.parse_args();root=Path(__file__).resolve().parents[1];out=a.output.resolve();out.mkdir(parents=True,exist_ok=False)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(args,**kw):return subprocess.run([str(x) for x in args],check=True,**kw)
base_hash=sha(a.base);assert base_hash=='8d418b9ac20c68afa22caec9e26a2946556a2756e23da93a68ed3a8212ce1a2b'
run(['python3',root/'scripts/t8_oom_overlay.py','--upstream',a.upstream,'--instance-overlay',a.e4_build/'src/video_core/renderer_vulkan/vk_instance.cpp','--output',out/'overlay'])
commands=json.loads((a.e4_build/'commands.json').read_text());original=next(x['command'] for x in commands if x['command'] and x['command'][0].endswith('aarch64-none-elf-g++') and '-c' in x['command']);flags=original[1:original.index('-c')];flags.insert(0,'-I'+str(root/'renderer/switch_videocore/diagnostics'));assert '-O2' in flags and '-mno-outline-atomics' in flags
objects={}; cmds=[]
for rel in ('buffer_cache/buffer.cpp','renderer_vulkan/vk_instance.cpp'):
 member='src__video_core__'+rel.replace('/','__')+'.o';source=out/'overlay/src/video_core'/rel;obj=out/member;cmd=[original[0],*flags,'-c',str(source),'-o',str(obj)];run(cmd);objects[member]={'source':str(source),'source_sha256':sha(source),'object_sha256':sha(obj)};cmds.append(cmd)
ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar';nm='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm';lib=out/'libshadps4_videocore_sw2.a';shutil.copyfile(a.base,lib)
base_names=subprocess.check_output([ar,'t',str(a.base)],text=True).splitlines();assert len(base_names)==185 and len(set(base_names))==185 and all(x in base_names for x in objects)
run([ar,'r',lib,*[out/x for x in objects]]);run([ar,'s',lib]);assert subprocess.check_output([ar,'t',str(lib)],text=True).splitlines()==base_names
members=[]
for name in base_names:
 before=subprocess.check_output([ar,'p',str(a.base),name]);after=subprocess.check_output([ar,'p',str(lib),name]);bh=hashlib.sha256(before).hexdigest();ah=hashlib.sha256(after).hexdigest();assert (bh!=ah)==(name in objects);members.append({'name':name,'base_sha256':bh,'sha256':ah,'provenance':'oom-rebuilt' if name in objects else '08-unchanged'})
symbols=subprocess.check_output([nm,'-A',str(lib)],text=True,stderr=subprocess.DEVNULL);assert ' T t8_oom_init' in symbols and ' T t8_oom_report' in symbols and ' U t8_oom_init' in symbols
manifest={'base':str(a.base),'base_sha256':base_hash,'archive':str(lib),'sha256':sha(lib),'size':lib.stat().st_size,'source_commit':subprocess.check_output(['git','-C',str(root),'rev-parse','HEAD'],text=True).strip(),'e4_commands_sha256':sha(a.e4_build/'commands.json'),'upstream_buffer_sha256':sha(a.upstream/'src/video_core/buffer_cache/buffer.cpp'),'instance_overlay_sha256':sha(a.e4_build/'src/video_core/renderer_vulkan/vk_instance.cpp'),'diagnostic_cpp_sha256':sha(root/'renderer/switch_videocore/diagnostics/t8_oom_diag.cpp'),'diagnostic_header_sha256':sha(root/'renderer/switch_videocore/diagnostics/t8_oom_diag.h'),'objects':objects,'commands':cmds,'members':members};(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n');print('ARCHIVE_PASS',manifest['sha256'],manifest['size'],flush=True)
