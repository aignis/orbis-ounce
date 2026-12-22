from pathlib import Path
import json,hashlib,shutil,re

h=Path.home();r=h/'e3-t8-srt-parity-20261123';t=h/'e3-t8-videocore-20261123';project=Path('/mnt/v/masseffect/me1-sw2/out/wt-e3-t8-videocore');out=Path('/mnt/v/masseffect/me1-sw2/out/e3-t8-srt-20261123');out.mkdir(exist_ok=True)
summary={'status':'BLOCKED historical PNG hash gate; no further replay attempts','nro_bytes':(t/'nro/me1-t8-videocore-replay.nro').stat().st_size,'nro_sha256':(t/'nro/nro-sha256.txt').read_text(),'isa':json.loads((t/'nro/instruction-counts.json').read_text()),'switch_objects':117,'undefined_symbols':0,'sd_capture':'sdmc:/me1/flip_1686.me1cap','sd_fallback':'sdmc:/me1/flip_2268.me1cap','2268':'not run after historical hash failure'}
for mode in ['compare','portable']:
 source=r/('1686-'+mode);dest=out/('1686-'+mode);dest.mkdir(exist_ok=True)
 for log in ['stdout.log','stderr.log','xvfb.log']:shutil.copy2(source/log,dest/log)
 png=next(source.rglob('*.png'));shutil.copy2(png,dest/'presented.png');stats=re.findall(r'SRT_PARITY calls=(\d+) differences=(\d+) depth=(\d+)',(source/'stdout.log').read_text()+(source/'stderr.log').read_text())
 summary[mode]={'sha256':hashlib.sha256(png.read_bytes()).hexdigest(),'stats':stats[-1:]}
for file in ['results.json','instruction-counts.json','check-nro.log','patch-libgcc.log','nro-sha256.txt'] :shutil.copy2(t/'nro'/file,out/file)
shutil.copy2(r/'capture-results.json',out/'capture-results.json')
(out/'summary.json').write_text(json.dumps(summary,indent=2));(project/'dist').mkdir(exist_ok=True);shutil.copy2(t/'nro/me1-t8-videocore-replay.nro',project/'dist/me1-t8-videocore-replay.nro')
print(json.dumps(summary,indent=2))
