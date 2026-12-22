from pathlib import Path
import subprocess,shutil,json,hashlib
root=Path.home()/'e3-t8-videocore-20261123';u=Path.home()/'e3-t5-f952-20261123/upstream';project=Path(__file__).resolve().parents[1]
config=json.loads((root/'toolchain-flags.json').read_text());flags=config['flags']+['-D__SWITCH2__']+['-include',str(root/'include/t8_guest_memory.h')]
adapter=root/'adapter';sources=[]
for rel in ['renderer/switch_videocore/main.cpp','renderer/switch_videocore/platform.cpp','renderer/replay/capture.h','renderer/replay/sha256.h','renderer/replay/work_profile.h','renderer/replay/pm4_alloc_probe.h','runtime/switch/source/lift_diag.h']:
 dest=adapter/rel;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(project/rel,dest)
 if dest.suffix=='.cpp':sources.append(dest)
sources+=[u/'src/common'/s for s in ['io_file.cpp','recursive_lock.cpp','serdes.cpp','number_utils.cpp'] if (u/'src/common'/s).exists()]
out=root/'adapter-build';out.mkdir(exist_ok=True);results=[]
for source in sources:
 cmd=[config['cc'],*flags,'-MMD','-MP','-c',str(source),'-o',str(out/(source.stem+'.o'))]
 r=subprocess.run(cmd,capture_output=True,text=True);(out/(source.stem+'.log')).write_text(r.stdout+r.stderr)
 results.append(dict(source=str(source),command=cmd,exit=r.returncode));(out/'results.json').write_text(json.dumps(results,indent=2));print(source.name,r.returncode,(r.stdout+r.stderr)[-1800:] if r.returncode else '',flush=True)
