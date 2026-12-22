"""Clean link recipe using integrated source build and frozen corpus."""
import hashlib,json,os,shlex,shutil,subprocess,sys,time
from pathlib import Path
import argparse
import object_cache
ap=argparse.ArgumentParser(description=__doc__)
ap.add_argument('--repo',type=Path,required=True)
ap.add_argument('--worktree',type=Path,required=True)
ap.add_argument('--evidence',type=Path,required=True)
ap.add_argument('--outputs',type=Path,required=True)
ap.add_argument('--commit',required=True)
ap.add_argument('--task',required=True)
ap.add_argument('--corpus-override',type=Path,default=None)
ap.add_argument('--light-evidence',action='store_true',help='Opt-in trial evidence mode: skip copying build/switch.elf and build/switch.map into evidence. Keeps delivery.json, source-link-inputs.json and switch-nx2.elf, which seal.py requires; seal.py/freeze.py still copy required receipts/objects themselves.')
ap.add_argument('--min-free-c-gb',type=float,default=25.0)
a=ap.parse_args();R=a.repo.resolve();W=a.worktree.resolve();O=a.evidence;B=a.outputs;C=a.commit

def load(p):return json.loads(Path(p).read_text())
_sha_cache={};_resolved_paths={}
def sha(p):
 path=Path(p);raw=str(path)
 try:
  resolved=_resolved_paths.get(raw)
  if resolved is None:
   resolved=str(path.resolve());_resolved_paths[raw]=resolved
  st=path.stat();key=(resolved,st.st_size,st.st_mtime_ns)
 except OSError:
  key=None
 if key is not None:
  cached=_sha_cache.get(key)
  if cached is not None:return cached
 with path.open('rb') as f:digest=hashlib.file_digest(f,'sha256').hexdigest()
 if key is not None:_sha_cache[key]=digest
 return digest
def save(n,x):(O/n).write_text(json.dumps(x,indent=2)+'\n')
def token_active(token,variant):
 vf=token.get('variant_flag')
 if not vf:return True
 if isinstance(vf,list):return any(variant.get(f)=='ON' for f in vf)
 return variant.get(vf)=='ON'
def validate_units(manifest,link,archive_names):
 archive_names=list(archive_names)
 assert len(archive_names)==len(set(archive_names)), ('duplicate archive member names',)
 names=[u['name'] for u in manifest['units']]
 assert len(names)==len(set(names)), ('duplicate unit names', sorted(n for n in set(names) if names.count(n)>1))
 units={u['name']:u for u in manifest['units']}
 role_map=manifest.get('link_role_map',{});variant=manifest.get('variant',{})
 link_unit_names={role_map.get(t['unit'],t['unit']) for t in link['tokens'] if 'unit' in t and token_active(t,variant)}
 expected_units=link_unit_names|set(archive_names)
 missing=sorted(expected_units-set(units));extra=sorted(set(units)-expected_units)
 assert not missing, ('missing required link/archive units',missing)
 assert not extra, ('unexpected extra units not selected by link/archives',extra)
 return units
def run(cmd,name):
 with (O/name).open('w') as f:p=subprocess.run(list(map(str,cmd)),stdout=f,stderr=subprocess.STDOUT)
 assert p.returncode==0,(name,p.returncode)
git=['git','--git-dir='+str(R/'.git')]
C=subprocess.check_output(git+['rev-parse',C],text=True).strip()
if sys.platform!='win32' and str(W).startswith(('/mnt/v/','/mnt/c/')):
 wt_git='/mnt/c/Program Files/Git/cmd/git.exe'
 wt_path=('V:/'+str(W)[7:]) if str(W).startswith('/mnt/v/') else ('C:/'+str(W)[7:])
else:
 wt_git='git'
 wt_path=str(W)
