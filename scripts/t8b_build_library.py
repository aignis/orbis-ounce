"""Package validated f952 objects plus real ABI adapter, compile and link a nonexecuted bank."""
from pathlib import Path
import subprocess,json,hashlib,os,shutil
project=Path(__file__).resolve().parents[1];base=Path.home()/'e3-t8-videocore-20261123';up=Path.home()/'e3-t5-f952-20261123/upstream';root=Path.home()/'e3-t8b-tlsfix-library-20261123';root.mkdir(exist_ok=True)
config=json.loads((base/'toolchain-flags.json').read_text());cc=config['cc'];prefix='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-';env=os.environ.copy();env.update(DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64')
commands=[]
def run(cmd,label,input=None):
 p=subprocess.run([str(x) for x in cmd],env=env,input=input,capture_output=True,text=True);(root/(label+'.log')).write_text(p.stdout+p.stderr);commands.append(dict(command=[str(x) for x in cmd],exit=p.returncode,input=input));(root/'commands.json').write_text(json.dumps(commands,indent=2));print(label,p.returncode,flush=True)
 if p.returncode:raise SystemExit(p.returncode)
 return p.stdout
accepted=base/'nro/me1-t8-videocore-replay.nro';accepted_hash=hashlib.sha256(accepted.read_bytes()).hexdigest();assert accepted_hash=='eb31624024471fb87f42b947194be419326d8f20df44e51b241ba560948fbc0f'
manifest=json.loads((base/'source-manifest.json').read_text());flags=config['flags']+['-D__SWITCH2__','-I'+str(up/'externals/sirit/src'),'-include',str(base/'include/t8_guest_memory.h')]
digest=hashlib.sha256(b''.join(p.read_bytes() for p in sorted((base/'include').rglob('*.h')))).hexdigest();objects=[];inventory=[]
for rel in manifest['video_core']+manifest['shader']+manifest['sirit']:
 name=rel.replace('/','__');obj=base/'objects'/(name+'.o');source=base/rel if (base/rel).exists() else up/rel
 expected=hashlib.sha256(source.read_bytes()+json.dumps(flags).encode()+digest.encode()).hexdigest();assert (base/'objects'/(name+'.sha256')).read_text()==expected,rel
 objects.append(obj);inventory.append(dict(source=rel,object=str(obj),sha256=hashlib.sha256(obj.read_bytes()).hexdigest(),stamp=expected))
assert len(objects)==117
for location in ['adapter-build','support']:
 assert all(x['exit']==0 for x in json.loads((base/location/'results.json').read_text()))
 objects += [p for p in sorted((base/location).glob('*.o')) if p.name!='main.o']
abi=root/'abi';abi.mkdir(exist_ok=True)
for name in ['backend.cpp','link_bank.cpp','lift_videocore_abi.h']:shutil.copy2(project/'renderer/switch_videocore/abi'/name,abi/name)
abi_flags=config['flags']+['-D__SWITCH2__','-include',str(base/'include/t8_guest_memory.h'),'-I'+str(abi)]
for source in ['backend.cpp','link_bank.cpp']:run([cc,*abi_flags,'-c',abi/source,'-o',root/(source+'.o')],source+'-compile')
objects.append(root/'backend.cpp.o');libs=[];excluded_libraries=[]
for lib in sorted((Path.home()/'e3-t8b-tlsfix-20261123/glslang').rglob('*.a')):
 members=run([prefix+'ar','t',lib],'members-'+lib.name).splitlines()
 if members==['stub.o']:excluded_libraries.append(str(lib))
 else:libs.append(lib)
archive=root/'libshadps4_videocore_sw2.a'
# MRI ADDLIB merges actual archive members, never nests archives.
mri='CREATE '+str(archive)+'\n'+''.join('ADDMOD '+str(p)+'\n' for p in objects)+''.join('ADDLIB '+str(p)+'\n' for p in libs)+'SAVE\nEND\n'
assert not archive.exists(),'preserve existing archive before repeating packaging'
run([prefix+'ar','-D','-M'],'archive',mri)
run([prefix+'ranlib','-D',archive],'ranlib')
run([prefix+'nm','-g','--defined-only','-P',archive],'defined-symbols')
run([prefix+'nm','-g','-u','-P',archive],'undefined-member-symbols')
# Whole archive forces project closure; this executable is a LINK BANK, not an NRO/game.
elf=root/'abi-link-bank.elf'
run([cc,'-specs=/opt/devkitpro/libounce/switch.specs','-mcpu=cortex-a78c+crypto','-mtp=soft','-fPIE','-Wl,-Map,'+str(root/'abi-link-bank.map'),'-o',elf,root/'link_bank.cpp.o','-Wl,--whole-archive',archive,'-Wl,--no-whole-archive','-L/opt/devkitpro/portlibs/switch2/lib','-L/opt/devkitpro/libounce/lib','-lkaihen','-lvulkan','-lnx','-lm'],'link-bank')
undefined=run([prefix+'nm','-u',elf],'bank-undefined');assert not undefined.strip()
defs=(root/'defined-symbols.log').read_text();required=['lift_vc_init','lift_vc_register_buffers','lift_vc_submit_gfx','lift_vc_present','lift_vc_invalidate_memory','lift_vc_shutdown']
for symbol in required:assert any(line.startswith(symbol+' T ') for line in defs.splitlines()),symbol
summary=dict(upstream='f952ac205b8b31f52e47c37a15e0b22b9558f2aa',abi_source='74fafc6096b9fe0b304e1869709409d149c2f727',objects117=inventory,auxiliary_objects=[str(p) for p in objects[117:]],glslang_libraries=[str(p) for p in libs],excluded_stub_only_libraries=excluded_libraries,toolchain=config,abi_flags=abi_flags,archive=str(archive),archive_bytes=archive.stat().st_size,archive_sha256=hashlib.sha256(archive.read_bytes()).hexdigest(),six_abi_defined=required,bank_undefined=[],executed=False,accepted_nro_sha256_before=accepted_hash,accepted_nro_sha256_after=hashlib.sha256(accepted.read_bytes()).hexdigest())
run(['python3',project/'scripts/t8b_audit_switch_tls.py',archive,root/'tls-audit.json','--require-clean'],'tls-audit')
assert summary['accepted_nro_sha256_before']==summary['accepted_nro_sha256_after'];(root/'summary.json').write_text(json.dumps(summary,indent=2));print('ARCHIVE_READY',summary['archive_bytes'],summary['archive_sha256'],flush=True)
