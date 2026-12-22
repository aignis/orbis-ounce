import argparse,json,hashlib,subprocess,shutil
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True);a=p.parse_args();a.output.mkdir(exist_ok=False)
r=Path(__file__).resolve().parents[1];base=Path('/home/icasula/e2-t261-nro26/out/t261/library');manifest=json.loads((base/'manifest.json').read_text());sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest();assert sha(base/'libshadps4_videocore_sw2.a')=='e20695a9d319c6a9182a15d3294943c2d32bbe737209a8e5451d99fa991f5891'
rels=['buffer_cache/buffer.cpp','buffer_cache/buffer_cache.cpp','renderer_vulkan/vk_scheduler.cpp','renderer_vulkan/vk_instance.cpp','texture_cache/texture_cache.cpp','renderer_vulkan/vk_master_semaphore.cpp']
receipts=[];objects=[]
flags=manifest['objects'][0]['command'];flags=flags[1:flags.index('-c')];flags=['-I'+str(r/'renderer/switch_videocore/diagnostics'),*flags]
for rel in rels:
 src=base/'overlay/src/video_core'/rel
 if rel.endswith('vk_master_semaphore.cpp'):src=Path('/home/icasula/e3-t5-f952-20261123/upstream/src/video_core')/rel
 s=src.read_text()
 if rel.endswith('vk_scheduler.cpp'):
  s='#include "t272_stage_diag.h"\n'+s
  count=0
  lines=[]
  for line in s.splitlines(keepends=True):
   if 'master_semaphore.Refresh();' in line and count<2:
    name=['Scheduler::PopPendingOperations','Scheduler::SubmitExecution'][count];count+=1
    line=line.replace('master_semaphore.Refresh();','{ T272::Caller refresh_caller{"'+name+'"}; master_semaphore.Refresh(); }')
   lines.append(line)
  assert count==2;s=''.join(lines)
 if rel.endswith('vk_master_semaphore.cpp'):
  s='#include "t272_stage_diag.h"\n'+s
  needle='        ASSERT_MSG(counter_result == vk::Result::eSuccess,'
  assert s.count(needle)==1
  s=s.replace(needle,'        T272::RefreshResult(static_cast<int32_t>(counter_result),this_tick,reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0))));\n'+needle)
  # Both direct Wait->Refresh callers have explicit source labels; other callers retain raw return PC.
  s=s.replace('    Refresh();','    { T272::Caller refresh_caller{"MasterSemaphore::Wait"}; Refresh(); }')
 dst=a.output/'overlay/src/video_core'/rel;dst.parent.mkdir(parents=True,exist_ok=True);dst.write_text(s)
 member='src__video_core__'+rel.replace('/','__')+'.o';obj=a.output/member
 c=['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-g++',*flags,'-c',str(dst),'-o',str(obj)]
 with (a.output/(member+'.log')).open('w') as f:subprocess.run(c,stdout=f,stderr=f,check=True)
 objects.append(obj);receipts.append(dict(source=str(dst),source_sha256=sha(dst),object_sha256=sha(obj),command=c))
lib=a.output/'libshadps4_videocore_sw2.a';shutil.copyfile(base/lib.name,lib);ar='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar';subprocess.run([ar,'r',str(lib),*map(str,objects)],check=True);subprocess.run([ar,'s',str(lib)],check=True)
names=subprocess.check_output([ar,'t',str(lib)],text=True).splitlines();assert names==subprocess.check_output([ar,'t',str(base/lib.name)],text=True).splitlines()
changed=[n for n in names if subprocess.check_output([ar,'p',str(lib),n])!=subprocess.check_output([ar,'p',str(base/lib.name),n])];assert sorted(changed)==sorted(x.name for x in objects)
(a.output/'manifest.json').write_text(json.dumps(dict(base_archive_sha256=sha(base/lib.name),archive_sha256=sha(lib),changed_members=changed,objects=receipts,diagnostic_headers={p.name:sha(p) for p in (r/'renderer/switch_videocore/diagnostics').glob('*.h')}),indent=2))
print('PASS diagnostic archive',sha(lib))
