#!/usr/bin/env python3
"""Isolated Switch 2 link verification; does not publish or deploy the NRO."""
import hashlib,json,os,re,shutil,subprocess,sys
from pathlib import Path
root=Path(__file__).resolve().parents[1];base=Path(sys.argv[1]).resolve();old=Path('/var/tmp/e1-unified-nro-20261123/src')
def option(name,default):
 return sys.argv[sys.argv.index(name)+1] if name in sys.argv else default
target=option('--target','ME1-t8b-verification-only')
commit=option('--commit',None)
lib=Path(option('--library','/mnt/v/masseffect/me1-sw2/out/wt-e3-t8b-nodrain/dist/libshadps4_videocore_sw2.a'))
expected_lib_sha=option('--library-sha','c1a5eb18d01b7c2f58b963b1a59083c9b2249d96e76b39b4addd2d84414b630e')
def sha(p):
 h=hashlib.sha256()
 with p.open('rb') as f:
  for b in iter(lambda:f.read(1048576),b''):h.update(b)
 return h.hexdigest()
if sha(lib)!=expected_lib_sha:raise SystemExit('backend library hash mismatch')
src=base/'src'
if '--recheck' not in sys.argv[2:]:
 if base.exists():raise SystemExit('output directory exists')
 src=base/'src';src.mkdir(parents=True)
 if commit:
  gitdir='/mnt/v/masseffect/me1-sw2/.git'
  if subprocess.check_output(['git','--git-dir='+gitdir,'rev-parse',commit],text=True).strip()!=commit:raise SystemExit('commit identity mismatch')
  archive=subprocess.Popen(['git','--git-dir='+gitdir,'archive',commit,'runtime','scripts','tools'],stdout=subprocess.PIPE)
  unpack=subprocess.run(['tar','-x','-C',str(src)],stdin=archive.stdout)
  archive.stdout.close()
  if unpack.returncode or archive.wait():raise SystemExit('git archive failed')
 else:
  for d in ('runtime','scripts','tools'):
   shutil.copytree(root/d,src/d,ignore=shutil.ignore_patterns('build*','__pycache__'))
 for d in ('out/lift-gen','out/pd3-gen','out/codex-imports/final'):
  shutil.copytree(old/d,src/d)
 env=dict(os.environ,DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64',TMPDIR=str(base))
 env['PATH']='/opt/devkitpro/devkitA64/bin:'+env['PATH']
 cmd=['make','-f','Makefile.runtime-lift','-j2','GFX=1','GFX_BACKEND=videocore',f'GFX_TARGET={target}','HEAP=1','NORING=1','DEFINES=-DLIFT_NOLOG -DME1_FAST_HLE=1',f'VIDEOCORE_LIB={lib}','SWITCH_CORPUS_RSP=/mnt/v/masseffect/me1-sw2/out/t1-generic-spin-switch-corpus-20261123/switch-corpus.rsp','DUMP_ME1=/mnt/v/masseffect/UP0006-CUSA19500_00-METR000000000000-A0100-V0100/ME1']
 (base/'command.json').write_text(json.dumps(cmd,indent=2))
 with (base/'build.log').open('w') as log:p=subprocess.run(cmd,cwd=src/'runtime/switch',env=env,stdout=log,stderr=subprocess.STDOUT)
 print('SWITCH_BUILD_RC',p.returncode,flush=True)
 if p.returncode:raise SystemExit(p.returncode)
nro=src/'dist'/(target+'.nro');elf=src/'runtime/switch'/(target+'.elf')
with (base/'check-nro.log').open('w') as log:p=subprocess.run([sys.executable,str(root/'scripts/check_nro.py'),str(nro)],stdout=log,stderr=subprocess.STDOUT)
if p.returncode:raise SystemExit('check_nro failed')
nm=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm','-g',str(elf)],text=True)
names=['lift_vc_init','lift_vc_register_buffers','lift_vc_submit_gfx','lift_vc_present','lift_vc_invalidate_memory','lift_vc_shutdown']
lines=[line for line in nm.splitlines() if line.split() and line.split()[-1] in names];(base/'vc-symbols.txt').write_text('\n'.join(lines)+'\n')
if len(lines)!=len(names) or any(len(line.split())!=3 or line.split()[1]!='T' for line in lines):raise SystemExit('backend symbols are not all strong')
expected=set(re.findall(r'^void (_fn_0x[0-9a-f]+)\(void\);', (src/'out/lift-gen/dispatch_gen.c').read_text(),re.M))
defined={line.split()[-1] for line in nm.splitlines() if len(line.split())==3 and line.split()[1] in ('T','t')}
missing=sorted(expected-defined)
if missing: (base/'missing-guest-symbols.txt').write_text('\n'.join(missing)+'\n');raise SystemExit(f'missing {len(missing)} dispatch functions')
patched=src/'runtime/switch'/('build-'+target)/(target+'-nx2.elf')
objdump='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objdump'
objcopy='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objcopy'
raw=base/'text.bin'
subprocess.run([objcopy,'-O','binary','--only-section=.text','--only-section=.init','--only-section=.plt','--only-section=.fini',str(patched),str(raw)],check=True)
proc=subprocess.Popen([objdump,'-D','-b','binary','-m','aarch64',str(raw)],stdout=subprocess.PIPE,text=True,errors='replace')
bad={x:0 for x in ('axflag','xaflag','cntvct_el0','gcspr_el0','tpidr2_el0')}
pattern=re.compile(r'\b(axflag|xaflag|cntvct_el0|gcspr_el0|tpidr2_el0)\b',re.I)
for line in proc.stdout:
 for match in pattern.findall(line):bad[match.lower()]+=1
if proc.wait()!=0 or any(bad.values()):raise SystemExit(f'forbidden ISA: {bad}')
(base/'result.json').write_text(json.dumps(dict(nro=str(nro),bytes=nro.stat().st_size,sha256=sha(nro),elf_sha256=sha(elf),source_commit=commit,library_sha256=sha(lib),check_nro='PASS',strong_symbols=lines,dispatch_functions=len(expected),forbidden_counts=bad),indent=2))
print('SWITCH_CHECK_PASS',flush=True)
