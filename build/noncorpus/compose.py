"""Clean link recipe using integrated source build and frozen corpus."""
import hashlib,json,os,shlex,shutil,subprocess,sys,time
from pathlib import Path
import argparse
import object_cache
ap=argparse.ArgumentParser(description=__doc__)
ap.add_argument('--repo',type=Path,required=True)
ap.add_argument('--input-root',type=Path,default=Path(os.environ.get('O2O_INPUT_ROOT', '')) if os.environ.get('O2O_INPUT_ROOT') else None)
ap.add_argument('--worktree',type=Path,required=True)
ap.add_argument('--evidence',type=Path,required=True)
ap.add_argument('--outputs',type=Path,required=True)
ap.add_argument('--commit',required=True)
ap.add_argument('--task',required=True)
ap.add_argument('--corpus-override',type=Path,default=None)
ap.add_argument('--corpus-override-root',type=Path,default=None,help='Optional allowed root directory for --corpus-override')
ap.add_argument('--reference-dir',type=Path,default=None,help='Optional reference directory containing link-selection.json, delivery.json and F4.nacp')
ap.add_argument('--nacp',type=Path,default=None,help='Optional NACP metadata file passed to elf2nro')
ap.add_argument('--icon',type=Path,default=None,help='Optional 256x256 baseline JPEG icon passed to elf2nro')
ap.add_argument('--patches',type=Path,default=Path(os.environ['O2O_COMPOSE_PATCHES']) if os.environ.get('O2O_COMPOSE_PATCHES') else None,help='Optional declarative per-game ELF patch manifest JSON')
ap.add_argument('--light-evidence',action='store_true',help='Opt-in trial evidence mode: skip copying build/switch.elf and build/switch.map into evidence. Keeps delivery.json, source-link-inputs.json and switch-nx2.elf, which seal.py requires; seal.py/freeze.py still copy required receipts/objects themselves.')
ap.add_argument('--min-free-c-gb',type=float,default=25.0)
a=ap.parse_args();R=a.repo.resolve();W=a.worktree.resolve();O=a.evidence;B=a.outputs;C=a.commit
INPUT_ROOT=(a.input_root or (R/'NO-BORRAR')).resolve()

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
wt_git='git';wt_path=str(W)
assert subprocess.check_output([wt_git,'-C',wt_path,'rev-parse','HEAD'],text=True).strip()==C
assert not subprocess.check_output([wt_git,'-C',wt_path,'status','--porcelain'],text=True).strip()
assert shutil.disk_usage(B.parent if B.parent.exists() else W.parent).free>a.min_free_c_gb*1024**3
m=load(O/'configured-inputs.json');assert m['source_commit']==C
cfg=W/'build/noncorpus';link=load(cfg/'link.json')
archive_names=load(cfg/'archives.json')['videocore']['members']
units=validate_units(m,link,archive_names)
ref_dir=a.reference_dir.resolve() if a.reference_dir is not None else ((INPUT_ROOT/'reference') if (INPUT_ROOT/'reference').is_dir() else None)
checked=[];changes=[]
old={}
if ref_dir is not None and (ref_dir/'link-selection.json').is_file():
 baseline=load(ref_dir/'link-selection.json')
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
override_extra={}
if a.corpus_override is not None:
 allowed_root=a.corpus_override_root.resolve() if a.corpus_override_root is not None else (INPUT_ROOT if INPUT_ROOT.exists() else None)
 if allowed_root is not None and not a.corpus_override.resolve().is_relative_to(allowed_root):raise ValueError('External corpus override')
 override_manifest=load(a.corpus_override)
 if set(override_manifest) != {'reference_sha256','objects'}:raise ValueError('Invalid corpus override schema; expected reference_sha256 and objects')
 if override_manifest['reference_sha256'] != corpus['reference_sha256']:raise ValueError('Corpus override reference_sha256 does not match the configured corpus')
 override_objs=override_manifest['objects']
 if not isinstance(override_objs,dict) or not all(isinstance(p,str) and isinstance(h,str) and len(h)==64 for p,h in override_objs.items()):raise ValueError('Invalid corpus override object mapping')
 base_code_names={Path(p).name for p in corpus['objects'] if Path(p).name.startswith('code_') and Path(p).name.endswith('.o')}
 override_by_name={Path(p).name:(p,h) for p,h in override_objs.items() if Path(p).name.startswith('code_') and Path(p).name.endswith('.o')}
 override_extra={Path(p).name:(p,h) for p,h in override_objs.items() if Path(p).name not in base_code_names and ((Path(p).name.startswith('code_') and Path(p).name.endswith('.o')) or Path(p).name=='guest_modules_synth.o')}
 assert len(base_code_names)==465 and base_code_names.issubset(override_by_name)
 corpus['objects']={(override_by_name[Path(p).name][0] if Path(p).name in override_by_name else p):(override_by_name[Path(p).name][1] if Path(p).name in override_by_name else h) for p,h in corpus['objects'].items()}
 for _ename,(_epath,_ehash) in sorted(override_extra.items()):
  corpus['objects'][_epath]=_ehash
