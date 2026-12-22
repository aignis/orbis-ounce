"""Exact ELF CPU ABI section guard; untagged or mismatched corpus objects are rejected."""
import struct
from pathlib import Path
ABI_ID=b'ME1CPU2:NZCV_OF:PF_AF_DF_HOST:X87_F64:MMX_SEPARATE:MXCSR_RC_FTZ:CTX832'

def tags(path):
 b=Path(path).read_bytes()
 if len(b)<64 or b[:6]!=b'\x7fELF\x02\x01':raise ValueError('CPU ABI requires ELF64 LE '+str(path))
 if struct.unpack_from('<HH',b,16)!=(1,183):raise ValueError('CPU ABI requires AArch64 ET_REL '+str(path))
 offset=struct.unpack_from('<Q',b,40)[0];size,count,index=struct.unpack_from('<HHH',b,58)
 if size!=64 or not count or index>=count or offset+count*size>len(b):raise ValueError('invalid ELF section table '+str(path))
 sections=[struct.unpack_from('<IIQQQQIIQQ',b,offset+i*64) for i in range(count)]
 def data(s):
  off,n=s[4:6]
  if off+n>len(b):raise ValueError('truncated ELF section '+str(path))
  return b[off:off+n]
 names=data(sections[index]);found=[]
 for section in sections:
  if section[0]>=len(names):raise ValueError('invalid section name '+str(path))
  if names[section[0]:].split(b'\0',1)[0]==b'.me1.cpuabi':found+=data(section).rstrip(b'\0').split(b'\0')
 return found

def require(paths):
 report={}
 for p in paths:
  actual=tags(p)
  if not actual or any(t!=ABI_ID for t in actual):raise ValueError('incompatible CPU ABI '+str(p)+' tags='+repr(actual))
  report[str(p)]=[t.decode() for t in actual]
 return report

if __name__=='__main__':
 import argparse,sys
 p=argparse.ArgumentParser();p.add_argument('--rsp',type=Path);p.add_argument('--objects',nargs='*',type=Path,default=[]);p.add_argument('--runtime',nargs='+',type=Path,required=True);a=p.parse_args()
 try:
  objects=a.objects
  if a.rsp:
   from link_verify import parse_rsp
   objects += [Path(x) for x in parse_rsp(a.rsp)]
  if not objects:raise ValueError('empty CPU corpus')
  report=require(objects+a.runtime);print('CPU_ABI_PASS objects='+str(len(report)))
 except (ValueError,OSError,struct.error) as e:print('CPU_ABI_FAIL:',e,file=sys.stderr);sys.exit(1)
