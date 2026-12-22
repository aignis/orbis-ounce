#!/usr/bin/env python3
"""Tie the existing console log to the sealed NRO/ELF and candidate components."""
from pathlib import Path
import subprocess,hashlib,json,re,sys,struct
repo=Path(__file__).resolve().parents[1];old=Path(sys.argv[1]);console=Path(sys.argv[2]);out=Path(sys.argv[3]);out.mkdir(exist_ok=False)
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
expected={'multicore-litmus.nro':'941d5ddf0a90cd107515ba3ab2ca14e0511a4b3a8bd3d3f87f2ef9b6f7ddcc63','multicore-litmus.elf':'e5016a9625bbb6169bb1bfbcd901a406e5864a7d85636376fab422ed5069cfcb'}
for name,h in expected.items():assert sha(old/name)==h,(name,sha(old/name))
log=(console/'multicore-litmus.log').read_bytes();assert hashlib.sha256(log).hexdigest()=='d1b087d5d734fba19dfeda1285902733e405150835d7bcb7fd78a5bc4ccdb9b0'
text=log.decode();build='mc-133d1bfcadde5840';assert 'RUN_BEGIN id='+build in text and 'RUN_END id='+build in text
for name in expected:assert build.encode() in (old/name).read_bytes()
manifest=json.loads((console/'download-manifest.json').read_text(encoding='utf-8-sig'));assert manifest['FTP_VERIFY'] and manifest['DownloadedBytes']==len(log) and manifest['SHA256']==hashlib.sha256(log).hexdigest()
def git(commit,path):return subprocess.check_output(['git','show',commit+':'+path],cwd=repo,text=True)
source='probe/multicore_litmus/'
for file in ['source/engine.c','source/platform.c','source/main.c','source/b1_ops.S','source/b2_ops.S','vendor/b2_macros.inc','vendor/label_access.h']:
 assert (old/file).read_text()==git('a9ab8b53',source+file),'sealed project source mismatch: '+file

b1same=git('a9ab8b53',source+'source/b1_ops.S')==git('ad4b4a71','tests/b1_mp_switch/b1_mp.S');assert b1same
b3same=git('a9ab8b53',source+'vendor/label_access.h')==git('ad4b4a71','runtime/bare/label_access.h');assert b3same
before=git('a9ab8b53',source+'vendor/b2_macros.inc');prod=git('ad4b4a71','runtime/bare/dispatch_guest.S');after=prod[prod.index('#ifdef LIFT_INDIRECT_CACHE'):prod.index('    .macro SAVE')].rstrip('\n')+'\n'
def store(s):return s[s.index('    .macro CACHE_STORE'):]
assert store(before)==store(after)
marker=r'    cbz x16,.Lcache_miss\@';assert before[:before.index(marker)]==after[:after.index(marker)]
assert before[before.index('    ldr w2,[x1]'):]==after[after.index('    ldr w2,[x1]'):]
pre='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-';nro=(old/'multicore-litmus.nro').read_bytes();functions={}
for symbol in ['b1_publish_weak','b1_publish_release','b1_publish_fenced','b1_observe_weak','b1_observe_acquire','b1_observe_fenced','b2_publish','b2_read','worker']:
 dis=subprocess.check_output([pre+'objdump','-dl','--disassemble='+symbol,str(old/'multicore-litmus.elf')],text=True);(out/(symbol+'.dis')).write_text(dis)
 words=re.findall(r'^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(.*)$',dis,re.M);assert words,symbol
 for address,word,_ in words:
  a=int(address,16);assert nro[a:a+4]==struct.pack('<I',int(word,16)),(symbol,address)
 ops=[asm for _,_,asm in words];functions[symbol]=dict(start=words[0][0],last=words[-1][0],words=len(words),instruction_sha256=hashlib.sha256(b''.join(struct.pack('<I',int(w,16)) for _,w,_ in words)).hexdigest(),relevant=[dict(pc=a,word=w,asm=asm) for a,w,asm in words if re.match(r'(?:dmb|stlr|ldar|ldapr|ldaxr|stxr|mrs)\b',asm)])
phases=[]
for line in text.splitlines():
 if line.startswith('PHASE_END '):
  fields=dict(x.split('=',1) for x in line.split()[1:]);phase=int(fields['phase']);workers=[dict(x.split('=',1) for x in l.split()[1:]) for l in text.splitlines() if l.startswith('WORKER phase='+str(phase)+' ')]
  phases.append(dict(result=fields,workers=workers,observed_seconds=(int(fields['end'])-int(fields['start']))/int(fields['hz'])))
report=dict(status='PASS',artifact_commit='a9ab8b53',candidate_commit='ad4b4a71',build_id=build,nro_sha256=expected['multicore-litmus.nro'],elf_sha256=expected['multicore-litmus.elf'],log_sha256=hashlib.sha256(log).hexdigest(),binding='Recorded build ID matches sealed NRO/ELF and deployment #595-596; log has no runtime executable hash',effective_process_mask='0x3f',component_comparison=dict(b1_gpr_litmus_byte_identical=b1same,b3_label_header_byte_identical=b3same,b2_store_macro_identical=True,b2_pair_validation_prefix_identical=True,b2_quota_instruction_suffix_identical=True,b2_changed='Global ADRP/ADD quota -> TPIDRRO_EL0 + TLS[504] + TPREL per-thread quota'),functions=functions,phases=phases)
(out/'comparison.json').write_text(json.dumps(report,indent=2)+'\n');print('CONSOLE_ARTIFACT_AND_MACHINE_COMPARISON_PASS',len(phases),'phases')
