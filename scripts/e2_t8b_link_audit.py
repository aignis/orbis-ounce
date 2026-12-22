#!/usr/bin/env python3
"""Compare failed no-GC and completed GC link maps and audit live ELF tables."""
import hashlib,json,re,struct,subprocess,sys
from pathlib import Path
nogc,gc=map(Path,sys.argv[1:3]);out=Path(sys.argv[3]);target='ME1-t8b-verification-only'
def mp(d):return d/'src/runtime/switch'/('build-'+target)/(target+'.map')
def init_map(d):
 text=mp(d).read_text(errors='replace');m=re.search(r'^\.init_array\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s*$',text,re.M)
 if not m:raise RuntimeError('missing init_array output section')
 part=text[m.end():text.index('\n.fini_array',m.end())];entries=[]
 for line in part.splitlines():
  x=re.search(r'\b0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)',line)
  if x:entries.append((int(x.group(1),16)-int(m.group(1),16),int(x.group(2),16),Path(x.group(3)).name))
 return int(m.group(2),16),entries
ns,ne=init_map(nogc);gs,ge=init_map(gc)
if (ns,ne)!=(gs,ge):
 out.write_text(json.dumps(dict(no_gc_size=ns,gc_size=gs,no_gc=ne,gc=ge),indent=2));raise SystemExit('init_array contributions differ')
log=(nogc/'build.log').read_text(errors='replace');errors=[]
for line in log.splitlines():
 if 'undefined reference to ' not in line:continue
 symbol=re.search(r"undefined reference to [`‘]([^'’]+)['’]",line);section=re.search(r'\((\.text[^+)]*)\+',line)
 errors.append(dict(symbol=symbol.group(1) if symbol else None,section=section.group(1) if section else None,line=line))
if not errors:raise SystemExit('no missing symbols found in no-GC build log')
gcmap=mp(gc).read_text(errors='replace')
if 'lift_job_memory.o' in gcmap or '__wrap_malloc' in gcmap:raise SystemExit('MEMTRACE wrappers unexpectedly linked')
discarded=gcmap.split('Discarded input sections',1)[1].split('Memory Configuration',1)[0]
sections=sorted({e['section'] for e in errors if e['section']})
not_discarded=[section for section in sections if section not in discarded]
if not_discarded:raise SystemExit(f'undefined-reference sections not found in GC discard list: {not_discarded}')
elf=gc/'src/runtime/switch'/(target+'.elf');nm=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm','-g','-S',str(elf)],text=True)
symbols={}
for line in nm.splitlines():
 x=line.split()
 if len(x)>=3 and x[-1].startswith('_fn_0x'):symbols[x[-1]]=int(x[0],16)
 if x and x[-1] in ('recomp_dispatch_rows','__ounce_platform'):symbols[x[-1]]=int(x[0],16)
if symbols.get('__ounce_platform')!=2:raise SystemExit('wrong __ounce_platform')
src=(gc/'src/out/lift-gen/dispatch_gen.c').read_text();rows=[(int(a,16),n) for a,n in re.findall(r'\{\s*(0x[0-9a-f]+)ull,\s*\(void \(\*\)\(void\)\)(_fn_0x[0-9a-f]+)\s*\}',src)]
if len(rows)!=75320 or len(set(n for _,n in rows))!=75320:raise SystemExit('dispatch source count mismatch')
data=elf.read_bytes();phoff=struct.unpack_from('<Q',data,32)[0];phentsize,phnum=struct.unpack_from('<HH',data,54);loads=[]
for i in range(phnum):
 typ,flags,off,vaddr,paddr,filesz,memsz,align=struct.unpack_from('<IIQQQQQQ',data,phoff+i*phentsize)
 if typ==1:loads.append((vaddr,vaddr+filesz,off,flags))
def fileoff(addr,size):
 for a,b,o,f in loads:
  if a<=addr and addr+size<=b:return o+addr-a
 raise RuntimeError('address outside file-backed LOAD')
addr=symbols['recomp_dispatch_rows'];off=fileoff(addr,len(rows)*16)
for i,(guest,name) in enumerate(rows):
 actual_guest,actual_fn=struct.unpack_from('<QQ',data,off+16*i)
 if (actual_guest,actual_fn)!=(guest,symbols.get(name)):raise SystemExit(f'dispatch mismatch {i} {name}')
initaddr=next(int(x,16) for x in re.findall(r'^\.init_array\s+0x([0-9a-f]+)',mp(gc).read_text(errors='replace'),re.M));initoff=fileoff(initaddr,gs)
ptrs=struct.unpack_from('<'+'Q'*(gs//8),data,initoff)
exec_loads=[(a,b) for a,b,o,f in loads if f&1]
if any(not any(a<=p<b for a,b in exec_loads) for p in ptrs):raise SystemExit('init pointer outside executable LOAD')
nro=gc/'src/dist'/(target+'.nro');has_oun=b'OUN0'+struct.pack('<I',2) in nro.read_bytes()
if not has_oun:raise SystemExit('missing OUN0 platform 2')
res=dict(no_gc_failures=errors,unique_undefined=sorted({x['symbol'] for x in errors if x['symbol']}),failed_sections=sections,failed_sections_in_gc_discard_list=True,memtrace_objects_and_wrappers_absent=True,init_array_bytes=gs,init_array_entries=len(ptrs),init_inputs=ge,init_inputs_match_no_gc=True,init_pointer_targets_executable=True,ounce_platform=2,oun0_platform2=True,dispatch_rows=len(rows),dispatch_entries_match_generated_addresses=True,dispatch_table_sha256=hashlib.sha256(data[off:off+len(rows)*16]).hexdigest())
out.write_text(json.dumps(res,indent=2)+'\n');print('LINK_AUDIT_PASS',len(errors),len(res['unique_undefined']),len(ptrs),len(rows))
