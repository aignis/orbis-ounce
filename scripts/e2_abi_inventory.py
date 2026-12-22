#!/usr/bin/env python3
"""Fail-closed candidate ABI inventory and compile receipts (no renderer policy)."""
from __future__ import annotations
import argparse,collections,hashlib,json,re,shlex,struct,subprocess,sys,tempfile
from pathlib import Path
class AbiError(RuntimeError):pass
def require(value,message):
 if not value:raise AbiError(message)
def sha(path):
 h=hashlib.sha256()
 with Path(path).open('rb') as stream:
  for block in iter(lambda:stream.read(1024*1024),b''):h.update(block)
 return h.hexdigest()
def save(path,data):Path(path).write_text(json.dumps(data,indent=2,sort_keys=True)+'\n')
def resolved(path,cwd):return str((Path(cwd)/path).resolve())
def invoke(command,cwd):
 p=subprocess.run(command,cwd=cwd,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
 require(p.returncode==0,'COMMAND_FAILED '+shlex.join(command)+'\n'+p.stderr[-3000:]);return p.stdout

def archive(path):
 """Enumerate regular GNU/BSD ar bytes; never choose a duplicate member by name."""
 result=[];names=collections.Counter();table=b''
 with Path(path).open('rb') as stream:
  require(stream.read(8)==b'!<arch>\n','UNSUPPORTED_OR_THIN_ARCHIVE '+str(path))
  while True:
   header=stream.read(60)
   if not header:break
   require(len(header)==60 and header[58:]==b'`\n','BAD_AR_HEADER '+str(path))
   try:size=int(header[48:58]);token=header[:16].decode('ascii').strip()
   except (ValueError,UnicodeError) as error:raise AbiError('BAD_AR_METADATA '+str(path)) from error
   require(size>=0,'BAD_AR_SIZE');offset=stream.tell();data=stream.read(size)
   require(len(data)==size,'TRUNCATED_AR_MEMBER '+str(path))
   if size&1:require(len(stream.read(1))==1,'TRUNCATED_AR_PADDING')
   if token=='//':table=data;continue
   if token in ['/', '/SYM64/'] or token.startswith('__.SYMDEF'):continue
   if token.startswith('#1/'):
    n=int(token[3:]);require(n<=len(data),'BAD_BSD_NAME');name=data[:n].decode().rstrip('\0');data=data[n:];offset+=n
   elif token.startswith('/'):
    require(token[1:].isdigit(),'UNKNOWN_AR_NAME '+token);n=int(token[1:]);require(n<len(table),'BAD_AR_LONG_OFFSET');end=table.find(b'\n',n);require(end>=0,'BAD_AR_LONG_NAME');name=table[n:end].decode().rstrip('/')
   else:name=token.rstrip('/')
   require(name and not any(c in name for c in '()\n\r'),'UNSUPPORTED_AR_NAME '+name)
   names[name]+=1;require(names[name]==1,'AMBIGUOUS_ARCHIVE_MEMBER '+str(path)+'('+name+')')
   result.append({'member':name,'offset':offset,'size':len(data),'sha256':hashlib.sha256(data).hexdigest()})
 return result

def map_inputs(text,cwd):
 objects=set();archives=collections.defaultdict(set)
 for a,m in re.findall(r'([^\s()]+\.a)\(([^()\n]+)\)',text):archives[resolved(a,cwd)].add(m)
 for path in re.findall(r'^LOAD\s+(\S+)\s*$',text,re.M):
  if path.endswith('.o'):objects.add(resolved(path,cwd))
  elif path.endswith('.a'):archives[resolved(path,cwd)]
 # Also inventory explicitly described input sections, including discarded ones.
 for path in re.findall(r'(?<![\w./])([^\s()]+\.o)(?=\s|$)',text):
  # Linker-script selectors such as *crtbegin?.o are not input objects.
  if not any(c in path for c in '*?[]'):objects.add(resolved(path,cwd))
 return sorted(objects),dict(sorted(archives.items()))

def tls_addresses(elf,nm,policy=None):
 # ELF TLS symbols use offsets; GNU maps show virtual addresses. Validate both
 # through PT_TLS instead of treating their legitimate difference as corruption.
 with Path(elf).open('rb') as stream:
  header=stream.read(64);require(header[:6]==b'\x7fELF\x02\x01','REQUIRES_ELF64_LITTLE_ENDIAN')
  phoff,shoff=struct.unpack_from('<QQ',header,32);phsize,phcount,shsize,shcount=struct.unpack_from('<4H',header,54)
  require(phsize==56 and shsize==64 and shcount,'UNSUPPORTED_ELF_HEADER_TABLES')
  bases=[]
  for index in range(phcount):
   stream.seek(phoff+index*phsize);row=struct.unpack('<II6Q',stream.read(phsize))
   if row[0]==7:bases.append(row[3])
  sections=[]
  for index in range(shcount):
   stream.seek(shoff+index*shsize);sections.append(struct.unpack('<II4QII2Q',stream.read(shsize)))
  raw=collections.defaultdict(set);base_symbols=set()
  for section in sections:
   if section[1] not in [2,11]:continue
   require(section[9]==24 and section[6]<len(sections),'BAD_ELF_SYMBOL_TABLE')
   strings=sections[section[6]];stream.seek(strings[4]);names=stream.read(strings[5]);stream.seek(section[4]);data=stream.read(section[5])
   for offset in range(0,len(data),24):
    name,info,other,index,value,size=struct.unpack_from('<IBBHQQ',data,offset)
    if index and (info&15==6 or policy):
     end=names.find(b'\0',name);require(end>=name,'BAD_ELF_TLS_NAME');symbol=names[name:end].decode()
     if info&15==6:raw[symbol].add(value)
     elif policy and symbol==policy['base_symbol']:base_symbols.add(value)
 if not raw:return {}
 if not bases:
  require(policy,'TLS_POLICY_REQUIRED_WITHOUT_PT_TLS')
  require(sha(policy['linker_script'])==policy['linker_script_sha256'],'TLS_LINKER_SCRIPT_CHANGED')
  require(len(base_symbols)==1,'TLS_BASE_SYMBOL_NOT_UNIQUE')
  section_bases=[s[3] for s in sections if s[2]&0x400 and s[5]]
  require(section_bases and next(iter(base_symbols))==min(section_bases),'TLS_BASE_DOES_NOT_MATCH_SECTIONS')
  bases=list(base_symbols)
 require(len(bases)==1,'TLS_WITHOUT_SINGLE_BASE')
 raw={name:{bases[0]+value for value in values} for name,values in raw.items()}
 filt=nm.replace('nm','cxxfilt')
 if not Path(filt).is_file():filt=nm.replace('nm','c++filt')
 require(Path(filt).is_file(),'MISSING_TLS_DEMANGLER '+filt)
 proc=subprocess.run([filt],input='\n'.join(raw)+'\n',text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE);require(proc.returncode==0,'TLS_DEMANGLE_FAILED');demangled=proc.stdout.splitlines();require(len(demangled)==len(raw),'TLS_DEMANGLE_COUNT')
 return {name:values for name,values in zip(demangled,raw.values())}

def check_symbols(map_text,elf,nm,policy=None):
 symbols=collections.defaultdict(set)
 for line in invoke([nm,'--defined-only','-C',str(elf)],Path(elf).parent).splitlines():
  match=re.match(r'^([0-9a-fA-F]+)\s+\w\s+(.+)$',line)
  if match:symbols[match[2]].add(int(match[1],16))
 symbols.update(tls_addresses(elf,nm,policy))
 count=0
 for address,name in re.findall(r'^\s+0x([0-9a-fA-F]+)\s+([^\n]+?)\s*$',map_text,re.M):
  if name in symbols:
   require(int(address,16) in symbols[name],'MAP_ELF_SYMBOL_MISMATCH '+name);count+=1
 require(count>0,'NO_MAP_ELF_SYMBOL_CORRELATION')
 return count

def catalog(map_path,elf,cwd,nm,policy=None):
 text=Path(map_path).read_text();objects,archives=map_inputs(text,cwd)
 require(objects or archives,'EMPTY_LINK_INVENTORY')
 output=re.findall(r'^OUTPUT\((\S+)\s+[^)]+\)',text,re.M)
 require(len(output)==1 and resolved(output[0],cwd)==str(Path(elf).resolve()),'MAP_OUTPUT_ELF_MISMATCH')
 rows=[];archive_rows=[]
 for path in objects:
  require(Path(path).is_file(),'MISSING_MAP_OBJECT '+path);rows.append({'kind':'object','path':path,'sha256':sha(path),'selected':True})
 for path,selected in archives.items():
  require(Path(path).is_file(),'MISSING_MAP_ARCHIVE '+path)
  with Path(path).open('rb') as stream:prefix=stream.read(8)
  if prefix!=b'!<arch>\n' and prefix!=b'!<thin>\n':
   # libounce's libnx.a is an INPUT linker script, not an ar archive.
   script=Path(path).read_text();match=re.fullmatch(r'\s*(?:INPUT|GROUP)\s*\(([^()]*)\)\s*',script)
   require(match and not selected,'UNSUPPORTED_LINKER_SCRIPT '+path)
   targets=[]
   for item in shlex.split(match[1]):
    if item.startswith('-l'):
     name=item[3:] if item.startswith('-l:') else 'lib'+item[2:]+'.a'
     candidates=[x for x in archives if Path(x).name==name]
    else:
     target=str((Path(path).parent/item).resolve())
     candidates=[target] if target in archives or target in objects else [x for x in [*objects,*archives] if Path(x).name==Path(item).name]
    require(len(candidates)==1,'AMBIGUOUS_OR_UNRESOLVED_SCRIPT_TARGET '+path+' '+item);targets.append(candidates[0])
   require(targets,'EMPTY_LINKER_SCRIPT '+path)
   digest=sha(path);archive_rows.append({'path':path,'sha256':digest,'members':0,'selected':0,'script_targets':targets})
   rows.append({'kind':'linker_script','path':path,'sha256':digest,'selected':True});continue
  members=archive(path);known={m['member'] for m in members}
  require(selected<=known,'UNKNOWN_MAP_MEMBER '+path+' '+str(selected-known));digest=sha(path)
  archive_rows.append({'path':path,'sha256':digest,'members':len(members),'selected':len(selected)})
  for member in members:rows.append({'kind':'member','path':path,'archive_sha256':digest,**member,'selected':member['member'] in selected})
 return {'version':1,'cwd':str(Path(cwd).resolve()),'nm':nm,'tls_policy':policy,'elf':{'path':str(Path(elf).resolve()),'sha256':sha(elf)},'map':{'path':str(Path(map_path).resolve()),'sha256':sha(map_path)},'symbol_correlations':check_symbols(text,elf,nm,policy),'archives':archive_rows,'providers':rows}

def dep_paths(text,cwd):
 text=text.replace('\\\n',' ');require(': ' in text,'UNRECOGNIZED_DEPFILE')
 return sorted({resolved(p,cwd) for p in shlex.split(text.split(': ',1)[1])})
def source_output(command,cwd):
 require(command.count('-c')==1 and command.count('-o')==1,'REQUIRES_SINGLE_COMPILE_SOURCE_OUTPUT')
 source=resolved(command[command.index('-c')+1],cwd);output=resolved(command[command.index('-o')+1],cwd)
 require(Path(source).is_file(),'MISSING_COMPILE_SOURCE '+source);return source,output

def dependencies(command,cwd):
 source,output=source_output(command,cwd)
 if Path(source).suffix=='.s':
  # Let the assembler resolve .include/.incbin; this probe creates no final object.
  with tempfile.TemporaryDirectory(prefix='abi-as-deps-') as temporary:
   dep=Path(temporary)/'input.d';args=list(command);args[args.index('-o')+1]='/dev/null';args+=['-Wa,--MD,'+str(dep)];invoke(args,cwd);return dep_paths(dep.read_text(),cwd)
 args=[];skip=False
 for item in command:
  if skip:skip=False;continue
  if item in ['-o','-MF','-MT','-MQ']:skip=True;continue
  if item in ['-c','-MD','-MMD','-MP']:continue
  args.append(item)
 args+=['-M','-MT','ABI']
 result=dep_paths(invoke(args,cwd),cwd)
 if Path(source).suffix=='.S':
  # Preprocessing does not report assembler .include/.incbin inputs.
  with tempfile.TemporaryDirectory(prefix='abi-cpp-as-deps-') as temporary:
   dep=Path(temporary)/'input.d';preprocessed=Path(temporary)/'input.s'
   # Keep the known intermediate: GCC otherwise reports a deleted /tmp/cc*.s.
   pp=[x for x in args if x not in ['-M','-MT','ABI']]+['-E','-o',str(preprocessed)]
   invoke(pp,cwd)
   probe=list(command);probe[probe.index('-c')+1]=str(preprocessed);probe[probe.index('-c')+1:probe.index('-c')+1]=['-x','assembler'];probe[probe.index('-o')+1]='/dev/null';probe+=['-Wa,--MD,'+str(dep)]
   invoke(probe,cwd);assembly=set(dep_paths(dep.read_text(),cwd));assembly.discard(str(preprocessed.resolve()))
   result=sorted(set(result)|assembly)
 return result
def capture(command,cwd,receipt):
 source,output=source_output(command,cwd);before={p:sha(p) for p in dependencies(command,cwd)}
 compiler=invoke(['which',command[0]],cwd).strip() if not Path(command[0]).is_absolute() else command[0]
 compiler=Path(compiler).resolve();compiler_hash=sha(compiler)
 invoke(command,cwd)
 after={p:sha(p) for p in dependencies(command,cwd)}
 require(before==after and sha(compiler)==compiler_hash,'INPUT_CHANGED_DURING_COMPILE')
 require(Path(output).is_file(),'MISSING_COMPILE_OUTPUT')
 data={'version':1,'command':command,'command_sha256':hashlib.sha256(json.dumps(command,separators=(',',':')).encode()).hexdigest(),'cwd':str(Path(cwd).resolve()),'compiler':str(compiler),'compiler_sha256':compiler_hash,'source':source,'source_sha256':sha(source),'object':output,'object_sha256':sha(output),'dependencies':after,'executed_compile':True}
 save(receipt,data);return data

def capture_link(recipe,receipt_path):
 command=recipe['command'];cwd=recipe['cwd'];elf=resolved(recipe['elf'],cwd);map_path=resolved(recipe['map'],cwd)
 require(command.count('-o')==1 and resolved(command[command.index('-o')+1],cwd)==elf,'LINK_OUTPUT_NOT_DECLARED')
 require(('-Map' in command and resolved(command[command.index('-Map')+1],cwd)==map_path) or '-Wl,-Map,'+map_path in command or '-Wl,-Map='+map_path in command,'LINK_MAP_NOT_DECLARED')
 inputs={resolved(path,cwd):sha(resolved(path,cwd)) for path in recipe['inputs']}
 executable=command[0] if Path(command[0]).is_absolute() else invoke(['which',command[0]],cwd).strip()
 configuration={str(Path(executable).resolve()):sha(executable)}
 for path in recipe.get('configuration_files',[]):configuration[resolved(path,cwd)]=sha(resolved(path,cwd))
 for token in command:
  if token.startswith('@'):configuration[resolved(token[1:],cwd)]=sha(resolved(token[1:],cwd))
 invoke(command,cwd)
 require(all(sha(path)==digest for path,digest in {**inputs,**configuration}.items()),'LINK_INPUT_CHANGED_DURING_LINK')
 cat=catalog(map_path,elf,cwd,recipe.get('nm','/usr/bin/llvm-nm-19'),recipe.get('tls_policy'))
 actual={row['path'] for row in cat['providers']};require(actual==set(inputs),'UNDECLARED_OR_UNUSED_LINK_INPUT '+str(actual^set(inputs)))
 cat['link_evidence']={'executed_link':True,'command':command,'cwd':cwd,'inputs':inputs,'configuration':configuration,'elf':cat['elf'],'map':cat['map']}
 save(receipt_path,cat);return cat

def identity(row):return (row['kind'],row['path'],row.get('member'))
def verify_project_inheritance(row,entry,cache):
 proof=entry['project_inheritance'];path=proof['boundary'];require(sha(path)==proof['boundary_sha256'],'INHERITED_BOUNDARY_CHANGED')
 if path not in cache:
  b=json.loads(Path(path).read_text());require(b['status']=='PRIVATE_ARCHIVE_BOUNDARY_VERIFIED','UNVERIFIED_PROJECT_BOUNDARY')
  require(sha(b['accepted_archive'])==b['accepted_archive_sha256'],'ACCEPTED_ARCHIVE_CHANGED')
  require(sha(b['candidate_archive'])==b['candidate_archive_sha256'],'INHERITED_ARCHIVE_CHANGED')
  original={x['member']:x['sha256'] for x in archive(b['accepted_archive'])}
  require(b['unchanged_members'] and b['headers'],'EMPTY_INHERITED_PROJECT_PROOF')
  for name,digest in b['unchanged_members'].items():require(original.get(name)==digest,'UNACCEPTED_INHERITED_MEMBER '+name)
  repo=b['repository'];commit=b['accepted_commit'];require(re.fullmatch('[0-9a-f]{40}',commit),'INVALID_ACCEPTED_COMMIT')
  root=Path(b['candidate_root']);folder=root/b['root_header_tree'];extensions={'.h','.hpp','.inl','.inc','.cpp','.c'}
  actual={str(p.relative_to(root)) for p in folder.rglob('*') if p.is_file() and p.suffix in extensions and p.name!='platform.cpp'}
  require(actual=={x['logical'] for x in b['unchanged_sources']},'INCOMPLETE_INHERITED_PROJECT_TREE')
  for header in b['headers']+b['unchanged_sources']:
   accepted=subprocess.check_output(['git','show',commit+':'+header['logical']],cwd=repo)
   require(hashlib.sha256(accepted).hexdigest()==header['accepted_sha256']==header['sha256']==sha(header['path']),'INHERITED_PROJECT_LAYOUT_CHANGED '+header['logical'])
  require(b['changed_header_consumers_recompiled']==['platform.o'] and b['shared_runtime_header_consumers'].get(b['changed_header'])==['renderer/switch_videocore/platform.cpp'],'UNACCOUNTED_CHANGED_HEADER_CONSUMER')
  cache[path]=b
 b=cache[path];require(row['kind']=='member' and row['path']==b['candidate_archive'] and b['unchanged_members'].get(row['member'])==row['sha256'],'UNPROVED_PROJECT_INHERITANCE '+str(identity(row)))
 return b

def verify(cat,registry,layouts,require_link_receipt=True):
 for field in ['elf','map']:require(sha(cat[field]['path'])==cat[field]['sha256'],'STALE_'+field.upper())
 current=catalog(cat['map']['path'],cat['elf']['path'],cat['cwd'],cat['nm'],cat.get('tls_policy'))
 require(current['providers']==cat['providers'],'CATALOG_INPUT_SET_CHANGED')
 proof=cat.get('link_evidence')
 if require_link_receipt or proof:
  proof=cat.get('link_evidence');require(proof and proof.get('executed_link') is True,'MISSING_EXECUTED_LINK_RECEIPT')
  require(proof['elf']==cat['elf'] and proof['map']==cat['map'],'LINK_RECEIPT_ARTIFACT_MISMATCH')
  require(set(proof['inputs'])=={row['path'] for row in cat['providers']},'LINK_RECEIPT_INPUT_SET_MISMATCH')
  require(all(sha(path)==digest for path,digest in {**proof['inputs'],**proof['configuration']}.items()),'LINK_RECEIPT_INPUT_CHANGED')
 for row in cat['archives']:require(sha(row['path'])==row['sha256'],'STALE_ARCHIVE '+row['path'])
 entries=collections.defaultdict(list)
 for entry in registry['providers']:entries[identity(entry)].append(entry)
 wanted={identity(row) for row in cat['providers']}
 require(set(entries)<=wanted,'REGISTRY_PROVIDER_NOT_IN_LINK')
 expected_headers=layouts.get('headers',[]);expected_sources=layouts.get('sources',[])
 for item in expected_headers+expected_sources:require(sha(item['path'])==item['sha256'],'STALE_FINAL_LAYOUT_SOURCE '+item['path'])
 consumers=collections.defaultdict(list);covered_sources=set();receipts={};inherited_cache={};matched=0;external=0;inherited=0
 for row in cat['providers']:
  # Complete private archives are audited, even for members not selected by this link.
  key=identity(row);matches=entries[key];require(matches,'UNKNOWN_OBJECT_OR_MEMBER '+str(key));require(len(matches)==1,'AMBIGUOUS_PROVENANCE '+str(key));entry=matches[0]
  require(entry['sha256']==row['sha256'],'PROVIDER_HASH_MISMATCH '+str(key))
  if row['kind']=='object':require(sha(row['path'])==row['sha256'],'STALE_OBJECT '+row['path'])
  if 'project_inheritance' in entry:
   verify_project_inheritance(row,entry,inherited_cache);inherited+=1;continue
  if 'external' in entry:
   # This explicit, hash-pinned exception must be reviewed; never infer from a directory.
   proof=entry['external'];require(proof.get('reason') and proof.get('package_sha256')==row.get('archive_sha256',row['sha256']) and proof.get('package_identifier') and proof.get('no_project_layout_headers') is True,'UNJUSTIFIED_EXTERNAL '+str(key));external+=1;continue
  path=entry['receipt'];require(Path(path).is_file(),'MISSING_COMPILE_RECEIPT '+path)
  if path not in receipts:
   receipt=json.loads(Path(path).read_text());require(receipt.get('version')==1 and receipt.get('executed_compile') is True,'UNEXECUTED_COMPILE_RECEIPT')
   require(sha(receipt['compiler'])==receipt['compiler_sha256'],'COMPILER_CHANGED');require(sha(receipt['source'])==receipt['source_sha256'],'SOURCE_CHANGED '+receipt['source'])
   digest=hashlib.sha256(json.dumps(receipt['command'],separators=(',',':')).encode()).hexdigest();require(digest==receipt['command_sha256'],'COMMAND_CHANGED')
   fresh={p:sha(p) for p in dependencies(receipt['command'],receipt['cwd'])};require(fresh==receipt['dependencies'],'HEADER_CLOSURE_CHANGED '+path)
   receipts[path]=receipt
  receipt=receipts[path];require(entry.get('command_sha256')==receipt['command_sha256'],'COMPILE_PLAN_MISMATCH '+str(key));require(receipt['object_sha256']==row['sha256'],'RECEIPT_OBJECT_MISMATCH '+str(key));matched+=1
  for header in expected_headers:
   logical=header['logical']
   for dependency,digest in receipt['dependencies'].items():
    if dependency==header['path'] or dependency.endswith('/'+logical):
     require(digest==header['sha256'],'LAYOUT_HEADER_MISMATCH '+logical+' in '+receipt['source']);consumers[logical].append(list(key))
  for source in expected_sources:
   if receipt['source']==source['path'] or receipt['source'].endswith('/'+source['logical']):
    require(receipt['source_sha256']==source['sha256'],'OVERLAY_SOURCE_MISMATCH '+source['logical']);covered_sources.add(source['logical'])
 for boundary in inherited_cache.values():
  for member,digest in boundary['recompiled_members'].items():
   key=('member',boundary['candidate_archive'],member);matches=entries[key]
   require(len(matches)==1 and 'receipt' in matches[0] and matches[0]['sha256']==digest,'INHERITED_CHANGED_CONSUMER_NOT_REBUILT '+member)
   receipt=receipts[matches[0]['receipt']];header=str(Path(boundary['candidate_root'])/'runtime/switch/source'/boundary['changed_header'])
   require(receipt['dependencies'].get(header)==sha(header),'INHERITED_CHANGED_HEADER_NOT_IN_RECEIPT '+member)
 require({s['logical'] for s in expected_sources}<=covered_sources,'MISSING_GENERATED_OVERLAY_SOURCE '+str({s['logical'] for s in expected_sources}-covered_sources))
 return {'status':'ABI_INPUTS_VERIFIED' if require_link_receipt else 'ABI_PROVENANCE_VERIFIED_LINK_RECEIPT_PENDING','elf':cat['elf'],'map':cat['map'],'providers':len(wanted),'compiled_providers':matched,'explicit_external_providers':external,'inherited_project_providers':inherited,'layout_consumers':dict(consumers),'required_generated_sources':sorted(covered_sources),'scope':'Receipts prove executed compilation and header closure; final candidate authorization also requires the exact build manifest, NRO/ISA checks and reviewed external exceptions.'}

def layout_snapshot(include_roots,source_roots,required):
 headers={};sources={}
 def add(table,logical,path):
  row={'logical':logical,'path':str(path.resolve()),'sha256':sha(path)}
  if logical in table:require(table[logical]['sha256']==row['sha256'],'AMBIGUOUS_LAYOUT_SOURCE '+logical)
  else:table[logical]=row
 for root in include_roots:
  root=Path(root).resolve();require(root.is_dir(),'MISSING_INCLUDE_ROOT '+str(root))
  for path in sorted(root.rglob('*')):
   if path.is_file() and path.suffix in ['.h','.hpp','.inl','.inc','.def']:add(headers,str(path.relative_to(root)),path)
 for root in source_roots:
  root=Path(root).resolve();require(root.is_dir(),'MISSING_SOURCE_ROOT '+str(root))
  for path in sorted(root.rglob('*')):
   if path.is_file() and path.suffix in ['.c','.cc','.cpp','.s','.S']:add(sources,str(path.relative_to(root)),path)
 for item in required:
  logical,path=item.split('=',1);add(sources,logical,Path(path))
 return {'version':1,'headers':list(headers.values()),'sources':list(sources.values())}

def transform(recipe,input_path,output_path,receipt_path):
 input_path=str(Path(input_path).resolve());output_path=str(Path(output_path).resolve())
 require(input_path!=output_path,'TRANSFORM_MUST_PRESERVE_RAW_ELF')
 command=recipe['command'];cwd=recipe['cwd'];files={input_path:sha(input_path)}
 executable=command[0] if Path(command[0]).is_absolute() else invoke(['which',command[0]],cwd).strip()
 files[str(Path(executable).resolve())]=sha(executable)
 for token in command[1:]:
  path=resolved(token,cwd)
  if path!=output_path and Path(path).is_file():files[path]=sha(path)
 invoke(command,cwd)
 require(all(sha(path)==digest for path,digest in files.items()),'TRANSFORM_CHANGED_INPUT')
 require(Path(output_path).is_file(),'TRANSFORM_MISSING_OUTPUT')
 result={'version':1,'executed_transform':True,'command':command,'cwd':cwd,'inputs':files,'input':{'path':input_path,'sha256':files[input_path]},'output':{'path':output_path,'sha256':sha(output_path)}}
 save(receipt_path,result);return result

def finalize(cat,registry,layouts,manifest,transforms):
 verified=verify(cat,registry,layouts);previous=cat['elf']
 for receipt in transforms:
  require(receipt.get('version')==1 and receipt.get('executed_transform') is True,'UNEXECUTED_TRANSFORM')
  require(receipt['input']==previous,'BROKEN_TRANSFORM_CHAIN')
  require(all(sha(path)==digest for path,digest in receipt['inputs'].items()),'TRANSFORM_INPUT_CHANGED')
  require(sha(receipt['output']['path'])==receipt['output']['sha256'],'TRANSFORM_OUTPUT_CHANGED');previous=receipt['output']
 final=manifest['elf'];nro=manifest['nro']
 require(re.fullmatch('[0-9a-f]{32}',manifest['build_id']),'INVALID_BUILD_ID')
 for artifact in [final,nro]:
  require(Path(artifact['path']).stat().st_size==artifact['bytes'] and sha(artifact['path'])==artifact['sha256'],'FINAL_MANIFEST_ARTIFACT_MISMATCH')
 require(previous=={'path':str(Path(final['path']).resolve()),'sha256':final['sha256']},'FINAL_ELF_NOT_BOUND_TO_RAW_LINK')
 require(check_symbols(Path(cat['map']['path']).read_text(),final['path'],cat['nm'],cat.get('tls_policy'))==cat['symbol_correlations'],'FINAL_ELF_SYMBOL_SET_CHANGED')
 return {**verified,'status':'FINAL_ABI_INPUTS_VERIFIED','build_id':manifest['build_id'],'final_elf':final,'nro':nro,'transformations':transforms,'required_review':'Explicit external provenance and post-link transforms must be reviewed; NRO validity/ISA and FTP authorization are separate required gates.'}

def main():
 parser=argparse.ArgumentParser(description=__doc__);subs=parser.add_subparsers(dest='mode',required=True)
 p=subs.add_parser('link');p.add_argument('--recipe',required=True);p.add_argument('--out',required=True)
 p=subs.add_parser('capture');p.add_argument('--recipe',required=True);p.add_argument('--out',required=True)
 p=subs.add_parser('catalog');p.add_argument('--map',required=True);p.add_argument('--elf',required=True);p.add_argument('--cwd',required=True);p.add_argument('--nm',default='/usr/bin/llvm-nm-19');p.add_argument('--tls-base-symbol');p.add_argument('--linker-script');p.add_argument('--out',required=True)
 p=subs.add_parser('layouts');p.add_argument('--include-root',action='append',default=[]);p.add_argument('--source-root',action='append',default=[]);p.add_argument('--required-source',action='append',default=[]);p.add_argument('--out',required=True)
 p=subs.add_parser('transform');p.add_argument('--recipe',required=True);p.add_argument('--input',required=True);p.add_argument('--output',required=True);p.add_argument('--out',required=True)
 p=subs.add_parser('finalize');p.add_argument('--catalog',required=True);p.add_argument('--registry',required=True);p.add_argument('--layouts',required=True);p.add_argument('--manifest',required=True);p.add_argument('--transform',action='append',default=[]);p.add_argument('--out',required=True)
 p=subs.add_parser('verify');p.add_argument('--inputs-only',action='store_true');p.add_argument('--catalog',required=True);p.add_argument('--registry',required=True);p.add_argument('--layouts',required=True);p.add_argument('--out',required=True)
 a=parser.parse_args()
 try:
  if a.mode=='capture':recipe=json.loads(Path(a.recipe).read_text());capture(recipe['command'],recipe['cwd'],a.out)
  elif a.mode=='link':capture_link(json.loads(Path(a.recipe).read_text()),a.out)
  elif a.mode=='catalog':
   policy=None
   if a.tls_base_symbol or a.linker_script:
    require(a.tls_base_symbol and a.linker_script,'TLS_POLICY_REQUIRES_SYMBOL_AND_SCRIPT')
    policy={'base_symbol':a.tls_base_symbol,'linker_script':str(Path(a.linker_script).resolve()),'linker_script_sha256':sha(a.linker_script)}
   save(a.out,catalog(a.map,a.elf,a.cwd,a.nm,policy))
  elif a.mode=='layouts':save(a.out,layout_snapshot(a.include_root,a.source_root,a.required_source))
  elif a.mode=='transform':transform(json.loads(Path(a.recipe).read_text()),a.input,a.output,a.out)
  elif a.mode=='finalize':save(a.out,finalize(json.loads(Path(a.catalog).read_text()),json.loads(Path(a.registry).read_text()),json.loads(Path(a.layouts).read_text()),json.loads(Path(a.manifest).read_text()),[json.loads(Path(path).read_text()) for path in a.transform]))
  else:save(a.out,verify(json.loads(Path(a.catalog).read_text()),json.loads(Path(a.registry).read_text()),json.loads(Path(a.layouts).read_text()),not a.inputs_only))
 except (AbiError,OSError,ValueError,KeyError) as error:print('ABI_REJECTED '+str(error),file=sys.stderr);return 1
 return 0
if __name__=='__main__':raise SystemExit(main())
