"""Complete PC diagnostic link and execute both captured frames, never synthetic input."""
from pathlib import Path
import json,subprocess,os,hashlib,re,resource,sys
h=Path.home();base=h/'e3-t5-f952-20261123';root=h/'e3-t8-srt-parity-20261123';build=base/'build'
if '--resume' not in sys.argv:
 assert json.loads((root/'link-result.json').read_text())['exit']==0
 # Refresh diagnostic code for literal walker_func=nullptr in portable-only mode.
 from t8_srt_overlay import generate
 def save(rel,text):
  p=(root/'src' if rel.endswith('.cpp') else root/'include')/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(text)
 generate(base/'upstream',save)
 srt_command=next(x['command'] for x in json.loads((root/'results.json').read_text()) if 'flatten_extended_userdata_pass' in x['output'])
 r=subprocess.run(srt_command,cwd=build,capture_output=True,text=True);(root/'srt-final-compile.log').write_text(r.stdout+r.stderr);assert r.returncode==0
 # Recompile the actual final T5 main against the changed SRT object layout.
 cmd=json.loads((base/'adapter-tu-v15/result.json').read_text())['command']
 cmd[1:1]=['-I'+str(root/'include')];cmd[cmd.index('-o')+1]=str(root/'t5_fullcap.o')
 r=subprocess.run(cmd,cwd=build,capture_output=True,text=True);(root/'adapter.log').write_text(r.stdout+r.stderr);assert r.returncode==0
 link=json.loads((base/'metadata-fullcap-link-v12/result.json').read_text())['command'];replacements=json.loads((root/'replacements.json').read_text())
 link=[replacements.get(x,str(root/'t5_fullcap.o') if '/adapter-tu-' in x and x.endswith('t5_fullcap.o') else x) for x in link]
 link[link.index('-o')+1]=str(root/'t5_srt_parity')
 r=subprocess.run(link,cwd=build,capture_output=True,text=True);(root/'final-link.log').write_text(r.stdout+r.stderr);assert r.returncode==0

result_path=root/('native-output-results.json' if '--native-output' in sys.argv else 'capture-results.json')
results=json.loads(result_path.read_text()) if '--resume' in sys.argv and result_path.exists() else []
for frame,manifest,expected in [('1686',base/'generic-1686-v1/manifest.json','ca4db6451f369b0a3ae77b18b5d2d6b893775b23c7dc06f6e9b1b979cd4ada99'),('2268',base/'capture/manifest-ext4.json','faf4ab8437bc1e2263ce9319f45f159857d2c5d5f3504537005ca30f67dd5a93')]:
 for mode in ['compare','portable']:
  out=root/(('native-output-' if '--native-output' in sys.argv else '')+frame+'-'+mode)
  if out.exists():continue
  out.mkdir(exist_ok=False);(out/'user-data').mkdir()
  env=os.environ.copy();env.update(XDG_DATA_HOME=str(out/'user-data'),SDL_AUDIO_DRIVER='dummy',SDL_VIDEODRIVER='x11',LP_NUM_THREADS='1')
  if mode=='portable':env['T8_SRT_PORTABLE_ONLY']='1'
  command=['xvfb-run','-a','-e',str(out/'xvfb.log'),'-s','-screen 0 1280x720x24 -extension GLX',str(root/'t5_srt_parity'),str(manifest),'/mnt/v/masseffect/UP0006-CUSA19500_00-METR000000000000-A0100-V0100/eboot.bin','0x56420000']
  with (out/'stdout.log').open('w') as stdout,(out/'stderr.log').open('w') as stderr:
   r=subprocess.run(command,cwd=out,env=env,stdout=stdout,stderr=stderr,timeout=240,preexec_fn=lambda:resource.setrlimit(resource.RLIMIT_CORE,(0,0)))
  pngs=list(out.rglob('*.png')); hashes={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in pngs}
  stats=re.findall(r'SRT_PARITY calls=(\d+) differences=(\d+) depth=(\d+)',(out/'stderr.log').read_text()+(out/'stdout.log').read_text())
  record=dict(frame=frame,mode=mode,exit=r.returncode,command=command,hashes=hashes,expected=expected,stats=stats[-1:],native_result_output=('--native-output' in sys.argv and mode=='compare'),historical_gate_checked=('--skip-historical' not in sys.argv) )
  results.append(record);result_path.write_text(json.dumps(results,indent=2));print(record,flush=True)
  assert r.returncode==0 and stats and stats[-1][1]=='0'
  if '--skip-historical' not in sys.argv:assert mode=='compare' or expected in hashes.values()
