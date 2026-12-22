#!/usr/bin/env python3
"""T49 selected-provider control layered on an existing exact final ABI closure."""
from pathlib import Path
import argparse,hashlib,json,re,struct,subprocess,sys
import e2_abi_inventory as abi
class LinkControlError(RuntimeError): pass
def require(ok,why):
 if not ok: raise LinkControlError(why)
def elf_functions(path,wanted):
 raw=Path(path).read_bytes();require(raw[:6]==b'\x7fELF\x02\x01','ELF64_LE_REQUIRED')
 require(struct.unpack_from('<H',raw,18)[0]==183,'SWITCH_AARCH64_REQUIRED')
 off=struct.unpack_from('<Q',raw,40)[0];size,count=struct.unpack_from('<HH',raw,58)
 sections=[struct.unpack_from('<IIQQQQIIQQ',raw,off+i*size) for i in range(count)]
 tables=[s for s in sections if s[1]==2];require(len(tables)==1,'ELF_SYMTAB_REQUIRED')
 table=tables[0];strings=sections[table[6]];names=raw[strings[4]:strings[4]+strings[5]];found=[]
 for name,info,other,index,address,nbytes in struct.iter_unpack('<IBBHQQ',raw[table[4]:table[4]+table[5]]):
  if not index or index>=len(sections) or not sections[index][2]&4 or (info&15) not in (0,2,10) or not address:continue
  end=names.find(b'\0',name);require(end>=0,'INVALID_SYMBOL_STRING')
  text=names[name:end].decode('utf-8',errors='replace')
  if wanted(text):found.append({'name':text,'address':address,'size':nbytes,'binding':info>>4,'kind':info&15})
 return found

def map_ranges(text):
 require('Linker script and memory map' in text,'UNSUPPORTED_MAP_FORMAT')
 text=text.split('Linker script and memory map',1)[1];pending=None;found=[]
 for line in text.splitlines():
  m=re.match(r'^\s+(\.(?:text|init|fini|plt)(?:\.[^\s]+)?)\s*(.*)$',line)
  if m:pending=m[1];rest=m[2]
  elif pending:rest=line.strip()
  else:continue
  match=re.match(r'^(0x[0-9a-fA-F]+)\s+(0x[0-9a-fA-F]+)\s+(.+?)\s*$',rest)
  if match:
   owner=match[3]
   if re.search(r'\.o(?:\))?$',owner):
    start,size=int(match[1],16),int(match[2],16)
    if size:found.append({'section':pending,'start':start,'end':start+size,'owner':owner})
   pending=None
  elif rest:pending=None
 return found

def owner_identity(owner,cwd):
 m=re.fullmatch(r'(.+\.a)\(([^()]+)\)',owner)
 if m:return ('member',abi.resolved(m[1],cwd),m[2])
 return ('object',abi.resolved(owner,cwd),None)

def bind(symbol,ranges,catalog,cwd):
 candidates=[x for x in ranges if x['start']<=symbol['address']<x['end'] and symbol['address']+symbol['size']<=x['end']]
 keys={owner_identity(x['owner'],cwd) for x in candidates};require(len(keys)==1,'AMBIGUOUS_OR_MISSING_MAP_PROVIDER '+symbol['name'])
 key=next(iter(keys));providers=[x for x in catalog if abi.identity(x)==key];require(len(providers)==1,'UNKNOWN_OR_AMBIGUOUS_CATALOG_PROVIDER '+symbol['name'])
 row=providers[0];bounds=min(candidates,key=lambda x:x['end']-x['start'])
 return row,bounds

