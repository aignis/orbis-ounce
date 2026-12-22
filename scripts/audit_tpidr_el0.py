#!/usr/bin/env python3
"""Audit hardware TLS reads in an NRO, then map each hit to the matching ELF."""
import argparse, hashlib, json, re, struct, subprocess
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--nro',type=Path,required=True);p.add_argument('--elf',type=Path,required=True);p.add_argument('--map',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
data=a.nro.read_bytes();elf=a.elf.read_bytes()
if data[0x10:0x14]!=b'NRO0' or elf[:4]!=b'\x7fELF':raise SystemExit('invalid inputs')
off,size=struct.unpack_from('<II',data,0x20);phoff=struct.unpack_from('<Q',elf,32)[0];phentsize,phnum=struct.unpack_from('<HH',elf,54)
segments=[struct.unpack_from('<IIQQQQQQ',elf,phoff+i*phentsize) for i in range(phnum)]
loads=[s for s in segments if s[0]==1 and s[1]&1 and s[3]==off]
if len(loads)!=1:raise SystemExit('executable ELF LOAD does not match NRO offset')
seg=loads[0];fileoff,filesz=seg[2],seg[5]
if filesz>size or data[off+0x80:off+filesz]!=elf[fileoff+0x80:fileoff+filesz]:raise SystemExit('NRO and ELF executable bytes differ')
matches=[(off+i*4,w) for i,(w,) in enumerate(struct.iter_unpack('<I',memoryview(data)[off:off+size])) if (w&0xffffffe0)==0xd53bd040]
linkmap=a.map.read_text(errors='replace');objdump='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objdump';hits=[]
for addr,word in matches:
 dis=subprocess.check_output([objdump,'-d',f'--start-address={addr:#x}',f'--stop-address={addr+4:#x}',str(a.elf)],text=True)
 label=re.search(r'^([0-9a-f]+) <([^>]+)>:',dis,re.M)
 if not label or not re.search(r'\bmrs\s+x\d+,\s*tpidr_el0\b',dis):raise SystemExit(f'objdump did not identify hit {addr:#x}')
 name=label.group(2).split('+',1)[0]
 m=re.search(r'^\s+\.text\.'+re.escape(name)+r'\s*\n\s+0x[0-9a-f]+\s+0x[0-9a-f]+\s+(.+)$',linkmap,re.M)
 if not m:raise SystemExit(f'missing section provenance for {name}')
 hits.append(dict(address=f'{addr:#x}',word=f'{word:#010x}',symbol=name,object=m.group(1).strip(),objdump=dis.strip()))
out=dict(nro=str(a.nro),nro_sha256=hashlib.sha256(data).hexdigest(),elf=str(a.elf),elf_sha256=hashlib.sha256(elf).hexdigest(),map=str(a.map),text_offset=off,text_size=size,elf_executable_bytes_match=True,count=len(hits),hits=hits)
a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps(out,indent=2)+'\n');print(a.nro.name,'TPIDR_EL0_READS',len(hits))
