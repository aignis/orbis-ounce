#!/usr/bin/env python3
import os, subprocess, sys, time
from pathlib import Path
base=Path(sys.argv[1]).resolve();out=base/'dispatch-test';out.mkdir(exist_ok=False)
def wait_free():
 while subprocess.run(['pgrep','-x','qemu-aarch64-st'],stdout=subprocess.DEVNULL).returncode==0:time.sleep(5)
for tier in (0,1):
 wait_free()
 env=['ME1_VC_DISPATCH_TEST=1','ME1_FAST_HLE=1',f'ME1_FAST_TIER2={tier}',f'ME1_GUEST_IMAGE={base}/guest_image.bin']
 cmd=['qemu-aarch64-static','-cpu','max']
 for x in env:cmd.extend(['-E',x])
 cmd.append(str(base/'mock-build/lift-host'))
 p=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=60)
 (out/f'tier{tier}.log').write_text(p.stdout)
 if p.returncode or 'VC_DISPATCH_PASS' not in p.stdout:raise SystemExit(f'tier {tier} failed rc={p.returncode}; see {out}/tier{tier}.log')
 lines=[x for x in p.stdout.splitlines() if x.startswith('VC_MOCK_INVALIDATE ')]
 if lines or 'VC_MOCK_FILTERED 5' not in p.stdout:raise SystemExit(f'tier {tier}: heap invalidations were not all filtered')
 (out/f'tier{tier}.trace').write_text('\n'.join(lines)+'\n')
if (out/'tier0.trace').read_bytes()!=(out/'tier1.trace').read_bytes():raise SystemExit('invalidation mismatch')
print('VC_DISPATCH_BOTH_MATCH')
