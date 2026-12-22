"""Record archive closure/provenance without rebuilding or executing anything."""
from pathlib import Path
import json,hashlib,subprocess
root=Path.home()/'e3-t8b-tlsfix-library-20261123';base=Path.home()/'e3-t8-videocore-20261123';u=Path.home()/'e3-t5-f952-20261123/upstream';s=json.loads((root/'summary.json').read_text())
def symbols(path):
 result=set()
 for line in path.read_text().splitlines():
  fields=line.split()
  if len(fields)>=2 and len(fields[1])==1:result.add(fields[0])
 return result
defined=symbols(root/'defined-symbols.log');undefined=symbols(root/'undefined-member-symbols.log');pending=sorted(undefined-defined)
(root/'archive-pending-symbols.json').write_text(json.dumps(pending,indent=2))
s['archive_defined_external_count']=len(defined);s['archive_pending_external_count']=len(pending);s['archive_pending_external_symbols']=pending
s['abi_sha256']=hashlib.sha256((root/'abi/lift_videocore_abi.h').read_bytes()).hexdigest();s['no_main_in_archive']='main' not in defined;s['no_heap_override_in_archive']='__nx_heap_size' not in defined
s['auxiliary_inputs']=[dict(path=p,sha256=hashlib.sha256(Path(p).read_bytes()).hexdigest()) for p in s['auxiliary_objects']]
s['glslang_inputs']=[dict(path=p,sha256=hashlib.sha256(Path(p).read_bytes()).hexdigest()) for p in s['glslang_libraries']]
s['source_revisions']={str(path):subprocess.run(['git','-C',str(path),'rev-parse','HEAD'],capture_output=True,text=True,check=True).stdout.strip() for path in [u,u/'externals/glslang',u/'externals/sirit']}
s['compiler_version']=subprocess.run([s['toolchain']['cc'],'--version'],capture_output=True,text=True,check=True).stdout
s['prior_build_commands']={name:json.loads(path.read_text()) for name,path in [('adapter',base/'adapter-build/results.json'),('support',base/'support/results.json'),('glslang',Path.home()/'e3-t8b-tlsfix-20261123/glslang/results.json')]}
assert s['no_main_in_archive'] and s['no_heap_override_in_archive'];(root/'summary.json').write_text(json.dumps(s,indent=2));print('defined',len(defined),'external_pending',len(pending),'bank_pending',s['bank_undefined']);print('archive',s['archive_bytes'],s['archive_sha256'])
