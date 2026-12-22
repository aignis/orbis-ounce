"""Freeze review receipts and describe binary differences without equivalence claims."""
import json,hashlib,os,sys,subprocess
from pathlib import Path
import argparse
from freeze import freeze_unit
ap=argparse.ArgumentParser(description=__doc__)
ap.add_argument('--repo',type=Path,required=True);ap.add_argument('--worktree',type=Path,required=True);ap.add_argument('--evidence',type=Path,required=True)
ap.add_argument('--input-root',type=Path,default=Path(os.environ['O2O_INPUT_ROOT']) if os.environ.get('O2O_INPUT_ROOT') else None)
a=ap.parse_args();R=a.repo;W=a.worktree;O=a.evidence;INPUT_ROOT=(a.input_root or (R/'NO-BORRAR')).resolve();REF=INPUT_ROOT/'reference'

sys.path.insert(0,str(W/'scripts/t2041'));from elf import read
load=lambda p:json.loads(Path(p).read_text())
def sha(p):
 with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def save(p,x):p.write_text(json.dumps(x,indent=2)+'\n')
d=load(O/'delivery.json');m=load(O/'configured-inputs.json');selection=load(O/'source-link-inputs.json')
nm=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm','-A','--defined-only',*[u['object'] for u in m['units']],selection['archive']['archive']],text=True)
providers=[l for l in nm.splitlines() if l.endswith(' T lift_2c0_forget_handle')];assert len(providers)==1,providers
finalnm=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm','--defined-only',str(O/'switch-nx2.elf')],text=True)
assert len([l for l in finalnm.splitlines() if l.endswith(' T lift_2c0_forget_handle')])==1
refnm=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm','--defined-only',str(REF/'switch-nx2.elf')],text=True)
assert sum(l.endswith(' T lift_2c0_forget_handle') for l in refnm.splitlines())==1
data,ss,_,_=read(O/'switch-nx2.elf');old,oss,_,_=read(REF/'switch-nx2.elf');sections=[]
for name in sorted(set(ss)|set(oss)):
 s=ss.get(name);b=oss.get(name)
 if not ((s and s[2]&2) or (b and b[2]&2)):continue
 row=dict(section=name,reference_bytes=b[5] if b else 0,candidate_bytes=s[5] if s else 0)
 if b and s and b[1]!=8 and s[1]!=8:
  row['reference_sha256']=hashlib.sha256(old[b[4]:b[4]+b[5]]).hexdigest();row['candidate_sha256']=hashlib.sha256(data[s[4]:s[4]+s[5]]).hexdigest();row['identical']=row['reference_sha256']==row['candidate_sha256']
 sections.append(row)
comparison=dict(reference_sha256=d['reference_sha256'],candidate_sha256=d['sha256'],reference_bytes=d['reference_bytes'],candidate_bytes=d['bytes'],byte_delta=d['byte_delta'],sections=sections,runtime_object_comparison=selection['comparison'],inputs=dict(frozen_corpus=466,compiled_noncorpus_units=272,runtime_roles=83,videocore_members=189,source_built_provider_replacements=selection['providers']['providers']),explanations=['Noncorpus rebuilt from pinned source/configuration instead of reference task objects; code generation and debug/source paths may differ','Ooz pool disabled only in glue; both original Ooz roles retained','Reference autonomous context, timer, exit, runtime and HUD restored privately; sampler pin c9c22855 and NUL filelist reconstructed; private includes preserve shared headers','OunceVK sources stay at Mesa 68c926c2; effective T2602 MESA_GIT_SHA1 and NVK_HORIZON_BUILD_STAMP restored; SDK/Rust/generated provenance limits retained'],global_equivalence=False,graphics_validated=False)
save(O/'comparison.json',comparison)
receipts=O/'receipts';receipts.mkdir(exist_ok=True);rows=[]
for u in m['units']:
 rows.append(freeze_unit(u,O))
save(O/'receipt-index.json',rows)
files=[dict(path=str(p),sha256=sha(p),bytes=p.stat().st_size) for p in sorted(O.iterdir()) if p.is_file() and p.name!='review-isa-inputs.json']
save(O/'review-isa-inputs.json',dict(task=d['task'],source_commit=d['source_commit'],nro=d['nro'],sha256=d['sha256'],elf=str(O/'switch-nx2.elf'),elf_sha256=sha(O/'switch-nx2.elf'),files=files,receipts=rows,unique_forget_handle_provider=providers,review='PENDING',ISA='PENDING',graphics='NOT_VALIDATED',FTP=False))
print(json.dumps(dict(status='PASS_REVIEW_INPUTS_SEALED',sha256=d['sha256'],bytes=d['bytes'],byte_delta=d['byte_delta'],receipts=len(rows),provider=providers)))


