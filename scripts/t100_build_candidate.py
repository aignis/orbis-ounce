#!/usr/bin/env python3
"""Compose the 09 renderer with T73/T75 six-core placement and the B6 runtime."""
from pathlib import Path
import subprocess,json,hashlib,shutil,os,sys
root=Path(__file__).resolve().parents[1];out=Path(sys.argv[1]);out.mkdir(parents=True,exist_ok=False);target='11-ME1-09-six-core-t100';base=Path('/home/icasula/e2-integration-09-b5-2c0-oom/out/candidate09-library-closure/libshadps4_videocore_sw2.a');sdk='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-';rows=[]
env={**os.environ,'DEVKITPRO':'/opt/devkitpro','DEVKITA64':'/opt/devkitpro/devkitA64','PATH':'/opt/devkitpro/tools/bin:/opt/devkitpro/devkitA64/bin:'+os.environ['PATH']}
def sha(f):
 h=hashlib.sha256()
 with Path(f).open('rb') as stream:
  for chunk in iter(lambda:stream.read(1048576),b''):h.update(chunk)
 return h.hexdigest()
def run(cmd,name,cwd=None):
 cmd=list(map(str,cmd));print(name,flush=True)
 with (out/(name+'.log')).open('w') as log:q=subprocess.run(cmd,cwd=cwd,env=env,stdout=log,stderr=subprocess.STDOUT)
 rows.append(dict(name=name,command=cmd,cwd=str(cwd),rc=q.returncode));(out/'commands.json').write_text(json.dumps(rows,indent=2)+'\n');assert not q.returncode,(name,str(out/(name+'.log')))
def members(path):
 data=Path(path).read_bytes();assert data[:8]==b'!<arch>\n';offset=8;names=b'';result={}
 while offset<len(data):
  head=data[offset:offset+60];assert head[58:60]==b'`\n';size=int(head[48:58]);name=head[:16].decode().strip();body=data[offset+60:offset+60+size];offset+=60+size+(size&1)
  if name=='//':names=body;continue
  if name in ['/','/SYM64/']:continue
  if name.startswith('/') and name[1:].isdigit():name=names[int(name[1:]):].split(b'/\n',1)[0].decode()
  else:name=name.rstrip('/')
  assert name not in result;result[name]=hashlib.sha256(body).hexdigest()
 return result
assert sha(base)=='95376f42a46b9068630e18a283ae27152323340c1fad4d965f6c097431ac6168'
rsp=Path('/home/icasula/e1-t22-two-core-evidence/switch-corpus.rsp');run(['python3','-B',root/'scripts/t22_check_two_core_corpus.py',rsp],'b1-corpus')
commands=json.loads(Path('/home/icasula/e1-b5-finalclose-build-20261124/commands.json').read_text());cmd=next(x['command'] for x in commands if any(str(a).endswith('/platform.cpp') for a in x['command']));cmd=cmd.copy();cmd[1:1]=['-I'+str(root/'runtime/switch/source'),'-DLIFT_T73_SIX_CORE','-DLIFT_SYNC_CHECKS'];cmd[cmd.index('-c')+1]=str(root/'renderer/switch_videocore/platform.cpp');cmd[cmd.index('-o')+1]=str(out/'platform.o');run(cmd,'platform-build')
lib=out/'libshadps4_videocore_sw2.a';shutil.copyfile(base,lib);run([sdk+'ar','r',lib,out/'platform.o'],'library-compose');run([sdk+'ranlib','-D',lib],'library-index');before=members(base);after=members(lib);assert before.keys()==after.keys() and len(before)==185;changed=[name for name in before if before[name]!=after[name]];assert changed==['platform.o'],changed
(out/'library.json').write_text(json.dumps(dict(base=str(base),base_sha256=sha(base),archive=str(lib),sha256=sha(lib),changed_members=changed,members=after),indent=2)+'\n')
build=root/'runtime/switch'/('build-'+target);build.mkdir(exist_ok=True);listing=build/'filelist.txt';shutil.copyfile('/home/icasula/e2-integration-09-b5-2c0-oom/runtime/switch/build-09-ME1-videocore-2c0-profile-oom/filelist.txt',listing)
cmd=['make','-f','Makefile.runtime-lift','-j2','GFX=1','GFX_BACKEND=videocore','GFX_TARGET='+target,'ME1_AUDIO=1','HEAP=1','NORING=1','ME1_NATIVE_2CORE=1','T73_SIX_CORE=1','DEFINES=-DLIFT_NOLOG -DME1_FAST_HLE=1','VIDEOCORE_LIB='+str(lib),'SWITCH_CORPUS_RSP='+str(rsp)];run(cmd,'nro-build',root/'runtime/switch')
nro=root/'dist'/(target+'.nro');elf=build/(target+'-nx2.elf');assert nro.exists() and elf.exists();(out/'candidate.json').write_text(json.dumps(dict(target=target,nro=str(nro),nro_sha256=sha(nro),elf=str(elf),elf_sha256=sha(elf),library=str(lib),library_sha256=sha(lib),corpus_rsp=str(rsp),filelist_sha256=sha(listing),profile='T73/T75 six authorized cores, four preferred guest CPUs, CP preferred 4, services preferred 5; full authorized migration mask',writer_pause=False,asc_imports=False,base='09 renderer 95376f42, T97/76a095e1 runtime plus B6 2bde9ae6 port'),indent=2)+'\n');print('NRO_READY',str(nro),flush=True)
