"""Build and seal control and async NROs from one immutable integration commit."""
import argparse,hashlib,json,shutil,subprocess,sys,time
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parent/'noncorpus'))
import object_cache
import configure


def load(p):return configure.load_json_no_duplicates(Path(p).read_text(encoding='utf-8-sig'),source=str(p))
def save(p,x):Path(p).write_text(json.dumps(x,indent=2)+'\n')
def sha(p):
 with Path(p).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
RENDERER_TIERS=('layers/01','layers/02','layers/03','layers/04','layers/05','layers/06','layers/08','layers/09','base','fallback-f952')
def header_shadowed(source_root,git_path):
 prefix='renderer/base133/'
 if not git_path.startswith(prefix):return False
 rest=git_path[len(prefix):]
 for idx,tier in enumerate(RENDERER_TIERS):
  if rest.startswith(tier+'/'):
   rel=rest[len(tier)+1:]
   return any((source_root/prefix/higher/rel).exists() for higher in RENDERER_TIERS[:idx])
 return False


def compute_base_commit(git,source_commit):
 """Return merge-base against integration/me1, falling back to source_commit if absent."""
 try:
  out=subprocess.check_output(git+['merge-base','integration/me1',source_commit],text=True,stderr=subprocess.DEVNULL).strip()
  return out or source_commit
 except subprocess.CalledProcessError:
  return source_commit




def parse_variants(raw, allowed):
 items=[x.strip() for x in raw.split(',') if x.strip()]
 assert items and all(x in allowed for x in items) and len(set(items))==len(items),f"invalid --variants (allowed: {', '.join(allowed)})"
 return items


def prepare_worktree(repo,commit,worktree_dir=None):
 worktree=Path(worktree_dir) if worktree_dir is not None else repo/'.relevo/worktrees/build-nro-detached'
 def to_windows(path):
  text=str(path)
  if text.startswith('/mnt/v/'):return 'V:/'+text[len('/mnt/v/'):]
  if text.startswith('/mnt/c/'):return 'C:/'+text[len('/mnt/c/'):]
  return text
 # Native WSL ext4 paths must NOT use `git worktree add` against a Windows-owned
 # repo on /mnt/v (cross-OS admin paths make worktrees appear prunable to the
 # other OS). Instead, use an isolated local repo with a read-only alternate.
 on_windows_mount=sys.platform!='win32' and str(worktree).startswith(('/mnt/v/','/mnt/c/'))
 if on_windows_mount:
  git=['/mnt/c/Program Files/Git/cmd/git.exe']
  worktree_arg=to_windows(worktree)
  repo_arg=to_windows(repo)
  checkout=git+['-C',worktree_arg]
  if (worktree/'.git').exists():
   subprocess.run(checkout+['checkout','--detach','--force',commit],check=True)
  else:
   worktree.parent.mkdir(parents=True,exist_ok=True)
   subprocess.run(git+['-C',repo_arg,'worktree','add','--detach',worktree_arg,commit],check=True)
 else:
  checkout=['git','-C',str(worktree)]
  if not (worktree/'.git').exists():
   worktree.mkdir(parents=True,exist_ok=True)
   subprocess.run(['git','init','-q',str(worktree)],check=True)
   alt_file=worktree/'.git/objects/info/alternates'
   alt_file.parent.mkdir(parents=True,exist_ok=True)
   alt_file.write_text(f'{repo.resolve()}/.git/objects\n',encoding='utf-8')
   excl_file=worktree/'.git/info/exclude'
   excl_file.parent.mkdir(parents=True,exist_ok=True)
   excl_text=excl_file.read_text(encoding='utf-8') if excl_file.exists() else ''
   if '/.relevo/' not in excl_text:
    excl_file.write_text(excl_text+('\n' if excl_text and not excl_text.endswith('\n') else '')+'/.relevo/\n',encoding='utf-8')
  subprocess.run(checkout+['checkout','--detach','--force',commit],check=True)
 assert subprocess.check_output(checkout+['rev-parse','HEAD'],text=True).strip()==commit,'detached worktree commit mismatch'
 return worktree


