"""PC parity build in isolated ext4: recompile all consumers of changed SRT layout."""
from pathlib import Path
import json,subprocess,shlex,concurrent.futures
from t8_srt_overlay import generate
base=Path.home()/'e3-t5-f952-20261123';u=base/'upstream';build=base/'build'
root=Path.home()/'e3-t8-srt-parity-20261123';root.mkdir(exist_ok=True)
inc=root/'include';src=root/'src'
def save(rel,text):
 p=(src if rel.endswith('.cpp') else inc)/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(text)
generate(u,save)
deps=subprocess.run(['ninja','-t','deps'],cwd=build,capture_output=True,text=True,check=True).stdout
selected=set()
for block in deps.split('\n\n'):
 if any('/'+h in block for h in ['shader_recompiler/info.h','shader_recompiler/ir/passes/srt.h']):selected.add(block.split(':',1)[0])
commands=json.loads((build/'compile_commands.json').read_text());jobs=[];replace={}
for entry in commands:
 cmd=shlex.split(entry['command']); output=cmd[cmd.index('-o')+1]
 if output not in selected and not any(s in entry['file'] for s in ['flatten_extended_userdata_pass.cpp','vk_pipeline_serialization.cpp']):continue
 rel=Path(entry['file']).relative_to(u/'src');overlay=src/rel
 if overlay.exists():cmd=[str(overlay) if arg==entry['file'] else arg for arg in cmd]
 dest=root/'objects'/output;dest.parent.mkdir(parents=True,exist_ok=True)
 cmd[cmd.index('-o')+1]=str(dest);cmd[1:1]=['-I'+str(inc)]
 replace[output]=str(dest);jobs.append((output,cmd))
(root/'replacements.json').write_text(json.dumps(replace,indent=2))
print('PC affected TUs',len(jobs),flush=True)
def run(job):
 name,cmd=job;r=subprocess.run(cmd,cwd=build,capture_output=True,text=True)
 (root/'objects'/(name+'.log')).write_text(r.stdout+r.stderr)
 return dict(output=name,command=cmd,exit=r.returncode)
results=[]
with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
 for r in pool.map(run,jobs):
  results.append(r);(root/'results.json').write_text(json.dumps(results,indent=2));print(r['output'],r['exit'],flush=True)
assert all(r['exit']==0 for r in results)
link=json.loads((base/'metadata-fullcap-link-v11/result.json').read_text())
cmd=[replace.get(x,x) for x in link['command']]
cmd[cmd.index('-o')+1]=str(root/'t5_srt_parity')
r=subprocess.run(cmd,cwd=build,capture_output=True,text=True);(root/'link.log').write_text(r.stdout+r.stderr)
(root/'link-result.json').write_text(json.dumps(dict(command=cmd,exit=r.returncode),indent=2));print('link',r.returncode)
