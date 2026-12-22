#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Replace only T27 consumers in the exact validated 09 renderer archive."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import hashlib,json,shutil,subprocess,sys
project=Path(__file__).resolve().parents[1]
root=Path(sys.argv[1]).resolve()
assert root.is_relative_to(Path.home()) and (root/'summary.json').is_file()
out=root/'switch';out.mkdir()
base=Path.home()/'e2-integration-09-b5-2c0-oom/out/candidate09-library-closure/libshadps4_videocore_sw2.a'
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
assert sha(base)=='95376f42a46b9068630e18a283ae27152323340c1fad4d965f6c097431ac6168'
tool=json.loads((Path.home()/'e3-t8-videocore-20261123/toolchain-flags.json').read_text())
flags=[('-O2' if x=='-O0' else x).replace(str(Path.home()/'e3-t8-videocore-20261123/include'),str(root/'include')) for x in tool['flags']]
flags+=['-mno-outline-atomics','-D__SWITCH2__','-include',str(root/'include/t8_guest_memory.h'),'-I'+str(project/'renderer/switch_videocore/abi')]
sources={'backend.cpp.o':project/'renderer/switch_videocore/abi/backend.cpp'}
for relative in ['amdgpu/liverpool.cpp','renderer_vulkan/vk_rasterizer.cpp','renderer_vulkan/vk_shader_hle.cpp','page_manager.cpp','buffer_cache/buffer_cache.cpp','texture_cache/texture_cache.cpp']:
 sources['src__video_core__'+relative.replace('/','__')+'.o']=root/'src/video_core'/relative
commands=[]
def run(command,label):
 command=[str(x) for x in command];result=subprocess.run(command,capture_output=True,text=True)
 (out/(label+'.log')).write_text(result.stdout+result.stderr)
 commands.append(dict(command=command,exit=result.returncode));(out/'commands.json').write_text(json.dumps(commands,indent=2))
 assert result.returncode==0,(label,result.stderr[-2000:]);print(label,flush=True)
 return result.stdout
# Sequential compilation keeps resource use bounded alongside other executors.
for name,source in sources.items():run([tool['cc'],*flags,'-c',source,'-o',out/name],name)
ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar'
archive=out/'libshadps4_videocore_sw2.a';shutil.copy2(base,archive)
run([ar,'rD',archive,*[out/name for name in sources]],'archive')
names=run([ar,'t',base],'members-before').splitlines()
assert run([ar,'t',archive],'members-after').splitlines()==names
members=[]
for name in names:
 before=subprocess.check_output([ar,'p',str(base),name]);after=subprocess.check_output([ar,'p',str(archive),name])
 if name in sources:assert hashlib.sha256(after).hexdigest()==sha(out/name)
 else:assert before==after,name
 members.append(dict(name=name,sha256=hashlib.sha256(after).hexdigest(),changed=before!=after))
run(['python3',project/'scripts/t8b_audit_switch_tls.py',archive,out/'tls-audit.json','--require-clean'],'tls-audit')
manifest=dict(base=str(base),base_sha256=sha(base),archive=str(archive),archive_sha256=sha(archive),sources={name:dict(path=str(path),sha256=sha(path),object_sha256=sha(out/name)) for name,path in sources.items()},members=members)
(out/'manifest.json').write_text(json.dumps(manifest,indent=2))
print('T27_SWITCH_READY',sha(archive),flush=True)
