"""Link a new Switch2 frozen-capture driver to the exact rebuilt release archive."""
from pathlib import Path
import subprocess,json,hashlib,shutil,os,re
project=Path(__file__).resolve().parents[1];base=Path.home()/'e3-t8-videocore-20261123';libroot=Path.home()/'e3-t8b-library-20261123';out=Path.home()/'e3-t8b-driver-nro-20261123';out.mkdir(exist_ok=False)
config=json.loads((base/'toolchain-flags.json').read_text());summary=json.loads((libroot/'summary.json').read_text());expected=summary['archive_sha256'];dist=project/'dist/libshadps4_videocore_sw2.a';assert hashlib.sha256(dist.read_bytes()).hexdigest()==expected
archive=out/dist.name;shutil.copy2(dist,archive);assert hashlib.sha256(archive.read_bytes()).hexdigest()==expected
backend=project/'renderer/switch_videocore/abi/backend.cpp';backend_hash=hashlib.sha256(backend.read_bytes().replace(b'\r\n',b'\n')).hexdigest();assert backend_hash=='c9636c34f5a88e6e96099a27058acad7f0e42d7e2d7ae1d7712fc02e27538da5','backend differs from reviewed c5daa079'
source=out/'src';source.mkdir()
for rel in ['renderer/switch_videocore/abi/driver_nro.cpp','renderer/switch_videocore/abi/lift_videocore_abi.h','renderer/replay/pm4_alloc_probe.h','renderer/replay/capture.h','runtime/switch/source/lift_diag.h']:
 dest=source/(Path(rel).name if '/abi/' in rel else rel);dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(project/rel,dest)
cc=config['cc'];prefix='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-';env=os.environ.copy();env.update(DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64');(out/'compiler-temp').mkdir();env['TMPDIR']=str(out/'compiler-temp');results=[]
def run(cmd,label):
 with (out/(label+'.log')).open('w') as log:r=subprocess.run([str(x) for x in cmd],cwd=out,env=env,stdout=log,stderr=subprocess.STDOUT)
 results.append(dict(command=[str(x) for x in cmd],exit=r.returncode));(out/'commands.json').write_text(json.dumps(results,indent=2));print(label,r.returncode,flush=True)
 if r.returncode:raise SystemExit(r.returncode)
flags=config['flags']+['-D__SWITCH2__','-I'+str(source),'-DT8B_LIBRARY_SHA256="'+expected+'"','-include',str(base/'include/t8_guest_memory.h')]
run([cc,*flags,'-c',source/'driver_nro.cpp','-o',out/'driver.o'],'compile-driver')
target=out/'me1-t8b-backend-replay';elf=Path(str(target)+'.elf');patched=Path(str(target)+'-patched.elf');nro=Path(str(target)+'.nro')
run([cc,'-specs=/opt/devkitpro/libounce/switch.specs','-mcpu=cortex-a78c+crypto','-mtp=soft','-fPIE','-Wl,-Map,'+str(target)+'.map','-o',elf,out/'driver.o','-Wl,--whole-archive',archive,'-Wl,--no-whole-archive','-L/opt/devkitpro/portlibs/switch2/lib','-L/opt/devkitpro/libounce/lib','-lkaihen','-lvulkan','-lnx','-lm'],'link')
run([prefix+'nm','-u',elf],'undefined-before-patch');assert not (out/'undefined-before-patch.log').read_text().strip()
run(['python3',project/'scripts/patch_replay_libgcc.py',elf,patched],'patch-libgcc')
run([prefix+'nm','-u',patched],'undefined-final');assert not (out/'undefined-final.log').read_text().strip()
run(['/opt/devkitpro/tools/bin/nacptool','--create','ME1 T8b backend replay','me1-sw2','0.2',str(target)+'.nacp'],'nacp')
run(['/opt/devkitpro/tools/bin/elf2nro',patched,nro,'--nacp='+str(target)+'.nacp'],'elf2nro')
run(['python3',project/'scripts/check_nro.py',nro,patched],'check-nro')
dis=subprocess.run([prefix+'objdump','-d',str(patched)],capture_output=True,text=True,check=True).stdout;counts={word:len(re.findall(r'\b'+word+r'\b',dis)) for word in ['axflag','xaflag','cntvct_el0','gcspr_el0','tpidr2_el0']};(out/'instruction-counts.json').write_text(json.dumps(counts,indent=2));assert not any(counts.values()),counts
symbols=subprocess.run([prefix+'nm','--defined-only',str(patched)],capture_output=True,text=True,check=True).stdout;assert not re.search(r'\bconsoleInit$',symbols,re.M)
required=['lift_vc_init','lift_vc_register_buffers','lift_vc_submit_gfx','lift_vc_present','lift_vc_invalidate_memory','lift_vc_shutdown'];assert all(re.search(r'\bT '+name+r'$',symbols,re.M) for name in required)
accepted=base/'nro/me1-t8-videocore-replay.nro';old_hash=hashlib.sha256(accepted.read_bytes()).hexdigest();assert old_hash=='eb31624024471fb87f42b947194be419326d8f20df44e51b241ba560948fbc0f'
result=dict(base_commit='c5daa079f68a9f2fda38cdc0143658887b358dee',backend_normalized_sha256=backend_hash,library_dist=str(dist),library_bytes=dist.stat().st_size,library_sha256=expected,archive_copied_to_ext4=str(archive),nro_bytes=nro.stat().st_size,nro_sha256=hashlib.sha256(nro.read_bytes()).hexdigest(),elf_sha256=hashlib.sha256(patched.read_bytes()).hexdigest(),instructions=counts,undefined_final=[],six_real_functions=required,capture='sdmc:/me1/flip_1686.me1cap',log='sdmc:/me1/t8b-replay.log',viewer_timeout_seconds=30,readback='not available via the six-symbol release ABI; no synthetic GPU hash',accepted_standalone_sha256=old_hash,executed_on_switch=False,driver_source_sha256=hashlib.sha256((source/'driver_nro.cpp').read_bytes()).hexdigest(),driver_source_normalized_sha256=hashlib.sha256((source/'driver_nro.cpp').read_bytes().replace(b'\r\n',b'\n')).hexdigest(),compile_flags=flags)
(out/'summary.json').write_text(json.dumps(result,indent=2));shutil.copy2(nro,project/'dist'/nro.name);assert hashlib.sha256((project/'dist'/nro.name).read_bytes()).hexdigest()==result['nro_sha256']
evidence=Path('/mnt/v/masseffect/me1-sw2/out/e3-t8b-driver-nro-20261123');evidence.mkdir(exist_ok=True)
for f in out.iterdir():
 if f.is_file() and f.suffix in ['.json','.log']:shutil.copy2(f,evidence/f.name)
print(json.dumps(result,indent=2),flush=True)
