"""Compile only rewritten chunks with the sealed corpus compiler; record provenance."""
import argparse, hashlib, json, subprocess
from pathlib import Path
p=argparse.ArgumentParser(); p.add_argument('directory',type=Path); a=p.parse_args()
compiler=Path('C:/Program Files/LLVM/bin/clang.exe')
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
m=json.loads((a.directory/'manifest.json').read_text())
expected=json.loads(Path('V:/masseffect/me1-sw2/out/jump-table-recovery/regeneration.json').read_text())['compiler_sha256']
assert sha(compiler)==expected
m['compiler_sha256']=expected
for r in m['files']:
 source=a.directory/(r['chunk']+'.s'); obj=source.with_suffix('.o')
 subprocess.run([str(compiler),'--target=aarch64-none-elf','-mcpu=cortex-a78c+crypto','-c',str(source),'-o',str(obj)],check=True)
 r['object_sha256']=sha(obj)
(a.directory/'manifest.json').write_text(json.dumps(m,indent=2)+'\n')
print('compiled',m['chunks'])
