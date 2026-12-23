#!/usr/bin/env python3
"""Capture dependency/source/object association of the actual isolated Ninja builds."""
from pathlib import Path
import subprocess,json,hashlib,sys,shlex
T,O=map(Path,sys.argv[1:]);recipe=Path(__file__).parent
sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
lock=json.loads((recipe/'inputs.lock.json').read_text())
for p,h in lock['files'].items():assert sha(p)==h,p
rows=[];files={};missing=[]
for B in [T/'build',T/'host-build']:
 data=subprocess.check_output(['ninja','-C',str(B),'-t','deps'],text=True)
 (O/(B.name+'-deps.txt')).write_text(data)
 deps={};current=None
 for line in data.splitlines():
  if line and not line.startswith(' '):current=line.split(': #deps ')[0];deps[current]=[]
  elif line.startswith('    ') and current:deps[current].append(line.strip())
 for x in json.loads((B/'compile_commands.json').read_text()):
  args=shlex.split(x['command']);out=x.get('output') or args[args.index('-o')+1];obj=B/out
  if not obj.exists():continue
  src=(B/x['file']).resolve();names=deps.get(out,[])
  for n in [str(src),*names]:
   p=(B/n).resolve()
   if p.is_file():files[str(p)]=sha(p)
   else:missing.append(str(p))
  rows.append(dict(build=str(B),source=str(src),source_sha256=sha(src),object=str(obj),object_sha256=sha(obj),command=x['command'],dependencies=names))
 # Rust has dep-info files rather than Ninja's C/C++ depfile database.
 graph=subprocess.check_output(['ninja','-C',str(B),'-t','commands'],text=True)
 for command in graph.splitlines():
  if '--crate-type' not in command:continue
  args=shlex.split(command);outs=[x[5:] for x in args if x.startswith('link=')]
  if not outs and '-o' in args:outs=[args[args.index('-o')+1]]
  for out in outs:
   obj=B/out
   if not obj.is_file():continue
   srcs=[(B/x).resolve() for x in args if x.endswith('.rs') and (B/x).is_file()]
   depinfos=[x[9:] for x in args if x.startswith('dep-info=')]
   names=[]
   for dep in depinfos:
    f=B/dep
    if f.is_file():
     for line in f.read_text().splitlines():
      if ': ' in line:names.extend(line.split(': ',1)[1].split())
   for n in names:
    p=(B/n).resolve()
    if p.is_file():files[str(p)]=sha(p)
   rows.append(dict(build=str(B),rust=True,sources={str(p):sha(p) for p in srcs},object=str(obj),object_sha256=sha(obj),command=command,dependencies=sorted(set(names))))
(O/'rust-sysroot.json').write_text(json.dumps({str(p.relative_to(T)):sha(p) for p in (T/'source/switch2/toolchain/rust/sysroot').rglob('*') if p.is_file()},indent=2)+'\n')
(O/'compile-receipts.json').write_text(json.dumps(dict(records=rows,dependencies=files,missing=sorted(set(missing)),lock_sha256=sha(recipe/'inputs.lock.json'),recipe_sha256=sha(recipe/'rebuild.py')),indent=2)+'\n')
assert not missing,sorted(set(missing))[:10]
print('RECEIPTS',len(rows),'dependencies',len(files),'locked',len(lock['files']))

# T2602 cache contract, decoded directly from the packaged ELF member.
import struct
raw=(O/'driver/lib/libouncevk.a').read_bytes();pos=8
while pos<len(raw):
 size=int(raw[pos+48:pos+58]);body=raw[pos+60:pos+60+size]
 if body.startswith(b'\x7fELF'):break
 pos+=60+size+(size&1)
off=struct.unpack_from('<Q',body,40)[0];ent,num,strings=struct.unpack_from('<HHH',body,58)
headers=[struct.unpack_from('<IIQQQQIIQQ',body,off+i*ent) for i in range(num)]
h=headers[strings];names=body[h[4]:h[4]+h[5]];sections={names[x[0]:].split(b'\0',1)[0].decode():body[x[4]:x[4]+x[5]] for x in headers}
cache={}
for name,op in [('native_mem_sync_to_gpu',0xd50b7a20),('native_mem_sync_from_gpu',0xd50b7e20),('native_host_mem_sync_to_gpu',0xd50b7a20),('native_host_mem_sync_from_gpu',0xd50b7e20)]:
 words=[x[0] for x in struct.iter_unpack('<I',sections['.text.'+name])]
 assert any(w&0xffffffe0==op for w in words),name
 assert 0xd5033f9f in words,name
 cache[name]=dict(opcode=hex(op),dsb_sy=True)
(O/'cache-contract.json').write_text(json.dumps(cache,indent=2)+'\n')
