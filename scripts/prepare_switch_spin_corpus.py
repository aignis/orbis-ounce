"""Stage console counter variants from effective ABI2 inputs without changing QEMU objects."""
import argparse,hashlib,json,re,subprocess,sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from macho_asm_to_elf import convert_line
p=argparse.ArgumentParser(description=__doc__);p.add_argument('qemu_result',type=Path);p.add_argument('out',type=Path);a=p.parse_args()
a.out.mkdir(exist_ok=False,parents=True);r=json.loads(a.qemu_result.read_text());compiler=Path('C:/Program Files/LLVM/bin/clang.exe')
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
rows=[];variants=[]
for entry in r['cpu_inputs']:
 obj=Path(entry['path'].replace('/mnt/v/','V:/'));assert sha(obj)==entry['sha256']
 source=obj.with_suffix('.s')
 if source.exists():
  raw=source.read_text(encoding='utf-8-sig');lines=raw.splitlines(keepends=True)
  selected=[i for i,s in enumerate(lines) if re.match(r'^\s*mrs\s+x\d+,\s*cntvct_el0\b',s,re.I)]
  if selected:
   original=a.out/(obj.stem+'-original.o')
   def compile(src,dst):subprocess.run([str(compiler),'--target=aarch64-none-elf','-mcpu=cortex-a78c+crypto','-c',str(src),'-o',str(dst)],check=True)
   compile(source,original);assert sha(original)==sha(obj)
   for i in selected:lines[i]=convert_line(lines[i].rstrip('\r\n'))+'\n'
   dest=a.out/source.name;dest.write_text(''.join(lines),encoding='utf-8',newline='\n');patched=dest.with_suffix('.o');compile(dest,patched)
   old,new=obj.read_bytes(),patched.read_bytes();assert len(old)==len(new)
   delta=[i for i,(x,y) in enumerate(zip(old,new)) if x!=y]
   assert len(delta)==len(selected) and all(old[i]&0xe0==0x40 and new[i]==old[i]-0x20 for i in delta)
   variants.append(dict(original=str(obj),original_sha256=sha(obj),object=str(patched),sha256=sha(patched),counter_reads=len(selected),changed_bytes=delta,source_sha256=sha(source)))
   obj=patched
 rows.append(dict(path=str(obj),sha256=sha(obj)))
(a.out/'switch-corpus.rsp').write_text('\n'.join('"'+x['path'].replace('\\','/').replace('V:/','/mnt/v/')+'"' for x in rows)+'\n')
(a.out/'manifest.json').write_text(json.dumps(dict(compiler_sha256=sha(compiler),conversion='tools/macho_asm_to_elf.py:convert_line',variants=variants,cpu_inputs=rows),indent=2)+'\n')
print('console counter variants',len(variants),'objects',len(rows))
