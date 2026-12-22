#!/usr/bin/env python3
"""T39 standalone composition; preserve the pending sealed ELF/NRO identities."""
from pathlib import Path
import hashlib,json,os,shutil,struct,subprocess,sys
r=Path(__file__).resolve().parents[1];out=r/'out/t39';out.mkdir(exist_ok=True)
commit='abcef22c59308944d3a21bb985ad72ba23be83b7';name='multicore-litmus-pending-t39'
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def git(*args):return subprocess.check_output(['git','-C',str(r),*args])
def save(name,value):(out/name).write_text(json.dumps(value,indent=2)+'\n')
def run(command,label):
 with (out/(label+'.log')).open('w') as log:subprocess.run([str(x) for x in command],cwd=r,check=True,stdout=log,stderr=subprocess.STDOUT)
 print('PASS',label,flush=True)
def text_bytes(elf):
 raw=Path(elf).read_bytes();assert raw[:6]==b'\x7fELF\x02\x01'
 shoff=struct.unpack_from('<Q',raw,40)[0];size,count,names=struct.unpack_from('<HHH',raw,58)
 sections=[struct.unpack_from('<IIQQQQIIQQ',raw,shoff+i*size) for i in range(count)]
 ns=sections[names];strings=raw[ns[4]:ns[4]+ns[5]]
 section=next(x for x in sections if strings[x[0]:].split(b'\0',1)[0]==b'.text')
 return section[3],raw[section[4]:section[4]+section[5]]
expected=json.loads((r/'docs/reports/t38-litmus-delta/pending-artifact.json').read_text())
if sys.argv[1]=='test':
 assert not out.joinpath('reference').exists(),'Use a new evidence directory, never clean an old run'
 # Compare committed probe inputs, not the differently configured official game runtime.
 # Export four candidate reference inputs for the unmodified provenance verifier only.
 reference=out/'reference';reference.mkdir();shutil.copytree(r/'probe/multicore_litmus',reference/'probe/multicore_litmus',ignore=shutil.ignore_patterns('__pycache__'))
 provenance=[]
 for p in sorted((r/'probe/multicore_litmus').rglob('*')):
  if not p.is_file() or '__pycache__' in p.parts:continue
  rel=str(p.relative_to(r));raw=git('show',commit+':'+rel);assert p.read_bytes()==raw,rel;provenance.append({'path':rel,'sha256':sha(p)})
 for rel in ['runtime/bare/dispatch_guest.S','runtime/bare/label_access.h','runtime/bare/gnm/gnm_driver.c','docs/reports/t22-switch-two-core/b1-source-manifest.json']:
  p=reference/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(git('show',commit+':'+rel))
 for rel in ['scripts/check_nro.py','scripts/t8b_audit_switch_tls.py']:
  p=reference/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes((r/rel).read_bytes())
 save('probe-inputs.json',{'source':commit,'inputs':provenance,'game_runtime_unchanged':True,'candidate_reference_only':str(reference)})
 old=Path('/home/icasula/e1-multicore-litmus-20261124/project/multicore-litmus.nro')
 paths=[old,*sorted((r/'dist').glob('*.nro'))]
 for root in ['/home/icasula/e2-t24-menu-perf/dist','/home/icasula/e2-t29-async-telemetry/dist']:paths+=list(Path(root).glob('*.nro'))
 save('preserved-before.json',[{'path':str(p),'bytes':p.stat().st_size,'sha256':sha(p)} for p in paths])
 run([sys.executable,'-B',reference/'probe/multicore_litmus/verify_pending.py',out/'reproduced'],'pending-verifier')
 print('TESTS_COMPLETE',flush=True)
