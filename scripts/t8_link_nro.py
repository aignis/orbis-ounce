"""Final gate: refuse incomplete/stale GCN objects, then link/package/check NRO."""
from pathlib import Path
import subprocess,json,hashlib,os
root=Path.home()/'e3-t8-videocore-20261123';u=Path.home()/'e3-t5-f952-20261123/upstream';project=Path(__file__).resolve().parents[1]
manifest=json.loads((root/'source-manifest.json').read_text());config=json.loads((root/'toolchain-flags.json').read_text())
flags=config['flags']+['-D__SWITCH2__','-I'+str(u/'externals/sirit/src'),'-include',str(root/'include/t8_guest_memory.h')]
include_digest=hashlib.sha256(b''.join(p.read_bytes() for p in sorted((root/'include').rglob('*.h')))).hexdigest()
objects=[]
for rel in manifest['video_core']+manifest['shader']+manifest['sirit']:
 source=root/rel if (root/rel).exists() else u/rel;name=rel.replace('/','__');obj=root/'objects'/(name+'.o');stamp=root/'objects'/(name+'.sha256')
 expected=hashlib.sha256(source.read_bytes()+json.dumps(flags).encode()+include_digest.encode()).hexdigest()
 if not obj.exists() or not stamp.exists() or stamp.read_text()!=expected:raise SystemExit('INCOMPLETE_OR_STALE_OBJECT '+rel)
 objects.append(obj)
for location in ['adapter-build','support']:
 results=json.loads((root/location/'results.json').read_text());assert all(r['exit']==0 for r in results),location+' compilation failed'
 objects+=sorted((root/location).glob('*.o'))
out=root/'nro';out.mkdir(exist_ok=False);target=out/'me1-t8-videocore-replay';env=os.environ.copy();env.update(DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64')
libs=sorted((root/'glslang').rglob('*.a'));results=[]
def run(command,label):
 with (out/(label+'.log')).open('w') as log:r=subprocess.run([str(x) for x in command],env=env,stdout=log,stderr=subprocess.STDOUT)
 results.append(dict(command=[str(x) for x in command],exit=r.returncode));(out/'results.json').write_text(json.dumps(results,indent=2));print(label,r.returncode,flush=True)
 if r.returncode:raise SystemExit(r.returncode)
run([config['cc'],'-specs=/opt/devkitpro/libounce/switch.specs','-mcpu=cortex-a78c+crypto','-mtp=soft','-fPIE','-Wl,-Map,'+str(target)+'.map','-o',str(target)+'.elf','-Wl,--start-group',*objects,*libs,'-L/opt/devkitpro/portlibs/switch2/lib','-L/opt/devkitpro/libounce/lib','-lkaihen','-lvulkan','-lnx','-lm','-Wl,--end-group'],'link')
run(['python3',project/'scripts/patch_replay_libgcc.py',str(target)+'.elf',str(target)+'-patched.elf'],'patch-libgcc')
run(['/opt/devkitpro/tools/bin/nacptool','--create','ME1 T8 video_core replay','me1-sw2','0.1',str(target)+'.nacp'],'nacp')
run(['/opt/devkitpro/tools/bin/elf2nro',str(target)+'-patched.elf',str(target)+'.nro','--nacp='+str(target)+'.nacp'],'elf2nro')
run(['python3',project/'scripts/check_nro.py',str(target)+'.nro',str(target)+'-patched.elf'],'check-nro')
# Fail closed on the two explicitly forbidden CPU instructions.
dis=subprocess.run(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objdump','-d',str(target)+'-patched.elf'],capture_output=True,text=True,check=True)
counts={word:dis.stdout.count(word) for word in ['axflag','xaflag','cntvct_el0','gcspr_el0','tpidr2_el0']};(out/'instruction-counts.json').write_text(json.dumps(counts,indent=2));assert all(n==0 for n in counts.values()),counts
(out/'nro-sha256.txt').write_text(hashlib.sha256(Path(str(target)+'.nro').read_bytes()).hexdigest())
