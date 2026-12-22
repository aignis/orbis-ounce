"""Disassemble every archive member; inventory hardware TLS and Switch2-forbidden ops."""
from pathlib import Path
import sys,subprocess,re,json,collections,hashlib
archive=Path(sys.argv[1]);out=Path(sys.argv[2]);out.parent.mkdir(parents=True,exist_ok=True)
cc='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-';base=Path.home()/'e3-t8-videocore-20261123'
providers=collections.defaultdict(list)
for lib in (base/'glslang').rglob('*.a'):
 for m in subprocess.run([cc+'ar','t',str(lib)],capture_output=True,text=True,check=True).stdout.splitlines():providers[m].append(str(lib))
for folder in ['objects','support','adapter-build']:
 for p in (base/folder).glob('*.o'):providers[p.name].append(str(p))
disassembler='/usr/bin/llvm-objdump-19' if Path('/usr/bin/llvm-objdump-19').exists() else cc+'objdump'
proc=subprocess.Popen([disassembler,'-d',str(archive)],stdout=subprocess.PIPE,text=True);member='';owner='';tls=[];bad=[];members=[]
for line in proc.stdout:
 line=line.lower() if 'mrs' in line or 'msr' in line else line
 m=re.match(r'^(.+):\s+file format ',line) if 'file format' in line else None
 if m:member=m[1].rsplit('(',1)[-1].removesuffix(')');members.append(member)
 m=re.match(r'^[0-9a-f]+ <(.+)>:',line) if '>:' in line else None
 if m:owner=m[1]
 if 'tpidr_el0' in line and re.search(r'\bmrs\s+\w+,\s*tpidr_el0\b',line):tls.append(dict(member=member,function=owner,instruction=line.strip(),provenance=providers[member]))
 if any(x in line for x in ['axflag','xaflag','cntvct_el0','gcspr_el0','tpidr2_el0']) and re.search(r'\b(axflag|xaflag|cntvct_el0|gcspr_el0|tpidr2_el0)\b',line):bad.append(dict(member=member,function=owner,instruction=line.strip()))
assert proc.wait()==0
result=dict(disassembler=disassembler,archive=str(archive),bytes=archive.stat().st_size,sha256=hashlib.sha256(archive.read_bytes()).hexdigest(),member_count=len(members),hardware_tls_count=len(tls),hardware_tls_by_member=dict(collections.Counter(t['member'] for t in tls)),hardware_tls=tls,forbidden_count=len(bad),forbidden=bad)
out.write_text(json.dumps(result,indent=2));print(json.dumps({k:v for k,v in result.items() if k not in ['hardware_tls','forbidden']},indent=2))
if '--require-clean' in sys.argv:assert not tls and not bad