def control(closure,catalog,policy,require_native=False):
 closed=json.loads(Path(closure).read_text());cat=json.loads(Path(catalog).read_text())
 require(closed.get('status')=='FINAL_ABI_INPUTS_VERIFIED','FINAL_ABI_CLOSURE_REQUIRED')
 require(closed['elf']==cat['elf'] and closed['map']==cat['map'],'ABI_CATALOG_BINDING_MISMATCH')
 require(closed['providers']==len(cat['providers']),'ABI_PROVIDER_COUNT_MISMATCH')
 proof=cat.get('link_evidence',{});require(proof.get('executed_link') is True,'EXECUTED_LINK_RECEIPT_REQUIRED')
 require(proof['elf']==cat['elf'] and proof['map']==cat['map'],'LINK_RECEIPT_MISMATCH')
 for label,artifact in [('MAP',cat['map']),('RAW_ELF',cat['elf']),('FINAL_ELF',closed['final_elf'])]:
  require(abi.sha(artifact['path'])==artifact['sha256'],'ABI_'+label+'_HASH_MISMATCH')
 final=closed['final_elf'];previous=cat['elf']
 for transform in closed.get('transformations',[]):
  require(transform.get('executed_transform') and transform['input']==previous,'BROKEN_POSTLINK_CHAIN');previous=transform['output']
 require(previous=={'path':final['path'],'sha256':final['sha256']},'FINAL_ELF_NOT_BOUND_TO_RAW_LINK')
 groups=policy['groups'];required={x for g in groups for x in g.get('required',[])}
 patterns=[re.compile(g['optional_regex']) for g in groups if g.get('optional_regex')]
 symbols=elf_functions(final['path'],lambda name:name in required or any(p.search(name) for p in patterns))
 ranges=map_ranges(Path(cat['map']['path']).read_text());results=[];missing=[];hash_cache={};archive_cache={};bindings={}
 for group in groups:
  selected=[];group_missing=[]
  for name in group.get('required',[]):
   matches=[x for x in symbols if x['name']==name];require(len(matches)<=1,'AMBIGUOUS_ELF_SYMBOL '+name)
   if not matches:group_missing.append(name)
  if group_missing and not group.get('native_only'):raise LinkControlError('MISSING_REQUIRED_SYMBOL '+','.join(group_missing))
  missing+=group_missing
  for symbol in symbols:
   mandatory=symbol['name'] in group.get('required',[])
   if not mandatory and not (group.get('optional_regex') and re.search(group['optional_regex'],symbol['name'])):continue
   row,bounds=bind(symbol,ranges,cat['providers'],cat['cwd']);key=abi.identity(row)
   provider_name=row.get('member',Path(row['path']).name)
   if group.get('provider'):require(provider_name in group['provider'],'PROVIDER_MISMATCH '+symbol['name']+' '+provider_name)
   if group.get('strong') or (mandatory and group.get('strong_required_only')):require(symbol['binding']==1,'NON_STRONG_SYMBOL '+symbol['name'])
   require(symbol['kind']==2 or (symbol['kind']==0 and mandatory and group.get('allow_notype_required')),'INDIRECT_IFUNC_OR_NOTYPE_NOT_PROVEN '+symbol['name'])
   if key not in hash_cache:
    if row['kind']=='member':
     if row['path'] not in archive_cache:archive_cache[row['path']]={'members':{x['member']:x for x in abi.archive(row['path'])},'sha256':abi.sha(row['path'])}
     archive=archive_cache[row['path']];inventory=archive['members'];require(row['member'] in inventory,'MEMBER_MISSING '+provider_name)
     # archive() rejects duplicate member names; hash the actual extracted member.
     actual=inventory[row['member']]['sha256']
     require(archive['sha256']==row['archive_sha256'],'ARCHIVE_HASH_MISMATCH '+row['path'])
    else:actual=abi.sha(row['path'])
    require(actual==row['sha256'],'SELECTED_PROVIDER_HASH_MISMATCH '+provider_name);hash_cache[key]=actual
   evidence={**symbol,'provider':{k:row[k] for k in ['kind','path','member','sha256'] if k in row},'map_section':bounds['section'],'map_range':[bounds['start'],bounds['end']],'strong_global':symbol['binding']==1,'function_size_known':symbol['size']>0}
   selected.append(evidence);bindings[symbol['name']]=(symbol,bounds)
  results.append({'group':group['name'],'selected':selected,'missing':group_missing,'scope':group.get('scope')})
 # Exact ELF call edges for callback and real reservation helper/provider linkage.
 edges={}
 for name in ['call_guest_cb','lift_guest_store_acquire','lift_guest_store_release']:
  if name not in bindings:continue
  sym,bounds=bindings[name];stop=sym['address']+sym['size'] if sym['size'] else bounds['end']
  asm=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objdump','-d','--start-address='+hex(sym['address']),'--stop-address='+hex(stop),final['path']],text=True)
  edges[name]={'scope':'exact function' if sym['size'] else 'containing input section upper bound (ELF symbol size=0)','start':sym['address'],'stop':stop,'targets':sorted(set(re.findall(r'\b(?:bl|b)\s+[^\n<]*<([^>]+)>',asm))),'disassembly':asm}
 def calls(name,pattern):return any(re.fullmatch(pattern,x) for x in edges.get(name,{}).get('targets',[]))
 lease={'callback_calls_generated_store_thunk':calls('call_guest_cb',r'_+lift_guest_store_[0-9a-f]+(?:_veneer)?'),
        'acquire_calls_write_provider':calls('lift_guest_store_acquire',r'_*lift_vc_memory_write_acquire(?:_veneer)?'),
        'release_calls_write_provider':calls('lift_guest_store_release',r'_*lift_vc_memory_write_release(?:_veneer)?')}
 if require_native:
  require(not missing,'NATIVE_RESERVATION_SYMBOLS_MISSING '+','.join(missing))
  require(all(lease.values()),'NATIVE_RESERVATION_CALL_EDGE_MISSING')
 return {'status':'PASS_SELECTED_PROVIDER_LINK_CONTROL','profile':'native-link-only' if require_native else 'available-link-inventory-only',
  'identity':{'closure':str(Path(closure).resolve()),'closure_sha256':abi.sha(closure),'catalog':str(Path(catalog).resolve()),'catalog_sha256':abi.sha(catalog),'build_id':closed['build_id'],'elf':final,'map':cat['map'],'raw_elf':cat['elf']},
  'groups':results,'reservation_links':lease,'call_edges':edges,'native_composition':'BLOCKED_PENDING_REVIEWED_T40_T44_T46_CUT',
  'missing_native_symbols':missing,'blocked_dependencies':policy['blocked_dependencies'],'scope':policy['scope'],
  'abi_reuse_scope':'Consumes pinned executed-link/postlink closure; rechecks selected providers and exact ELF/map identities. Does not rerun all compile/header receipts or certify writer coverage.'}

def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--closure',required=True);p.add_argument('--catalog',required=True);p.add_argument('--policy',required=True);p.add_argument('--out',required=True);p.add_argument('--require-native',action='store_true');a=p.parse_args()
 try:result=control(a.closure,a.catalog,json.loads(Path(a.policy).read_text()),a.require_native)
 except (LinkControlError,abi.AbiError,OSError,ValueError,KeyError,struct.error,subprocess.CalledProcessError) as error:
  Path(a.out).parent.mkdir(parents=True,exist_ok=True);Path(a.out).write_text(json.dumps({'status':'REJECTED','reason':str(error)},indent=2)+'\n');print('LINK_CONTROL_REJECTED',str(error));return 1
 Path(a.out).parent.mkdir(parents=True,exist_ok=True);Path(a.out).write_text(json.dumps(result,indent=2)+'\n');print(result['status'],result['profile'],result['native_composition']);return 0
if __name__=='__main__':raise SystemExit(main())
