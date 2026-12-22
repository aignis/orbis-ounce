"""Paired ext4 spin-stub A/B; optional counters are identical classifications.
All sources/builds/logs stay below --dir (default ~/e1-spin-fastpath/ab).
The parent control only gains compile-time diagnostic counters; no quota change.
"""
import argparse,difflib,hashlib,json,os,re,subprocess,sys,tarfile,time
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
PARENT='4aee65cfdaccd14a425e5a3d6409210d70e89039'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run_logged(command,path,cwd=None):
 with path.open('w') as log:r=subprocess.run(command,cwd=cwd,stdout=log,stderr=subprocess.STDOUT)
 if r.returncode:raise RuntimeError(str(command)+' failed; see '+str(path))
def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('--dir',type=Path,default=Path.home()/'e1-spin-fastpath/ab')
 p.add_argument('--artifacts',type=Path,default=Path('/mnt/v/masseffect/me1-sw2/out/combined-hle-stall-review-v1/sources'))
 p.add_argument('--map',type=Path,default=Path('/mnt/v/masseffect/me1-sw2/out/t1-integration-generic-cpu.map'))
 p.add_argument('--image',type=Path,default=Path('/mnt/v/masseffect/me1-sw2/out/lift/guest_image.bin'))
 a=p.parse_args();base=a.dir.resolve();assert '/tmp' not in str(base)
 base.mkdir(parents=True,exist_ok=False)
 if subprocess.check_output(['stat','-f','-c','%T',str(base)],text=True).strip() not in ('ext2/ext3','ext4'):raise RuntimeError('ext4 required')
 revision=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
 control=base/'parent-src';control.mkdir()
 archive=base/'parent.tar'
 with archive.open('wb') as f:subprocess.run(['git','archive',PARENT],cwd=ROOT,stdout=f,check=True)
 with tarfile.open(archive) as tar:tar.extractall(control,filter='data')
 # Instrument the control's C helper with exactly the same fast/slow predicate.
 # This is the only control runtime overlay; the original 704B stub is unchanged.
 path=control/'runtime/switch/source/lift_threads.c';original=path.read_text();s=original
 marker='static unsigned g_hle_depth[THREAD_MAX + 1];'
 declarations='#ifdef LIFT_SPIN_BENCH_COUNTERS\nunsigned long long lift_spin_fast_hits __attribute__((visibility("hidden")));\nunsigned long long lift_spin_slow_calls __attribute__((visibility("hidden")));\n#endif\n'
 assert s.count(marker)==1;s=s.replace(marker,declarations+marker)
 marker='    (void)g; (void)rsp; (void)site; (void)rdi;\n    lift_quota_tick();'
 instrument='    (void)g; (void)rsp; (void)site; (void)rdi;\n#ifdef LIFT_SPIN_BENCH_COUNTERS\n    if (g_quota_left > 1u) lift_spin_fast_hits++;\n    else lift_spin_slow_calls++;\n#endif\n    lift_quota_tick();'
 assert s.count(marker)==1;s=s.replace(marker,instrument);path.write_text(s)
 (base/'control-counters.patch').write_text(''.join(difflib.unified_diff(original.splitlines(True),s.splitlines(True),fromfile='parent/lift_threads.c',tofile='diagnostic-control/lift_threads.c')))
 rows=[]
 for label,source,rev in (('control',control,PARENT+'+diagnostic-counters'),('fast',ROOT,revision)):
  command=[sys.executable,str(ROOT/'scripts/e2_ext4_bench.py'),'--root',str(source),'--artifacts',str(a.artifacts),'--map',str(a.map),'--image',str(a.image),'--dir',str(base/label),'--revision',rev,'--spin-stats','setup']
  print('BUILD',label,flush=True);run_logged(command,base/(label+'-setup.log'))
  row=json.loads((base/label/'build.json').read_text());row['label']=label;rows.append(row)
 (base/'builds.json').write_text(json.dumps(rows,indent=2)+'\n')
 for label in ('control','fast'):
  # Explicit user-requested ps check, plus the actual static-QEMU comm check.
  checks=[]
  for cmd in (['ps','-C','qemu-aarch64','-o','pid,args'],['pgrep','-x','qemu-aarch64-st']):
   r=subprocess.run(cmd,capture_output=True,text=True);checks.append(dict(command=cmd,rc=r.returncode,stdout=r.stdout,stderr=r.stderr))
  (base/(label+'-before-ps.json')).write_text(json.dumps(checks,indent=2))
  while checks[0]['rc']==0 or checks[1]['rc']==0:
   print('QEMU_BUSY waiting before',label,flush=True);time.sleep(5)
   checks=[dict(rc=subprocess.run(cmd,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL).returncode) for cmd in (['ps','-C','qemu-aarch64','-o','pid,args'],['pgrep','-x','qemu-aarch64-st'])]
  assert all(x['rc']==1 for x in checks),checks
  print('RUN',label,flush=True)
  command=[sys.executable,str(ROOT/'scripts/e2_ext4_bench.py'),'--dir',str(base/label),'--series','spin','--seconds','900','--wait-free','on']
  run_logged(command,base/(label+'-driver.log'))
  run=base/label/'ab-spin-on/0';r=json.loads((run/'result.json').read_text());text=(run/'qemu.log').read_text()
  assert r['ime_data'] and r['ime_seconds'] and not any(r['failures'].values()) and not r['contaminated_pids'],r
  assert 'IME_NAME opened' in text and r['returncode']==124
  final=re.search(r'E1_SPIN_FINAL fast_hits=(\d+) slow_calls=(\d+)',text);assert final
  r['spin_fast_hits'],r['spin_slow_calls']=map(int,final.groups())
  assert r['spin_fast_hits']>0 and r['spin_slow_calls']>0
  samples=[tuple(map(int,x)) for x in re.findall(r'E2_PROGRESS mono_ns=(\d+) blocks=(\d+) flips=(\d+) fast=(\d+)',text)]
  state=None;since=0;flat=0
  for now,blocks,flips,fast in samples:
   if (blocks,flips)!=state:state=(blocks,flips);since=now
   flat=max(flat,(now-since)/1e9)
  assert flat<60;r['max_flat_seconds']=flat
  r['label']=label;r['exe_sha256']=sha(run/'lift-host');r['image_sha256']=sha(run/'guest_image.bin')
  (base/(label+'-verified.json')).write_text(json.dumps(r,indent=2)+'\n')
  print('PASS',label,r['ime_seconds'],r['ime_data'],'spin',r['spin_fast_hits'],r['spin_slow_calls'],flush=True)
 off=json.loads((base/'control-verified.json').read_text());on=json.loads((base/'fast-verified.json').read_text())
 assert off['image_sha256']==on['image_sha256']
 report=dict(status='PASS',parent=PARENT,variant=revision,control=off,fast=on,speedup=off['ime_seconds']/on['ime_seconds'],reduction_pct=100*(1-on['ime_seconds']/off['ime_seconds']),historical_seconds=540.950604,historical_ratio=540.950604/on['ime_seconds'],diagnostics='Both builds include LIFT_SPIN_BENCH_COUNTERS; fast adds four integer counter instructions. Slow calls mean exhausted quota, not necessarily actual yield. Production omits counters.')
 (base/'verified-results.json').write_text(json.dumps(report,indent=2)+'\n');print('AB_PASS',report['speedup'],report['reduction_pct'],flush=True)
if __name__=='__main__':main()
