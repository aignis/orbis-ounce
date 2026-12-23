"""Rebuild only unwind-dw2.o; never install or modify toolchain libraries.
Usage: python3 build.py NEW_BUILD_DIR [--tarball /path/gcc-15.2.0.tar.xz]
The GCC tarball, devkitPro patch and installed archive hashes are pinned below.
No compiler or other libgcc member is built. Generated target headers are
minimal equivalents of GCC libgcc make rules; exact baseline code is checked.
"""
import argparse,hashlib,json,shutil,subprocess,tarfile,urllib.request,re
from pathlib import Path
HERE=Path(__file__).resolve().parent
TC=Path('/opt/devkitpro/devkitA64')
LIB=TC/'lib/gcc/aarch64-none-elf/15.2.0/pic/libgcc.a'
EXPECTED='0e3e6fcb85dc96548fc6421f0b756c7b55776c360300e83795e6280b3475f2db'
TAR_SHA='438fd996826b0c82485a29da03a72d71d6e3541a83ec702df4271f6fe025d24e'
PATCH_SHA='0e1897cb98948c40513a6288ce65adc6c201986c69535daf18bda91b7b726034'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def tool(n):return str(TC/'bin'/('aarch64-none-elf-'+n))
def run(cmd,cwd=None,stdin=None):
 r=subprocess.run([str(x) for x in cmd],cwd=cwd,input=stdin,capture_output=True)
 if r.returncode:raise RuntimeError(r.stderr.decode(errors='replace')+r.stdout.decode(errors='replace'))
 return r.stdout
def sections(p):
 t=run([tool('objdump'),'-d',p]).decode()
 return dict(part.split(':\n',1) for part in t.split('Disassembly of section ')[1:])
def members(p):
 b=p.read_bytes();assert b[:8]==b'!<arch>\n';at=8;rows=[]
 while at<len(b):
  h=b[at:at+60];assert h[58:60]==b'`\n';n=int(h[48:58]);name=h[:16].decode().strip()
  if name not in ['/','/SYM64/']:rows.append((name,hashlib.sha256(b[at+60:at+60+n]).hexdigest()))
  at+=60+n+(n%2)
 assert at==len(b);return rows
