from pathlib import Path
import subprocess,json,concurrent.futures
root=Path.home()/'e3-t8-videocore-20261123';u=Path.home()/'e3-t5-f952-20261123/upstream';config=json.loads((root/'toolchain-flags.json').read_text());out=root/'support';out.mkdir(exist_ok=True)
flags=config['flags']+['-D__SWITCH2__']+['-include',str(root/'include/t8_guest_memory.h')]
sources=[u/'src/common/spin_lock.cpp']+[p for p in (u/'externals/spdlog/src').rglob('*.cpp') if p.name not in ['os_windows.cpp','wincolor_sink.cpp']]+list((u/'externals/miniz').glob('*.c'))
results=[]
def build(source):
 c=source.suffix=='.c';cc=config['cc'].replace('g++','gcc') if c else config['cc'];f=[x for x in flags if not x.startswith('-std=')] if c else flags
 cmd=[cc,*f,'-c',str(source),'-o',str(out/(str(source.relative_to(u)).replace('/','__')+'.o'))]
 if c:cmd=[cc,'-mcpu=cortex-a78c+crypto','-mtp=soft','-fPIE','-O2','-ffunction-sections','-fdata-sections','-I'+str(u/'externals/miniz'),'-I'+str(u.parent/'build/externals/miniz'),'-c',str(source),'-o',str(out/(source.name+'.o'))]
 r=subprocess.run(cmd,capture_output=True,text=True);log=out/(source.name+'.log');log.write_text(r.stdout+r.stderr);return dict(source=str(source),command=cmd,exit=r.returncode,log=str(log))
with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
 for r in pool.map(build,sources):results.append(r);(out/'results.json').write_text(json.dumps(results,indent=2));print(Path(r['source']).name,r['exit'],flush=True)
