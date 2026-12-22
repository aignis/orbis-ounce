"""Compile f952 units with devkitA64 in ext4; record exact commands/provenance."""
from pathlib import Path
import subprocess,json,shlex,os
root=Path.home()/'e3-t8-videocore-20261123';root.mkdir(exist_ok=True)
u=Path.home()/'e3-t5-f952-20261123/upstream'
old=json.loads((u.parent/'build/compile_commands.json').read_text());entry=next(e for e in old if e['file'].endswith('/src/main.cpp'))
tokens=shlex.split(entry['command']);includes=[]
for i,t in enumerate(tokens):
 if t.startswith('-I') or t.startswith('-isystem'):
  if t in ['-I','-isystem']:includes+=['-I'+tokens[i+1]]
  else:includes+=['-I'+t.removeprefix('-isystem').removeprefix('-I')]
includes=['-I'+str(root/'include')]+includes+['-I/opt/devkitpro/libounce/include','-I/opt/devkitpro/libnx/include','-I/opt/devkitpro/portlibs/switch2/include']
cc='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-g++'
flags=['-std=gnu++23','-O0','-DNDEBUG','-D__SWITCH__','-DFMT_HEADER_ONLY','-DSPDLOG_HEADER_ONLY','-DVULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0','-mcpu=cortex-a78c+crypto','-mtp=soft','-fPIE','-fmax-errors=3','-Wno-attributes','-ffunction-sections','-fdata-sections',*includes]
out=root/'preflight-v1';out.mkdir(exist_ok=False)
results=[]
for rel in ['amdgpu/regs.cpp','amdgpu/pixel_format.cpp','amdgpu/tiling.cpp','amdgpu/liverpool.cpp','renderer_vulkan/vk_rasterizer.cpp','renderer_vulkan/vk_instance.cpp','texture_cache/texture_cache.cpp']:
 src=u/'src/video_core'/rel;cmd=[cc,*flags,'-fsyntax-only',str(src)]
 r=subprocess.run(cmd,capture_output=True,text=True);(out/(src.stem+'.log')).write_text(r.stdout+r.stderr)
 results.append(dict(source=str(src),command=cmd,exit=r.returncode));(out/'results.json').write_text(json.dumps(results,indent=2));print(rel,r.returncode,(r.stdout+r.stderr)[-1600:],flush=True)
(root/'toolchain-flags.json').write_text(json.dumps(dict(cc=cc,flags=flags),indent=2))