if __name__=='__main__':
 a=argparse.ArgumentParser();a.add_argument('output',type=Path);a.add_argument('--tarball',type=Path);args=a.parse_args()
 out=args.output.resolve();out.mkdir(parents=True,exist_ok=False)
 assert sha(LIB)==EXPECTED,'Unexpected installed archive'
 assert sha(HERE/'gcc-15.2.0-7.patch')==PATCH_SHA
 archive=args.tarball or out/'gcc-15.2.0.tar.xz'
 if not archive.exists():urllib.request.urlretrieve('https://ftp.gnu.org/gnu/gcc/gcc-15.2.0/gcc-15.2.0.tar.xz',archive)
 assert sha(archive)==TAR_SHA
 with tarfile.open(archive) as tar:tar.extractall(out,filter='data')
 src=out/'gcc-15.2.0'
 (out/'devkitpro-patch.log').write_bytes(run(['patch','-p1'],cwd=src,stdin=(HERE/'gcc-15.2.0-7.patch').read_bytes()))
 obj=out/'obj';obj.mkdir()
 (obj/'tconfig.h').write_text('#define USED_FOR_TARGET 1\n#include "auto-host.h"\n')
 (obj/'libgcc_tm.h').write_text('#include "config/aarch64/value-unwind.h"\n')
 for dst,target in [('unwind.h','unwind-generic.h'),('md-unwind-def.h','config/aarch64/aarch64-unwind-def.h'),('md-unwind-support.h','config/aarch64/aarch64-unwind.h'),('gthr-default.h','gthr-posix.h')]:
  (obj/dst).symlink_to(src/'libgcc'/target)
 plugin=TC/'lib/gcc/aarch64-none-elf/15.2.0/plugin/include'
 cmd=[tool('gcc'),'-DHIDE_EXPORTS','-fvisibility=hidden','-O2','-g','-fPIC','-ffunction-sections','-fdata-sections','-DIN_GCC','-DIN_LIBGCC2','-fbuilding-libgcc','-fno-stack-protector','-fexceptions']
 cmd+=['-I'+str(d) for d in [obj,src/'libgcc',src/'gcc',src/'include',plugin]]
 cmd+=['-c',str(src/'libgcc/unwind-dw2.c'),'-o',str(obj/'unwind-dw2.o')]
 run(cmd);shutil.copy2(obj/'unwind-dw2.o',out/'baseline.o')
 (out/'original.o').write_bytes(run([tool('ar'),'p',LIB,'unwind-dw2.o']))
 assert sections(out/'original.o')==sections(out/'baseline.o'),'Baseline executable sections mismatch'
 (out/'nosve-patch.log').write_bytes(run(['patch','-p1'],cwd=src,stdin=(HERE/'nosve.patch').read_bytes()))
 run(cmd);shutil.copy2(obj/'unwind-dw2.o',out/'unwind-dw2.o')
 lib=out/'libgcc.a';shutil.copy2(LIB,lib);run([tool('ar'),'r',lib,out/'unwind-dw2.o'])
 before=members(LIB);after=members(lib);assert [n for n,h in before]==[n for n,h in after]
 changes=[a[0] for a,b in zip(before,after) if a!=b];assert changes==['unwind-dw2.o/'],changes
 assert run([tool('ar'),'p',lib,'unwind-dw2.o'])==(out/'unwind-dw2.o').read_bytes()
 # Every executable section is disassembled, with no symbol or address filter.
 d=run(['/usr/bin/llvm-objdump-19','-d',out/'unwind-dw2.o']).decode();(out/'isa.dis').write_text(d)
 forbidden=re.findall(r'\b(?:cntd|smstop|smstart|addsvl|axflag|xaflag|tpidr2_el0|tpidr_el0|cntvct_el0)\b',d.lower())
 assert not forbidden,forbidden
 # GCC retains two inherited GCS reads, both behind CHKFEAT. Check their
 # entire function bodies remain identical to the installed baseline.
 guarded=[]
 before_code=sections(out/'original.o');after_code=sections(out/'unwind-dw2.o')
 for name in ['.text._Unwind_RaiseException_Phase2','.text._Unwind_ForcedUnwind_Phase2']:
  assert before_code[name]==after_code[name],name
  body=after_code[name]
  assert 'd2800030' in body and 'd503251f' in body and 'cbnz\tx16' in body and 'd53b2521' in body
  guarded.append(dict(section=name,unchanged_from_installed=True,guard='mov x16,1; chkfeat x16; cbnz x16 skips GCSPR_EL0'))
 assert d.lower().count('gcspr_el0')==2
 assert sha(LIB)==EXPECTED
 report=dict(installed_sha256=EXPECTED,source_sha256=TAR_SHA,devkitpro_patch_sha256=PATCH_SHA,baseline_executable_sections_identical=True,member_count=sum(n!="//" for n,h in before),archive_name_table_unchanged=True,changed_members=changes,unchanged_members=sum(n!="//" for n,h in before)-1,private_sha256=sha(lib),object_sha256=sha(out/'unwind-dw2.o'),isa_forbidden=forbidden,isa_inherited_guarded_gcs=guarded,decoded_words=len(re.findall(r'^\s*[0-9a-f]+:\s+[0-9a-f]{8}\s',d,re.M)),sections=list(sections(out/'unwind-dw2.o')),compile=cmd)
 (out/'receipt.json').write_text(json.dumps(report,indent=2)+'\n');(out/'members.json').write_text(json.dumps(dict(before=before,after=after),indent=2))
 print(json.dumps({k:v for k,v in report.items() if k not in ['compile','sections']}))