assert subprocess.check_output([wt_git,'-C',wt_path,'rev-parse','HEAD'],text=True).strip()==C
# Match build_nro.py: Windows Git owns worktrees on mounted Windows drives; Linux git owns native WSL ext4 paths.
assert not subprocess.check_output([wt_git,'-C',wt_path,'status','--porcelain'],text=True).strip()
assert shutil.disk_usage('/mnt/c').free>a.min_free_c_gb*1024**3 and shutil.disk_usage('/mnt/v').free>40*1024**3
m=load(O/'configured-inputs.json');assert m['source_commit']==C
cfg=W/'build/noncorpus';link=load(cfg/'link.json')
archive_names=load(cfg/'archives.json')['videocore']['members']
units=validate_units(m,link,archive_names)
checked=[];changes=[];baseline=load(R/'NO-BORRAR/reference/link-selection.json')
old={Path(p).name:(p,h) for p,h in baseline['selected']['switch'].items()}
for u in units.values():
 build_root=Path(u['object']).parents[1]
 rec=load(u['receipt']);assert object_cache.commands_equivalent(rec,u['command'],build_root) and rec['compile_returncode']==0,u['name']
 body={k:v for k,v in rec.items() if k!='receipt_digest_sha256'}
 assert hashlib.sha256(json.dumps(body,sort_keys=True,separators=(',',':'),ensure_ascii=True).encode()).hexdigest()==rec['receipt_digest_sha256']
 assert sha(u['object'])==rec['object']['sha256']
 for row in rec['sources']+rec['headers']:
  if row['origin']=='generated':
   gen=object_cache.resolve_receipt_path(row,build_root)
   assert row['sha256_before']==row['sha256_after'] and (not gen.exists() or sha(gen)==row['sha256_after'])
  else:
   assert row['sha256_before']==row['sha256_after']==sha(object_cache.resolve_receipt_path(row,build_root))
  if row['origin']=='git':assert row['git_blob_sha256']==row['sha256_after']
 checked.append(dict(name=u['name'],object=u['object'],sha256=sha(u['object']),receipt=u['receipt'],receipt_sha256=sha(u['receipt'])))
 if u['name'] in old:changes.append(dict(name=u['name'],reference_object=old[u['name']][0],reference_sha256=old[u['name']][1],new_sha256=sha(u['object']),identical=old[u['name']][1]==sha(u['object'])))
corpus=load(cfg/'corpus.json');providers=load(cfg/'providers.json');archive=load(O/'archive-receipt.json')
assert not providers['pending'] and len(archive['members'])==len(archive_names) and {row['member'] for row in archive['members']}==set(archive_names)
assert sha(archive['archive'])==archive['sha256']
override_by_name={}
if a.corpus_override is not None:
 if not a.corpus_override.resolve().is_relative_to((R/'NO-BORRAR').resolve()):raise ValueError('External corpus override')
 override_manifest=load(a.corpus_override)
 override_objs=override_manifest['objects']
 if not all(corpus['objects'].get(p)==h for p,h in override_objs.items()):raise ValueError('Unpinned corpus override')
 base_code_names={Path(p).name for p in corpus['objects'] if Path(p).name.startswith('code_') and Path(p).name.endswith('.o')}
 override_by_name={Path(p).name:(p,h) for p,h in override_objs.items() if Path(p).name.startswith('code_') and Path(p).name.endswith('.o')}
 assert len(base_code_names)==465 and len(override_objs)==465 and len(override_by_name)==465
 assert set(override_by_name)==base_code_names
 corpus['objects']={(override_by_name[Path(p).name][0] if Path(p).name in override_by_name else p):(override_by_name[Path(p).name][1] if Path(p).name in override_by_name else h) for p,h in corpus['objects'].items()}
