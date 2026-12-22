#!/usr/bin/env python3
import subprocess, sys, time
from pathlib import Path
root=Path(__file__).resolve().parents[1]
out=Path(sys.argv[3]);out.mkdir(parents=True,exist_ok=False)
while subprocess.run(['pgrep','-x','qemu-aarch64-st'],stdout=subprocess.DEVNULL).returncode==0:time.sleep(5)
with (out/'requirements.log').open('w') as f:
 subprocess.run(['bash',str(root/'tests/e2_videocore_bridge/run_requirements.sh'),str(out/'unit')],cwd=root,stdout=f,stderr=subprocess.STDOUT,check=True)
# e2_t8b_all creates its own evidence directory.
subprocess.run([sys.executable,str(root/'scripts/e2_t8b_all.py'),sys.argv[1],sys.argv[2],str(out/'gate')],check=True)