def verify_variant_defines(variant, cfg, manifest, build_dir=None):
 """Verify every boolean ON override (vs control) is injected into >=1 TU."""
 if variant == 'control':
  return
 defaults = configure.resolve_variant(cfg, 'control')
 overrides = configure.resolve_variant(cfg, variant)
 units = manifest.get('units', [])
 ninja_text = None
 if build_dir is not None:
  ninja_path = Path(build_dir) / 'build.ninja'
  if ninja_path.is_file():
   ninja_text = ninja_path.read_text(encoding='utf-8', errors='replace')
 for flag, value in overrides.items():
  if value != 'ON' or defaults.get(flag) == 'ON':
   continue
  if flag in ('pgo_use', 'pgo_use_rt'):
   needle = '-fprofile-use='
   matched = [
    u for u in units
    if any(isinstance(tok, str) and needle in tok for tok in u.get('command', []))
   ]
   if not matched:
    raise RuntimeError(f"variant {variant}: flag {flag}=ON has 0 TUs with {needle} in configured-inputs.json/build.ninja")
   if ninja_text is not None and needle not in ninja_text:
    raise RuntimeError(f"variant {variant}: flag {flag}=ON missing from {Path(build_dir) / 'build.ninja'}")
   continue
  needle = {'earlyflip_deferred': 'EARLY_FLIP_DEFERRED'}.get(flag, flag.upper())
  matched = [
   u for u in units
   if any(isinstance(tok, str) and tok.startswith('-D') and needle in tok for tok in u.get('command', []))
  ]
  if not matched:
   raise RuntimeError(f"variant {variant}: flag {flag}=ON has 0 TUs with -D*{needle}* in configured-inputs.json/build.ninja")
  if ninja_text is not None and needle not in ninja_text:
   raise RuntimeError(f"variant {variant}: flag {flag}=ON missing from {Path(build_dir) / 'build.ninja'}")
  if flag == 'orbis_rhi_b1_shadow':
   has_rt = any(u.get('source', '').startswith('runtime/switch/') for u in matched)
   has_ren = any(u.get('source', '').startswith('renderer/base133/') for u in matched)
   if not (has_rt and has_ren):
    raise RuntimeError(f"variant {variant}: flag {flag}=ON must appear in both runtime/switch/ ({has_rt}) and renderer/base133/ ({has_ren})")


