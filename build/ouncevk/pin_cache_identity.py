"""Pin generated cache identity without changing any Mesa source blob."""
import json,re,sys,hashlib,subprocess
from pathlib import Path
B=Path(sys.argv[1]);config=Path(sys.argv[2]);O=Path(sys.argv[3]);x=json.loads(config.read_text(encoding='utf-8-sig'))
old=Path(x['reference_library']).read_bytes();assert hashlib.sha256(old).hexdigest().startswith(x['reference_sha256'])
for key in ['MESA_GIT_SHA1','NVK_HORIZON_BUILD_STAMP']:assert x[key].encode()+b'\0' in old
paths=['src/git_sha1.h','src/nouveau/vulkan/nvk_horizon_build_stamp.h'];contents=['#define '+k+' '+json.dumps(x[k])+'\n' for k in ['MESA_GIT_SHA1','NVK_HORIZON_BUILD_STAMP']]
writer=B/'t3678-write-cache.py';writer.write_text('from pathlib import Path\n'+''.join('Path('+repr(str(B/p))+').write_text('+repr(v)+')\n' for p,v in zip(paths,contents)))
p=B/'build.ninja';text=p.read_text();removed=[]
for target in paths:
 pattern=r'^build '+re.escape(target)+r':[^\n]*\n(?:[ \t]+[^\n]*\n|\n)*'
 text,n=re.subn(pattern,'',text,flags=re.M);assert n==1,(target,n);removed.append(target)
text+='\nrule t3678_cache_identity\n command = python3 '+str(writer)+'\n description = PIN historical cache identity\n\nbuild '+' '.join(paths)+': t3678_cache_identity '+str(config)+' '+str(writer)+'\n'
p.write_text(text);subprocess.run(['python3',str(writer)],check=True)
(O/'cache-identity.json').write_text(json.dumps(dict(config=x,reference_library_sha256=hashlib.sha256(old).hexdigest(),generated={p:dict(content=v,sha256=hashlib.sha256(v.encode()).hexdigest()) for p,v in zip(paths,contents)},source_blobs_modified=False,build_graph_pinned=True),indent=2)+'\n');print('PASS historical cache identity pinned')