for p,h in corpus['objects'].items():assert sha(p)==h
for row in providers['providers'].values():assert sha(row['path'])==row['sha256']
B.mkdir(parents=True,exist_ok=True);assert not (B/'switch.elf').exists(),'clean link requires absent ELF'
cmd=[]
for token in link['tokens']:
 if not token_active(token, m.get('variant', {})):
  continue
 if 'option' in token:
  if token['option'] == '-specs=/opt/devkitpro/libnx/switch.specs' and m.get('variant', {}).get('pgo_gen') == 'ON':
   cmd.extend(['-specs=' + str(cfg / 'switch_pgo.specs'), '-Wl,-T,' + str(cfg / 'switch_pgo.ld')])
  else:
   cmd.append(token['option'])
 elif 'unit' in token:cmd.append(units[m.get('link_role_map',{}).get(token['unit'],token['unit'])]['object'])
 elif 'corpus' in token:
  cp=token['corpus'];cname=Path(cp).name
  cmd.append(override_by_name[cname][0] if cname in override_by_name else cp)
 elif 'provider' in token:cmd.append(providers['providers'][token['provider']]['path'])
 elif 'archive' in token:cmd.append(archive['archive'])
 elif 'map' in token:cmd.append('-Wl,-Map,'+str(B/'switch.map'))
 elif 'elf' in token:cmd.append(str(B/'switch.elf'))
 else:raise AssertionError(token)
link_inputs=dict(commit=C,units=checked,corpus=corpus,providers=providers,archive=archive,command=cmd,comparison=changes)
if a.corpus_override is not None:
 link_inputs['corpus_override']=dict(manifest=str(a.corpus_override),manifest_sha256=sha(a.corpus_override),replaced_count=len(override_by_name),effective_count=len(corpus['objects']))
save('source-link-inputs.json',link_inputs)
(O/'run-link.sh').write_text('#!/bin/sh\nset -eu\n'+shlex.join(cmd)+'\n')
os.environ.update(load(cfg/'link-command.json')['env'])
t=time.monotonic();run(['sh',O/'run-link.sh'],'link.log');print('PASS clean link',round(time.monotonic()-t,2),flush=True)
tc='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
nm=subprocess.check_output([tc+'nm','-C','-S',str(B/'switch.elf')],text=True)
snap=[l for l in nm.splitlines() if l.endswith(' T8::Profile::snapshots')];assert len(snap)==1 and int(snap[0].split()[1],16)==0x480
assert len([l for l in nm.splitlines() if l.endswith(' T lift_vc_presentation_snapshot')])==1
run(['python3',W/'scripts/patch_replay_libgcc.py',B/'switch.elf',B/'switch-nx2.elf'],'patch.log')
if m['variant'].get('tune_menu') == 'ON':
 # FSceneView ctor 0x120b8f7..906 stores scaled W/H at +68/+6c and
 # pre-DynRes W/H at +70/+74 (0xe47d58, 0xe47d63 -> xmm4/5).
 # Both final copies in 0x1229960 use the former for destination XY.
 # Change only those ADD immediates, leaving source UV (+78..84), the
 # intermediate passes and the independent ScreenPercentage path alone.
 import struct
 with (B/'switch-nx2.elf').open('r+b') as elf:
  header=struct.unpack('<16sHHIQQQIHHHHHH',elf.read(64))
  elf.seek(header[6])
  sections=[struct.unpack('<IIQQQQIIQQ',elf.read(header[11])) for _ in range(header[12])]
  edits=[]
  for label,delta,reg in [('122a955',0x12c,20),('122ad6f',0xa0,13)]:
   symbol='L_fn_0x1229960_loc_0x'+label
   address,=[int(line.split()[0],16)+delta for line in nm.splitlines() if line.endswith(' '+symbol)]
   offset,=[sec[4]+address-sec[3] for sec in sections if sec[2]&4 and sec[3]<=address and address+36<=sec[3]+sec[5]]
   for step,field,fadd in [(0,0x68,0x1e3e283e),(24,0x6c,0x1e3e281e)]:
    add=0x91000010 | (reg<<5) | (field<<10)
    elf.seek(offset+step)
    if elf.read(12)!=struct.pack('<III',add,0xbc706b9e,fadd):
     raise ValueError(f'Unexpected DynRes copy at {symbol}+{delta+step:#x}')
    edits.append((offset+step,add+(8<<10)))
  for offset,word in edits:
   elf.seek(offset)
   elf.write(struct.pack('<I',word))
  # Redirect the native DynRes controller's frame-time read (L_fn_0xe477e0_loc_0xe48dd5)
  # from 0x276af60 (written by 0xa45132 with CP-side timestamps under LIFT_EARLYFLIP_C2)
  # to unused FSystemSettingsData+0x584 (0x277032c), fed by the host present loop.
  dr_sym='L_fn_0xe477e0_loc_0xe48dd5'
  dr_addr,=[int(line.split()[0],16) for line in nm.splitlines() if line.endswith(' '+dr_sym)]
  dr_off,=[sec[4]+dr_addr-sec[3] for sec in sections if sec[2]&4 and sec[3]<=dr_addr and dr_addr+12<=sec[3]+sec[5]]
  elf.seek(dr_off)
  if elf.read(12)!=struct.pack('<III',0xd295ec10,0xf2a04ed0,0xb8706b93):
   raise ValueError(f'Unexpected DynRes feed load at {dr_sym}')
  elf.seek(dr_off)
  elf.write(struct.pack('<II',0xd2806590,0xf2a04ef0))
