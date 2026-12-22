import json,subprocess,concurrent.futures
from pathlib import Path
root=Path('/home/icasula/e3-t8-videocore-20261123'); e1=Path('/home/icasula/e1-b5-finalclose-build-20261124'); upstream=Path('/home/icasula/e3-t5-f952-20261123/upstream')
manifest=json.loads((root/'source-manifest.json').read_text()); commands=json.loads((e1/'commands.json').read_text())
c=next(x['command'] for x in commands if x['command'][0].endswith('aarch64-none-elf-g++') and '-c' in x['command']); flags=c[1:c.index('-c')]; sources=manifest['video_core']+manifest['shader']+manifest['sirit']
def check(rel):
 candidates=[e1/rel,e1/'src'/rel,root/rel,upstream/rel]; f=next((p for p in candidates if p.is_file()),None)
 if f is None:return [rel,'MISSING']
 r=subprocess.run([c[0],*flags,'-I'+str(upstream/'externals/sirit/src'),'-MM',str(f)],stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
 if r.returncode:return [rel,'ERROR',r.stderr[-500:]]
 return [rel,'USES' if 't8_dirty_scanner.h' in r.stdout else 'NO']
with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool: result=list(pool.map(check,sources))
Path('/home/icasula/e2-integration-09-b5-2c0-oom/out/header-closure.json').write_text(json.dumps(result,indent=2))
print('TOTAL',len(result)); print('USES',*[r for r in result if r[1]!='NO'],sep='\n')