def main():
 ap=argparse.ArgumentParser(description=__doc__)
 ap.add_argument('--repo',type=Path,default=Path(__file__).resolve().parent.parent)
 ap.add_argument('--commit',default='main')
 ap.add_argument('--build',type=Path,required=True,help='Ninja build directory')
 ap.add_argument('--output',type=Path,required=True)
 ap.add_argument('--outputs-root',type=Path,default=None,help='Optional root for linked ELF/NRO outputs (default: <output>/linked)')
 ap.add_argument('--patches',type=Path,default=None,help='Optional declarative per-game ELF patch manifest JSON forwarded to compose.py')
 ap.add_argument('--nacp',type=Path,default=None,help='Optional NACP metadata file forwarded to compose.py')
 ap.add_argument('--icon',type=Path,default=None,help='Optional 256x256 icon forwarded to compose.py')
 ap.add_argument('--reference-dir',type=Path,default=None,help='Optional reference directory forwarded to compose.py')
 ap.add_argument('--corpus-override-root',type=Path,default=None,help='Optional allowed root for --corpus-override')
 ap.add_argument('--overlap-diagnostic',action='store_true')
 ap.add_argument('--present-trace',action='store_true',help='Add -DLIFT_PRESENT_TRACE=1 only to lift_videoout.c, lift_async_present.c, tile_manager.cpp, runtime_lift.c and backend.cpp')
 ap.add_argument('--early-flip',action='store_true',help='Add -DLIFT_EXPERIMENT_ASYNC_EARLY_FLIP=1 only to lift_videoout.c')
 ap.add_argument('--draw-pipe',dest='draw_pipe',action='store_true',default=None,help='Add -DT8_DRAW_PIPE=1 only to the 6 TUs that include vk_rasterizer.h')
 ap.add_argument('--no-draw-pipe',dest='draw_pipe',action='store_false',help='Disable -DT8_DRAW_PIPE=1')
 ap.add_argument('--fixed-cores',dest='fixed_cores',action='store_true',default=None,help='Add -DLIFT_EXPERIMENT_FIXED_CORES=1 only to lift_threads.c, lift_2c0.c and runtime_lift.c')
 ap.add_argument('--no-fixed-cores',dest='fixed_cores',action='store_false',help='Disable -DLIFT_EXPERIMENT_FIXED_CORES=1')
 ap.add_argument('--variants',default='control',help='Comma-separated variants from the selected commit (default: control)')
 ap.add_argument('--jobs',type=int,default=12,help='Parallel ninja compile jobs (default: 12)')
 ap.add_argument('--allow-branch',action='store_true',help='Allow building a non-integration commit (e.g. candidate branch)')
 ap.add_argument('--full-verify-inputs',action='store_true',help='Force full SHA-256 verification of protected inputs (always on for non --allow-branch builds)')
 ap.add_argument('--worktree-dir',type=Path,default=None,help='Detached worktree path (default: <repo>/.relevo/worktrees/build-nro-detached)')
 ap.add_argument('--light-evidence',action='store_true',help='Forward --light-evidence to compose.py to skip copying switch.elf/switch.map into evidence')
 ap.add_argument('--task',default='T3682')
 ap.add_argument('--object-cache-dir',type=Path)
 ap.add_argument('--no-object-cache',action='store_true')
 ap.add_argument('--corpus-override',type=Path,default=None,help='Optional corpus override manifest JSON')
 ap.add_argument('--dry-run',action='store_true',help='Prepare and report cache hits/stale units without compiling or linking')
 ap.add_argument('--min-free-c-gb',type=float,default=25.0,help='Minimum free space in GiB on /mnt/c (default: 25.0)')
 a=ap.parse_args();assert a.jobs>=1,'--jobs must be >= 1';R=a.repo.resolve();B=a.build.resolve();O=a.output.resolve();git=['git','--git-dir='+str(R/'.git')]
 cache_dir=None if a.no_object_cache else (a.object_cache_dir.resolve() if a.object_cache_dir else object_cache.default_object_cache_dir(B))
 expected_ref=a.commit if a.allow_branch else 'integration/me1'
 C=subprocess.check_output(git+['rev-parse',a.commit],text=True).strip()
 assert subprocess.check_output(git+['rev-parse',expected_ref],text=True).strip()==C,'integration commit required'
 cfg=configure.load_json_no_duplicates(subprocess.check_output(git+['show',C+':build/noncorpus/config.json'],text=True),source=f'{C}:build/noncorpus/config.json')
 try:
  selected=parse_variants(a.variants,configure.variant_names(cfg))
 except ValueError as exc:
  ap.error(str(exc))
 has_async='async' in selected
 assert not O.exists(),'output must be fresh; preserve prior attempts'
 assert shutil.disk_usage('/mnt/c').free>a.min_free_c_gb*1024**3 and shutil.disk_usage('/mnt/v').free>40*1024**3
 W=prepare_worktree(R,C,a.worktree_dir.resolve() if a.worktree_dir else None);HERE=W/'build/noncorpus'
 check_script=W/'tools/check_build_inputs.py'
 check_text=check_script.read_text(encoding='utf-8',errors='replace')
 check_cmd=[sys.executable,check_script,'--repo',R]
 if a.allow_branch and '--allow-unreviewed-recipes' in check_text:
  check_cmd.append('--allow-unreviewed-recipes')
 if (a.full_verify_inputs or not a.allow_branch) and '--full-verify' in check_text:
  check_cmd.append('--full-verify')
 subprocess.run(check_cmd,check=True)
 if a.corpus_override and a.corpus_override_root is not None and not a.corpus_override.resolve().is_relative_to(a.corpus_override_root.resolve()):
  raise ValueError('External corpus override')
 O.mkdir(parents=True);start=time.monotonic();manifests={};builds={};commands=[]
 def run(cmd,log):
  commands.append(list(map(str,cmd)));save(O/'commands.json',commands)
  with Path(log).open('w') as f:p=subprocess.run(list(map(str,cmd)),stdout=f,stderr=subprocess.STDOUT)
  assert p.returncode==0,(str(log),p.returncode)
 # Receipt validation includes generated inputs and transformation scripts. Reuse never
 # relies solely on timestamps or a manually copied historical selection.
 cache={}
 def digest(p):
  p=Path(p);s=p.stat();key=(str(p),s.st_size,s.st_mtime_ns)
  if key not in cache:cache[key]=sha(p)
  return cache[key]
 def valid(u):
  try:
   return object_cache.validate_receipt(load(u['receipt']),u['object'],u['command'],B,commit=C,header_shadowed_fn=header_shadowed,digest_fn=digest,transform_cmds=u.get('transform_commands'))
  except (OSError,KeyError,ValueError):return False
 base_commit=compute_base_commit(git,C)
 ref_cache_key=configure.compute_shader_cache_key_from_git(git,base_commit) if base_commit!=C else None
 shader_cache_key=None
 for variant in selected:
  E=O/variant;E.mkdir()
  cfg_cmd=['python3',HERE/'configure.py','--repo',R,'--commit',C,'--build',B,'--evidence',E,'--variant',variant,'--prepare']
  if a.overlap_diagnostic:cfg_cmd.append('--overlap-diagnostic')
  if a.present_trace:cfg_cmd.append('--present-trace')
  if a.early_flip:cfg_cmd.append('--early-flip')
  if a.draw_pipe is not None:
   cfg_cmd.append('--draw-pipe' if a.draw_pipe else '--no-draw-pipe')
  if a.fixed_cores is not None:
   cfg_cmd.append('--fixed-cores' if a.fixed_cores else '--no-fixed-cores')
  if a.no_object_cache:cfg_cmd.append('--no-object-cache')
  elif a.object_cache_dir:cfg_cmd+=['--object-cache-dir',cache_dir]
  run(cfg_cmd,E/'configure.log')
  m=load(E/'configured-inputs.json');assert m['source_commit']==C
  verify_variant_defines(variant,cfg,m,B)
  if shader_cache_key is None:
   shader_cache_key=configure.compute_shader_cache_key(B/'source')
  print(configure.format_prebuild_summary(variant,cfg,m['variant'],shader_cache_key,reference_cache_key=ref_cache_key),flush=True)
  stale=[u for u in m['units'] if not valid(u)];t=time.monotonic()
  if not a.dry_run:
   if stale:run(['ninja','-d','keepdepfile','-C',B,f'-j{a.jobs}',*[u['object'] for u in stale]],E/'compile.log')
   assert all(valid(u) for u in m['units']),'invalid generated compile receipt'
   if cache_dir:
    for u in m['units']:
     if u.get('cache_bucket'):object_cache.store_cached_object(cache_dir,u['cache_bucket'],u['object'],u['receipt'],load(u['receipt']))
  builds[variant]=dict(compiled=[u['name'] for u in stale],reused=len(m['units'])-len(stale),seconds=time.monotonic()-t,dry_run=a.dry_run)
  save(E/'build-result.json',builds[variant]);manifests[variant]=m
  print(variant,'compiled',len(stale),'reused',builds[variant]['reused'],flush=True)
 draw_pipe_values={m['variant']['draw_pipe']=='ON' for m in manifests.values()}
 draw_pipe_meta=next(iter(draw_pipe_values)) if len(draw_pipe_values)==1 else None
 fixed_cores_values={m['variant']['fixed_cores']=='ON' for m in manifests.values()}
 fixed_cores_meta=next(iter(fixed_cores_values)) if len(fixed_cores_values)==1 else None
 if shader_cache_key is None:
  shader_cache_key=configure.compute_shader_cache_key(B/'source')
 if a.dry_run:
  save(O/'batch.json',dict(status='PASS_DRY_RUN',selected_variants=selected,source_commit=C,base_commit=base_commit,draw_pipe=draw_pipe_meta,fixed_cores=fixed_cores_meta,shader_cache_key=shader_cache_key,variants={v:dict(variant=manifests[v]['variant']) for v in selected},builds=builds))
  print('PASS dry-run',C,flush=True)
  return
 differences=[]
 if has_async:
  assert 'control' in manifests,'async variant requires control in the same batch'
  control={u['name']:u for u in manifests['control']['units']}
  # Qualification: every coherent async source must match its Git blob at the
  # declared integration commit C. The T4058 async base is kept as an informative
  # reference only; it can never relax the check. Any mismatch aborts closed here,
  # before archive/compose, so no unqualified NRO can be produced.
  qualification=[]
  reference_commit='7049baee46c622d3a219bad6dd938242942316a0'
  # T3620 reference sources are in Git. Fail if a blob is absent.
  for name in ('lift_videoout.o','lift_videocore_bridge.o','lift_async_present_off.o',
               'lift_render_job.o','backend.cpp.o'):
   u=next(u for u in manifests['control']['units'] if u['name']==name)
   reference_blob=hashlib.sha256(subprocess.check_output(git+['show',reference_commit+':'+u['source']])).hexdigest()
   commit_blob=hashlib.sha256(subprocess.check_output(git+['show',C+':'+u['source']])).hexdigest()
   assert u['source_sha256']==commit_blob,('source not from declared commit',u['source'])
   qualification.append(dict(role=name,source=u['source'],sha256=u['source_sha256'],commit_blob_sha256=commit_blob,reference_blob_sha256=reference_blob,status='same_as_reference' if reference_blob==u['source_sha256'] else 'changed_since_reference',reference_commit=reference_commit))
  save(O/'async-source-qualification.json',dict(reference_nro='60af5f78e93a05b709ae733bb102b13519fcaa948e8502048f4c1f481a145e9d',same_commit=C,units=qualification))
  on={u['name']:u for u in manifests['async']['units']}
  for name,u in control.items():
   other=manifests['async']['link_role_map'].get(name,name);v=on[other]
   if digest(u['object'])!=digest(v['object']) or u['command']!=v['command']:
    assert name=='lift_async_present_off.o' and other=='lift_async_present_on.o'
    assert u['source']==v['source'] and u['source_sha256']==v['source_sha256']
    def normalized(x):
     return [t for t in x['command'] if t not in [x['object'],x['depfile']] and not t.startswith('-DLIFT_EXPERIMENT_ASYNC_PRESENT=')]
    assert normalized(u)==normalized(v),'unexpected variant compiler option difference'
    differences.append(dict(control=name,async_role=other,control_sha256=digest(u['object']),async_sha256=digest(v['object']),source=u['source'],define=dict(control=0,async_value=1)))
  assert len(on)==len(control) and len(differences)==1,'async selection must change exactly one role'
 shared=O/'shared';shared.mkdir()
 run(['python3',HERE/'archive.py','--build',B,'--evidence',shared,'--manifest',O/selected[0]/'configured-inputs.json'],shared/'archive.log')
 archive=load(shared/'archive-receipt.json')
 for variant,m in manifests.items():
  units={u['name']:u for u in m['units']}
  if all(digest(units[member['member']]['object'])==member['sha256'] for member in archive['members']):
   save(O/variant/'archive-receipt.json',archive)
  else:
   for stale in (B/'archive-inputs',B/'libvideocore-source.a'):
    if stale.is_symlink() or stale.is_file():stale.unlink()
    elif stale.is_dir():shutil.rmtree(stale)
   E=O/variant
   run(['python3',HERE/'archive.py','--build',B,'--evidence',E,'--manifest',E/'configured-inputs.json'],E/'archive.log')
   v_archive=load(E/'archive-receipt.json')
   for member in v_archive['members']:assert digest(units[member['member']]['object'])==member['sha256']
 if has_async:
  diff=dict(status='PASS_ASYNC_ONLY_SELECTION_DELTA',source_commit=C,changed=differences,identical_units=len(control)-1,shared_archive_sha256=archive['sha256'],shared_archive_members=len(archive['members']),providers_sha256=digest(HERE/'providers.json'),corpus_sha256=digest(HERE/'corpus.json'),link_options_sha256=digest(HERE/'link.json'),inherited_limits='Experimental async admission risks and SDK/generated/Rust provenance limits retained; review/ISA/graphics pending')
  save(O/'selection-diff.json',diff)
 # Selected manifests (and bounded delta when async is selected) exist before clean link.
 outputs_root=a.outputs_root.resolve() if a.outputs_root is not None else (O/'linked')
 for variant in selected:
  E=O/variant;outputs=outputs_root/variant
  compose_cmd=['python3',HERE/'compose.py','--repo',R,'--worktree',W,'--evidence',E,'--outputs',outputs,'--commit',C,'--task',a.task,'--min-free-c-gb',str(a.min_free_c_gb)]
  if a.corpus_override is not None:compose_cmd+=['--corpus-override',a.corpus_override.resolve()]
  if a.corpus_override_root is not None:compose_cmd+=['--corpus-override-root',a.corpus_override_root.resolve()]
  if a.patches is not None:compose_cmd+=['--patches',a.patches.resolve()]
  if a.nacp is not None:compose_cmd+=['--nacp',a.nacp.resolve()]
  if a.icon is not None:compose_cmd+=['--icon',a.icon.resolve()]
  if a.reference_dir is not None:compose_cmd+=['--reference-dir',a.reference_dir.resolve()]
  if a.light_evidence:compose_cmd.append('--light-evidence')
  run(compose_cmd,E/'compose.log')
  print('PASS link/check_nro',variant,load(E/'delivery.json')['sha256'],flush=True)
  run(['python3',HERE/'seal.py','--repo',R,'--worktree',W,'--evidence',E],O/(variant+'-seal.log'))
 deliveries={v:load(O/v/'delivery.json') for v in selected}
 batch_status='PASS_TWO_VARIANTS_LINK_CHECK_NRO_AND_SEALED_RECEIPTS' if has_async else f"PASS_{selected[0].upper().replace('-','_')}_ONLY_LINK_CHECK_NRO_AND_SEALED_RECEIPTS"
 batch_doc=dict(status=batch_status,selected_variants=selected,source_commit=C,base_commit=base_commit,draw_pipe=draw_pipe_meta,fixed_cores=fixed_cores_meta,shader_cache_key=shader_cache_key,overlap_diagnostic=a.overlap_diagnostic,seconds=time.monotonic()-start,variants=deliveries,builds=builds,review_inputs={v:dict(path=str(O/v/'review-isa-inputs.json'),sha256=sha(O/v/'review-isa-inputs.json')) for v in deliveries},FTP=False,review='PENDING',ISA='PENDING')
 if has_async:
  batch_doc.update(selection_diff_sha256=sha(O/'selection-diff.json'),qualification_sha256=sha(O/'async-source-qualification.json'))
 save(O/'batch.json',batch_doc)
 if outputs_root.is_dir():save(outputs_root/'batch.json',batch_doc)
 print('PASS one execution,',('two variants, one commit, async-only delta' if has_async else 'control-only variant, one commit'),C,flush=True)


if __name__=='__main__':main()