for p,h in corpus['objects'].items():assert sha(p)==h
for row in providers['providers'].values():assert sha(row['path'])==row['sha256']
B.mkdir(parents=True,exist_ok=True);assert not (B/'switch.elf').exists(),'clean link requires absent ELF'
cmd=[]
extra_corpus_appended=False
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
  if not extra_corpus_appended and a.corpus_override is not None and override_extra:
   for _ename,(_epath,_ehash) in sorted(override_extra.items()):
    cmd.append(_epath)
   extra_corpus_appended=True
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
def apply_manifest_patches(elf_path, nm_output, manifest, variant):
 import struct
 patches=[p for p in manifest.get('patches',[]) if token_active(p,variant)]
 if not patches:return 0
 sym_addrs={}
 for line in nm_output.splitlines():
  parts=line.split()
  if len(parts)>=2:
   sym_addrs.setdefault(parts[-1],[]).append(int(parts[0],16))
 with Path(elf_path).open('r+b') as elf:
  header=struct.unpack('<16sHHIQQQIHHHHHH',elf.read(64))
  elf.seek(header[6])
  sections=[struct.unpack('<IIQQQQIIQQ',elf.read(header[11])) for _ in range(header[12])]
  for patch in patches:
   sym=patch['symbol']
   matches=sym_addrs.get(sym,[])
   if len(matches)!=1:
    raise ValueError(f"Patch {patch['id']}: expected 1 symbol {sym}, found {len(matches)}")
   delta=int(patch.get('delta',0))
   addr=matches[0]+delta
   expect=[int(w,0) if isinstance(w,str) else int(w) for w in patch['expect_words']]
   repl=[int(w,0) if isinstance(w,str) else int(w) for w in patch['replace_words']]
   nbytes=len(expect)*4
   offs=[sec[4]+addr-sec[3] for sec in sections if (sec[2]&4) and sec[3]<=addr and addr+nbytes<=sec[3]+sec[5]]
   if len(offs)!=1:
    raise ValueError(f"Patch {patch['id']}: address {addr:#x} not uniquely in executable section")
   elf.seek(offs[0])
   got=elf.read(nbytes)
   want=struct.pack(f'<{len(expect)}I',*expect)
   if got!=want:
    raise ValueError(f"Patch {patch['id']}: unexpected bytes at {sym}+{delta:#x}")
   elf.seek(offs[0])
   elf.write(struct.pack(f'<{len(repl)}I',*repl))
 return len(patches)
patch_manifest=load(a.patches) if a.patches is not None else {}
if patch_manifest:
 applied_patches=apply_manifest_patches(B/'switch-nx2.elf',nm,patch_manifest,m.get('variant',{}))
 print('PASS manifest patches',applied_patches,flush=True)
if m['variant'].get('ctx_inline') == 'ON':
 run(['python3',W/'tools/patch_ctx_inline.py',B/'switch-nx2.elf'],'patch-ctx-inline.log')
wraps = m.get('variant', {}).get('post_link_wraps')
if wraps and wraps != 'OFF':
 wrap_cmd = ['python3', W/'tools/rewrite_wraps.py', B/'switch-nx2.elf']
 if isinstance(wraps, list):
  for sym in wraps:
   wrap_cmd += ['--wrap', sym]
 run(wrap_cmd, 'rewrite-wraps.log')
nacp_path=a.nacp.resolve() if a.nacp is not None else ((ref_dir/'F4.nacp') if (ref_dir is not None and (ref_dir/'F4.nacp').is_file()) else None)
game_tag=patch_manifest.get('game_tag','O2O')
nro=O/(a.task+'-'+m['variant']['name'].upper()+'-'+game_tag+'.nro')
elf2nro_cmd=['/opt/devkitpro/tools/bin/elf2nro',B/'switch-nx2.elf',nro]
if nacp_path is not None:
 shutil.copyfile(nacp_path,O/nacp_path.name)
 elf2nro_cmd.append('--nacp='+str(O/nacp_path.name))
if a.icon is not None:
 elf2nro_cmd.append('--icon='+str(a.icon.resolve()))
run(elf2nro_cmd,'elf2nro.log')
run(['python3',W/'scripts/check_nro.py',nro,B/'switch-nx2.elf'] + (['--require-icon'] if a.icon is not None else []),'check_nro.log')
for name in (['switch-nx2.elf'] if a.light_evidence else ['switch.elf','switch-nx2.elf','switch.map']):shutil.copyfile(B/name,O/name)
ref=None
if ref_dir is not None and (ref_dir/'delivery.json').is_file():
 ref=load(ref_dir/'delivery.json');assert sha(ref['nro'])==link['reference_sha256']
delivery=dict(task=a.task,variant=m['variant'],status='PASS_LINK_CHECK_NRO_AND_ABI',source_commit=C,nro=str(nro),sha256=sha(nro),bytes=nro.stat().st_size,elf_sha256=sha(B/'switch.elf' if a.light_evidence else O/'switch.elf'),final_elf_sha256=sha(O/'switch-nx2.elf'),reference_sha256=(ref['sha256'] if ref else None),reference_bytes=(ref['bytes'] if ref else None),binary_identical=(sha(nro)==ref['sha256'] if ref else None),byte_delta=(nro.stat().st_size-ref['bytes'] if ref else None),compiled_units=len(units),frozen_corpus=patch_manifest.get('corpus_count',len(corpus['objects'])),reference_member_comparisons=len(changes),identical_reference_objects=sum(c['identical'] for c in changes),ISA='PENDING',review='PENDING',graphics='NOT_VALIDATED',FTP=False,provenance_limits='SDK boundaries retained; no global source provenance claim')
if a.light_evidence:
 delivery.update(light_evidence=True,evidence_omitted=['switch.elf','switch.map'],build_elf=str(B/'switch.elf'),build_map=str(B/'switch.map'),map_sha256=sha(B/'switch.map'))
save('delivery.json',delivery)
print('PASS check_nro',sha(nro),nro.stat().st_size,flush=True)



