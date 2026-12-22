"""Inspect native-result and portable-result PNGs; requires Pillow, never normalizes pixels."""
from pathlib import Path
import argparse,json,shutil,re,hashlib
from PIL import Image,ImageChops
p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path);args=p.parse_args();src=args.source;out=args.destination;out.mkdir(exist_ok=True,parents=True);summary={}
for frame in ['1686','2268']:
 summary[frame]={}
 for mode in ['compare','portable']:
  name='native-output-'+frame+'-'+mode;d=src/name;target=out/name;target.mkdir(exist_ok=True)
  for name in ['stdout.log','stderr.log','xvfb.log']:shutil.copy2(d/name,target/name)
  png=next(d.rglob('*.png'));shutil.copy2(png,target/'presented.png')
  text=(d/'stdout.log').read_text(encoding='utf-8')+(d/'stderr.log').read_text(encoding='utf-8');stats=re.findall(r'SRT_PARITY calls=(\d+) differences=(\d+) depth=(\d+)',text)
  summary[frame][mode]={'sha256':hashlib.sha256(png.read_bytes()).hexdigest(),'stats':stats[-1:],'consumes_xbyak_result':mode=='compare'}
 a=Image.open(out/('native-output-'+frame+'-compare')/'presented.png').convert('RGBA');b=Image.open(out/('native-output-'+frame+'-portable')/'presented.png').convert('RGBA');diff=ImageChops.difference(a,b)
 summary[frame]['native_vs_portable']={'bbox':diff.convert('RGB').getbbox(),'changed_pixels':sum(x!=y for x,y in zip(a.getdata(),b.getdata())),'max_channel_difference':max(v[1] for v in diff.getextrema()),'rgba_equal':a.tobytes()==b.tobytes()}
summary['binary_sha256']=hashlib.sha256((src/'t5_srt_parity').read_bytes()).hexdigest();summary['historical_gate_repeated']=False
shutil.copy2(src/'native-output-results.json',out/'native-output-results.json');(out/'native-vs-portable.json').write_text(json.dumps(summary,indent=2));print(json.dumps(summary,indent=2))