if m['variant'].get('ctx_inline') == 'ON':
 run(['python3',W/'tools/patch_ctx_inline.py',B/'switch-nx2.elf'],'patch-ctx-inline.log')
wraps = m.get('variant', {}).get('post_link_wraps')
if wraps and wraps != 'OFF':
 wrap_cmd = ['python3', W/'tools/rewrite_wraps.py', B/'switch-nx2.elf']
 if isinstance(wraps, list):
  for sym in wraps:
   wrap_cmd += ['--wrap', sym]
 run(wrap_cmd, 'rewrite-wraps.log')
shutil.copyfile(R/'NO-BORRAR/reference/F4.nacp',O/'F4.nacp')
nro=O/(a.task+'-'+m['variant']['name'].upper()+'-ME1.nro')
run(['/opt/devkitpro/tools/bin/elf2nro',B/'switch-nx2.elf',nro,'--nacp='+str(O/'F4.nacp')],'elf2nro.log')
run(['python3',W/'scripts/check_nro.py',nro,B/'switch-nx2.elf'],'check_nro.log')
for name in (['switch-nx2.elf'] if a.light_evidence else ['switch.elf','switch-nx2.elf','switch.map']):shutil.copyfile(B/name,O/name)
ref=load(R/'NO-BORRAR/reference/delivery.json');assert sha(ref['nro'])==link['reference_sha256']
delivery=dict(task=a.task,variant=m['variant'],status='PASS_LINK_CHECK_NRO_AND_ABI',source_commit=C,nro=str(nro),sha256=sha(nro),bytes=nro.stat().st_size,elf_sha256=sha(B/'switch.elf' if a.light_evidence else O/'switch.elf'),final_elf_sha256=sha(O/'switch-nx2.elf'),reference_sha256=ref['sha256'],reference_bytes=ref['bytes'],binary_identical=sha(nro)==ref['sha256'],byte_delta=nro.stat().st_size-ref['bytes'],compiled_units=len(units),frozen_corpus=466,reference_member_comparisons=len(changes),identical_reference_objects=sum(c['identical'] for c in changes),ISA='PENDING',review='PENDING',graphics='NOT_VALIDATED',FTP=False,provenance_limits='SDK boundaries retained; no global source provenance claim')
if a.light_evidence:
 delivery.update(light_evidence=True,evidence_omitted=['switch.elf','switch.map'],build_elf=str(B/'switch.elf'),build_map=str(B/'switch.map'),map_sha256=sha(B/'switch.map'))
save('delivery.json',delivery)
print('PASS check_nro',sha(nro),nro.stat().st_size,flush=True)



