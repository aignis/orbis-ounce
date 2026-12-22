#!/usr/bin/env python3
"""Compose reviewed B5 objects with the accepted OOM/#5047/HUD archive."""
import hashlib, json, shutil, subprocess, sys
from pathlib import Path
root=Path(__file__).resolve().parents[1]
base=Path('/home/icasula/e2-oom-library-20261124/libshadps4_videocore_sw2.a')
source=Path('/home/icasula/e1-b5-finalclose-build-20261124')
out=Path(sys.argv[1]); out.mkdir(parents=True,exist_ok=False)
ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar'
def digest(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def run(*args): return subprocess.check_output([str(x) for x in args])
assert digest(base)=='6d48bc27344446e640311d14283800ad228327671154293ce739647fe4f62ca9'
expected=json.loads((root/'docs/reports/b5-finalclose-20261124/hashes.json').read_text())
objects={
 'backend.cpp.o':'backend.cpp.o', 'platform.o':'platform.cpp.o',
 'src__video_core__amdgpu__liverpool.cpp.o':'liverpool.cpp.o',
 'src__video_core__renderer_vulkan__vk_scheduler.cpp.o':'vk_scheduler.cpp.o',
 'src__video_core__renderer_vulkan__vk_rasterizer.cpp.o':'vk_rasterizer.cpp.o',
 'src__video_core__buffer_cache__buffer_cache.cpp.o':'buffer_cache.cpp.o',
 'src__video_core__texture_cache__texture_cache.cpp.o':'texture_cache.cpp.o'}
# Rebuild all additional transitive consumers of the changed inline scanner.
commands=json.loads((source/'commands.json').read_text())
compile_command=next(x['command'] for x in commands if x['command'][0].endswith('aarch64-none-elf-g++') and '-c' in x['command'])
flags=compile_command[1:compile_command.index('-c')]
assert '-O2' in flags and '-mno-outline-atomics' in flags
rebuild={
 'src__video_core__page_manager.cpp.o':source/'src/video_core/page_manager.cpp',
 'src__video_core__renderer_vulkan__vk_shader_hle.cpp.o':source/'src/video_core/renderer_vulkan/vk_shader_hle.cpp',
}
for name,src in rebuild.items():
 assert src.is_file()
 subprocess.run([compile_command[0],*flags,'-c',str(src),'-o',str(out/name)],check=True)
lib=out/'libshadps4_videocore_sw2.a';shutil.copyfile(base,lib)
names=run(ar,'t',base).decode().splitlines(); assert len(names)==185 and len(set(names))==185
for name,obj in objects.items():
 p=source/obj; assert digest(p)==expected[str(p)] and name in names
 shutil.copyfile(p,out/name)
subprocess.run([ar,'r',str(lib),*[str(out/name) for name in (*objects,*rebuild)]],check=True)
subprocess.run([ar,'s',str(lib)],check=True)
assert run(ar,'t',lib).decode().splitlines()==names
members=[]
for name in names:
 a=hashlib.sha256(run(ar,'p',base,name)).hexdigest(); b=hashlib.sha256(run(ar,'p',lib,name)).hexdigest()
 if name in objects: assert b==expected[str(source/objects[name])]
 elif name in rebuild: assert b==digest(out/name)
 else: assert a==b
 members.append({'name':name,'base_sha256':a,'sha256':b,'source':('3cce968b/'+objects[name] if name in objects else ('recompiled/'+str(rebuild[name]) if name in rebuild else '053c7d1f/OOM-HUD-5047'))})
manifest={'base':str(base),'base_sha256':digest(base),'archive':str(lib),'sha256':digest(lib),'size':lib.stat().st_size,'members':members}
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('COMPOSED_09',digest(lib),lib.stat().st_size)
