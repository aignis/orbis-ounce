"""Verify selected rewritten function and runtime helpers in the actual linked ELF."""
import argparse,hashlib,json,struct
from pathlib import Path

def elf(path):
 b=path.read_bytes();off=struct.unpack_from('<Q',b,40)[0]; n=struct.unpack_from('<H',b,60)[0]
 sec=[struct.unpack_from('<IIQQQQIIQQ',b,off+64*i) for i in range(n)]
 def data(s):return b[s[4]:s[4]+s[5]]
 syms={}; tables={}
 for index,s in enumerate(sec):
  if s[1]!=2:continue
  names=data(sec[s[6]]); table=[]; symraw=data(s)
  for pos in range(0,s[5],24):
   name,info,other,idx,value,size=struct.unpack_from('<IBBHQQ',symraw,pos)
   name=names[name:names.find(b'\0',name)].decode(); entry=(idx,value,size)
   table.append((name,entry));syms[name]=entry
  tables[index]=table
 return b,sec,syms,tables

def verify(obj,exe,name):
 ob,os,sy,tab=elf(obj); eb,es,ey,_=elf(exe)
 section,value,size=sy[name]; destsec,dest,_=ey[name]
 size=size or os[section][5]-value
 expected=bytearray(ob[os[section][4]+value:os[section][4]+value+size])
 actual=bytearray(eb[es[destsec][4]+dest-es[destsec][3]:es[destsec][4]+dest-es[destsec][3]+size])
 branches=0;masked=0
 for r in os:
  if r[1]!=4 or r[7]!=section:continue
  for pos in range(r[4],r[4]+r[5],24):
   offset,info,addend=struct.unpack_from('<QQq',ob,pos)
   if not value<=offset<value+size:continue
   kind=info&0xffffffff; target,_=tab[r[6]][info>>32]
   i=offset-value
   if kind in (282,283) and target in ey:
    instruction=struct.unpack_from('<I',actual,i)[0];imm=instruction&0x3ffffff
    if imm&0x2000000:imm-=0x4000000
    assert dest+i+imm*4==ey[target][1]+addend,(name,target)
    branches+=1
   expected[i:i+4]=b'\0'*4;actual[i:i+4]=b'\0'*4;masked+=1
 assert expected==actual,name+' linked body differs'
 return dict(symbol=name,bytes=size,relocations_masked=masked,branch_targets_verified=branches,masked_sha256=hashlib.sha256(actual).hexdigest(),object_sha256=hashlib.sha256(ob).hexdigest())

p=argparse.ArgumentParser(description=__doc__);p.add_argument('run',type=Path);p.add_argument('policy',type=Path);a=p.parse_args()
exe=a.run/'build/lift-host'
proof=[verify(a.policy/'code_135.o',exe,'_fn_0x6a2870'),verify(a.run/'build/lift_spin_yield.o',exe,'lift_spin_yield_asm'),verify(a.run/'build/lift_threads.o',exe,'lift_spin_yield_c')]
(a.run/'linked-policy-proof.json').write_text(json.dumps(dict(status='PASS',elf_sha256=hashlib.sha256(exe.read_bytes()).hexdigest(),functions=proof),indent=2)+'\n')
print('linked-policy bodies and branch targets PASS')
