from pathlib import Path
import shutil,json,hashlib
project=Path('/mnt/v/masseffect/me1-sw2/out/wt-e3-t8b-tlsfix');root=Path.home()/'e3-t8b-tlsfix-library-20261123';out=Path('/mnt/v/masseffect/me1-sw2/out/e3-t8b-tlsfix-library-20261123');out.mkdir(exist_ok=True);(project/'dist').mkdir(exist_ok=True)
audit=json.loads((root/'tls-audit.json').read_text());assert audit['hardware_tls_count']==0 and audit['forbidden_count']==0;assert audit['sha256']==hashlib.sha256((root/'libshadps4_videocore_sw2.a').read_bytes()).hexdigest()
for name in ['tls-audit.json','summary.json','commands.json','archive-pending-symbols.json','bank-undefined.log','link-bank.log','defined-symbols.log','undefined-member-symbols.log']:shutil.copy2(root/name,out/name)
shutil.copy2(root/'libshadps4_videocore_sw2.a',project/'dist/libshadps4_videocore_sw2.a')
s=json.loads((root/'summary.json').read_text());assert hashlib.sha256((project/'dist/libshadps4_videocore_sw2.a').read_bytes()).hexdigest()==s['archive_sha256']; print('exported',out)
