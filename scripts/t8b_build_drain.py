# Build/test the drain boundary separately from persistent cache and dirty-check.
from pathlib import Path
import os,sys,subprocess,json,shutil,hashlib,re
project=Path(__file__).resolve().parents[1]
root=Path(sys.argv[1]).resolve();assert not root.exists();assert str(root).startswith(str(Path.home())+'/');root.mkdir()
base=Path.home()/'e3-t8-videocore-20261123';o2=Path.home()/'e3-t8b-o2-v2-20261123';up=Path.home()/'e3-t5-f952-20261123/upstream';build=up.parent/'build';old=Path.home()/'e3-t8b-nodrain-native-20261123'
env=dict(os.environ,T8_OVERLAY_ROOT=str(root),TMPDIR=str(root),DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64');commands=[]
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(cmd,label,cwd=None,extra=None,timeout=900,expected=0):
 cmd=[str(x) for x in cmd];e=dict(env);e.update(extra or {})
 p=subprocess.run(cmd,cwd=cwd,env=e,capture_output=True,text=True,timeout=timeout)
 (root/(label+'.log')).write_text(p.stdout+p.stderr);commands.append(dict(command=cmd,cwd=str(cwd),extra=extra,exit=p.returncode));(root/'commands.json').write_text(json.dumps(commands,indent=2));print(label,p.returncode,flush=True)
 assert p.returncode==expected,(label,p.stderr[-1800:]);return p.stdout+p.stderr
archive_base=o2/'libshadps4_videocore_sw2.a';assert sha(archive_base)=='9bf40f05cabf0ba042785d38c14688000f1c505892921e511850ae9eeff8427f'
run(['python3',project/'scripts/t8_prepare_overlay.py'],'overlay')
assert not (root/'include/t8_dirty_check.h').exists() and not (root/'include/t8_cache_io.h').exists()
# PC includes only the updated Liverpool header, never Switch platform stubs.
pc=root/'native';pc.mkdir();shutil.copytree(old/'src',pc/'src');inc=root/'pc-inc/video_core/amdgpu';inc.mkdir(parents=True);shutil.copy2(root/'include/video_core/amdgpu/liverpool.h',inc/'liverpool.h')
shutil.copy2(project/'renderer/switch_videocore/abi/backend.cpp',pc/'src/backend.cpp');shutil.copy2(old/'readback.o',pc/'readback.o')
p=pc/'src/main.cpp';s=p.read_text().replace('#include "core/memory.h"','#include "core/memory.h"\n#include "core/emulator_settings.h"');needle='  auto* memory=Core::Memory::Instance();';assert needle in s;s=s.replace(needle,'  if(std::getenv("T8_DRAIN_PC_CACHE")){EmulatorSettings.SetPipelineCacheEnabled(true);EmulatorSettings.SetPipelineCacheArchived(false);}\n'+needle);p.write_text(s)
prior=json.loads((old/'commands.json').read_text());flags=[('-O2' if x in ['-O0','-O1','-O3'] else x).replace(str(old),str(pc)) for x in prior[0]['command'][:-4]]
flags[1:1]=['-O2','-DT8_DRAIN_TEST','-I'+str(root/'pc-inc')]
run([*flags,'-c',pc/'src/main.cpp','-o',pc/'main.o'],'pc-main')
for mode in ['fixed','legacy']:
 f=flags+(['-DT8_DRAIN_LEGACY_WAIT'] if mode=='legacy' else [])
 run([*f,'-c',pc/'src/backend.cpp','-o',pc/(mode+'-backend.o')],'pc-'+mode+'-backend')
 run([*f,'-c',root/'src/video_core/amdgpu/liverpool.cpp','-o',pc/(mode+'-liverpool.o')],'pc-'+mode+'-liverpool')
 run([*f,'-c',up/'src/video_core/buffer_cache/buffer_cache.cpp','-o',pc/(mode+'-buffer.o')],'pc-'+mode+'-buffer')
 run([*f,'-c',up/'src/core/libraries/videoout/driver.cpp','-o',pc/(mode+'-videoout.o')],'pc-'+mode+'-videoout')
 cmd=[];replaced=0
 for token in prior[3]['command']:
  t=token.replace(str(old),str(pc))
  if t.endswith('CMakeFiles/shadps4.dir/src/video_core/amdgpu/liverpool.cpp.o'):t=str(pc/(mode+'-liverpool.o'));replaced+=1
  elif t.endswith('CMakeFiles/shadps4.dir/src/video_core/buffer_cache/buffer_cache.cpp.o'):t=str(pc/(mode+'-buffer.o'))
  elif t.endswith('CMakeFiles/shadps4.dir/src/core/libraries/videoout/driver.cpp.o'):t=str(pc/(mode+'-videoout.o'))
  elif t==str(pc/'backend.o'):t=str(pc/(mode+'-backend.o'))
  elif t==str(pc/'native-replay'):t=str(pc/('replay-'+mode))
  cmd.append(t)
 assert replaced==1
 run(cmd,'pc-link-'+mode,cwd=build)
manifest={1686:up.parent/'generic-1686-v1/manifest.json',2268:up.parent/'capture/manifest-ext4.json'}
def replay(frame,mode,label,shared,delay,cache=False):
 rd=pc/label;rd.mkdir();shared.mkdir(exist_ok=True);(rd/'user-data').symlink_to(shared,target_is_directory=True)
 extra=dict(T8B_SUBMIT_PROBE='0',SDL_AUDIO_DRIVER='dummy',SDL_VIDEODRIVER='x11',LP_NUM_THREADS='1',T8_CP_TAIL_DELAY_MS=str(delay),XDG_DATA_HOME=str(shared))
 if cache:extra['T8_DRAIN_PC_CACHE']='1'
 if mode=='fixed':extra.update(T8_CONCURRENT_SUBMIT_DONE='1',T8_SHUTDOWN_WAIT_TEST='1')
 out=run(['xvfb-run','-a','-e',rd/'xvfb.log','-s','-screen 0 1280x720x24 -extension GLX',pc/('replay-'+mode),manifest[frame],'0x56420000'],label,cwd=rd,extra=extra,timeout=120,expected=1 if mode=='legacy' else 0)
 return rd,out
rd,out=replay(1686,'legacy','negative-tail-delay',pc/'negative-data',500)
assert 'T8_DRAIN_EARLY_RETURN' in out
results={}
for frame in [1686,2268]:
 shared=pc/('shared-'+str(frame));cases={}
 for case in ['cold','warm','mismatch']:
  if case=='mismatch':
   profiles=list(shared.rglob('profile.bin'));assert len(profiles)==1,profiles
   profile=profiles[0];data=bytearray(profile.read_bytes());assert data;shutil.copy2(profile,profile.with_suffix('.bin.before-mismatch'));data[0]^=1;profile.write_bytes(data)
  rd,out=replay(frame,'fixed',str(frame)+'-'+case,shared,40,cache=True)
  assert 'T8_DRAIN_EARLY_RETURN' not in out and 'T8B_ERROR' not in out
  assert 'T8_DRAIN_STOP_WAIT_OK' in out
  paths=[rd/n for n in ['submit-0.rgba','present-1.rgba','present-2.rgba']];assert paths[0].read_bytes()==paths[1].read_bytes()==paths[2].read_bytes(),(frame,case,'within-run image mismatch')
  assert (rd/'present-3.rgba').read_bytes()==bytes([64,64,64,255])*(1920*1080)
  ref=old/('color-'+str(frame))/'present-1.rgba';a=paths[1].read_bytes();b=ref.read_bytes();dp=0;md=0
  for i in range(0,len(a),4):
   delta=max(abs(a[i+j]-b[i+j]) for j in range(3));dp+=delta!=0;md=max(md,delta)
  assert dp<=(40 if frame==1686 else 200) and md<=(1 if frame==1686 else 12),(frame,case,dp,md)
  m=re.search(r'Preloaded (\d+) pipelines',out);preload=int(m[1]) if m else 0
  if case=='cold':assert preload==0
  if case=='warm':assert preload>0
  if case=='mismatch':assert 'Pipeline cache isn\'t compatible' in out and preload==0
  traces=re.findall(r'T8_DRAIN_IMAGE [^\n]+',out);assert len(traces)>=4
  cases[case]=dict(within_run_bit_exact=True,diff_pixels=dp,max_delta=md,preloaded=preload,traces=traces,tail_delay_count=out.count('T8_CP_TAIL_BEGIN'))
 results[frame]=cases
# Only three Switch objects are replaced (BufferCache consumes the changed inline SendCommand) over accepted O2; no test hooks in this library.
c=json.loads((base/'toolchain-flags.json').read_text());sw=[('-O2' if x=='-O0' else x).replace(str(base/'include'),str(root/'include')) for x in c['flags']];sw+=['-mno-outline-atomics','-D__SWITCH2__','-include',str(root/'include/t8_guest_memory.h')]
objects=[]
for name,source in [('backend.cpp.o',project/'renderer/switch_videocore/abi/backend.cpp'),('src__video_core__amdgpu__liverpool.cpp.o',root/'src/video_core/amdgpu/liverpool.cpp'),('src__video_core__buffer_cache__buffer_cache.cpp.o',root/'src/video_core/buffer_cache/buffer_cache.cpp')]:
 obj=root/name;run([c['cc'],*sw,'-I'+str(project/'renderer/switch_videocore/abi'),'-c',source,'-o',obj],'switch-'+name);objects.append(obj)
archive=root/'libshadps4_videocore_sw2.a';shutil.copy2(archive_base,archive);prefix='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
run([prefix+'ar','rD',archive,*objects],'archive')
run([c['cc'],'-specs=/opt/devkitpro/libounce/switch.specs','-mcpu=cortex-a78c+crypto','-mtp=soft','-fPIE','-o',root/'bank.elf',o2/'link_bank.cpp.o','-Wl,--whole-archive',archive,'-Wl,--no-whole-archive','-L/opt/devkitpro/portlibs/switch2/lib','-L/opt/devkitpro/libounce/lib','-lkaihen','-lvulkan','-lnx','-lm'],'whole-archive')
assert not run([prefix+'nm','-u',root/'bank.elf'],'bank-undefined').strip()
run(['python3',project/'scripts/t8b_audit_switch_tls.py',archive,root/'tls-audit.json','--require-clean'],'tls-audit')
names=subprocess.check_output([prefix+'ar','t',str(archive)],text=True).splitlines();rows=[];changed=[]
for name in names:
 before=subprocess.check_output([prefix+'ar','p',str(archive_base),name]);after=subprocess.check_output([prefix+'ar','p',str(archive),name]);same=before==after
 if not same:changed.append(name)
 rows.append(dict(member=name,sha256=hashlib.sha256(after).hexdigest(),same_as_accepted_O2=same))
assert set(changed)=={p.name for p in objects},changed
summary=dict(base_sha256=sha(archive_base),archive_bytes=archive.stat().st_size,archive_sha256=sha(archive),changed_members=changed,member_manifest=rows,negative_detected_early_return=True,replays=results,tests_timeout_seconds=120)
(root/'summary.json').write_text(json.dumps(summary,indent=2));(project/'dist').mkdir(exist_ok=True);shutil.copy2(archive,project/'dist'/archive.name);print('DRAIN_READY',summary['archive_bytes'],summary['archive_sha256'],flush=True)

run([c['cc'], '-mcpu=cortex-a78c+crypto', '-mtp=soft', '-fsyntax-only', project/'renderer/switch_videocore/tests/drain_atomic_layout.cpp'], 'atomic-layout')