elif sys.argv[1]=='deliver':
 pending=Path(expected['nro']);sealed_elf=pending.with_suffix('.elf');fresh=out/'reproduced/project/multicore-litmus.elf'
 assert sha(pending)==expected['nro_sha256'] and pending.stat().st_size==expected['nro_bytes']
 assert sha(sealed_elf)==expected['elf_sha256']
 tested=json.loads((out/'reproduced/result.json').read_text());assert tested['status']=='PASS' and tested['build_id']==expected['build_id']
 address,text=text_bytes(sealed_elf);new_address,new_text=text_bytes(fresh)
 assert address==new_address and text==new_text and hashlib.sha256(text).hexdigest()==expected['tested_text_sha256']
 # The newly executed branch build proves the same complete executable text.
 # Deploy the sealed prepared artifact so pending-artifact's FULL ELF and NRO SHA remain exact.
 dest=r/'dist'/(name+'.nro');destelf=r/'dist'/(name+'.elf')
 if dest.exists() or destelf.exists():
  assert dest.exists() and destelf.exists() and sha(dest)==expected['nro_sha256'] and sha(destelf)==expected['elf_sha256'],'Never replace a different artifact'
 else:
  shutil.copy2(pending,dest);shutil.copy2(sealed_elf,destelf)
 assert sha(dest)==expected['nro_sha256'] and sha(destelf)==expected['elf_sha256']
 nro_text=dest.read_bytes()[address:address+len(text)]
 assert address==0 and dest.read_bytes()[0x10:0x14]==b'NRO0'
 # elf2nro fills the reserved 0x10..0x7f loader header, not executable instructions.
 assert text[0x10:0x80]==bytes(0x70)
 assert nro_text[:0x10]==text[:0x10] and nro_text[0x80:]==text[0x80:],'Executable payload differs outside NRO header'
 header_diff=[i for i,(a,b) in enumerate(zip(text,nro_text)) if a!=b]
 save('nro-elf-text-binding.json',{'status':'PASS','elf_text_sha256':hashlib.sha256(text).hexdigest(),'loader_header_range':[16,128],'header_difference_offsets':header_diff,'all_executable_payload_bytes_equal':True})
 run([sys.executable,'-B',r/'scripts/check_nro.py',dest,destelf],'final-check-nro')
 run([sys.executable,'-B',r/'scripts/t8b_audit_switch_tls.py',destelf,out/'final-isa.json','--require-clean'],'final-isa')
 for artifact in [dest,destelf]:assert expected['build_id'].encode() in artifact.read_bytes()
 qemu=(out/'reproduced/arm-test.log').read_text();assert all('PENDING_PHASE='+str(i)+' status=SMOKE_SAMPLES' in qemu for i in range(6)) and 'PENDING_LOGIC_PASS' in qemu
 for item in json.loads((out/'preserved-before.json').read_text()):assert sha(item['path'])==item['sha256'] and Path(item['path']).stat().st_size==item['bytes']
 current=git('rev-parse','HEAD').decode().strip()
 manifest={'status':'READY_FOR_SINGLE_REVIEW_BEFORE_FTP','task':'T39','branch':'e2/t39-pending-litmus','composition_commit':current,'integration_base':'ab88ece0305640303dcb19da4a7c520f876dd42a','probe_source':commit,'deployment_name':dest.name,'remote_path':'/switch/'+dest.name,'sd_log':'sdmc:/me1/multicore-litmus.log','ftp_log':'/me1/multicore-litmus.log','log_mode':'append; retain existing history and select matching RUN_BEGIN...RUN_END build ID','build_id':expected['build_id'],'nro':{'path':str(dest),'bytes':dest.stat().st_size,'sha256':sha(dest)},'elf':{'path':str(destelf),'bytes':destelf.stat().st_size,'sha256':sha(destelf)},'pending_artifact_exact_full_identity':True,'complete_text':{'address':address,'bytes':len(text),'sha256':hashlib.sha256(text).hexdigest(),'reproduced_text_identical':True,'exact_nro_elf_executable_payload_equal':True,'loader_header_binding':'nro-elf-text-binding.json'},'artifact_selection':'sealed pending artifact retained byte-for-byte; fresh build from exact branch probe passed host/QEMU and has identical complete .text; debug/build path ELF bytes may differ','gates':{'host_and_negative_controls':'PASS','ASan_UBSan':'PASS','persistence_and_error_controls':'PASS','QEMU_six_pending_phases':'PASS','check_nro':'PASS','ISA':'PASS','MRS_TPIDR_EL0':0},'hardware_run':'PENDING','scope':'Six short SMOKE phases; QEMU does not prove weak ARM memory ordering or Horizon. No game/renderer/GPU or 1e9 acceptance claim.','evidence_root':str(out),'previous_probe_and_game_nros_preserved':True}
 save('delivery-manifest.json',manifest);(r/'dist'/(name+'.delivery.json')).write_text(json.dumps(manifest,indent=2)+'\n');print(json.dumps(manifest,indent=2),flush=True)
else:raise SystemExit('expected test or deliver')
