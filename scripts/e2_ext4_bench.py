#!/usr/bin/env python3
"""Prepare and run isolated QEMU benchmarks on ext4; never writes the source/data tree."""
import argparse, hashlib, json, os, re, shutil, signal, subprocess, time
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
def sha(p):
 h=hashlib.sha256()
 with p.open('rb') as f:
  for b in iter(lambda:f.read(1024*1024),b''):h.update(b)
 return h.hexdigest()
def sub(p, old, new):
 s=p.read_text();
 if s.count(old)!=1: raise RuntimeError(f'unexpected source: {p}, occurrences={s.count(old)}')
 p.write_text(s.replace(old,new))
def ensure_free():
 p=subprocess.run(['pgrep','-x','qemu-aarch64-st'],capture_output=True,text=True)
 if p.returncode==0: raise SystemExit('QEMU_BUSY pids='+p.stdout.strip().replace('\n',','))
 if p.returncode!=1: raise SystemExit('pgrep failed')
def setup(a):
 base=a.dir.resolve()
 if base.exists(): raise SystemExit('work directory already exists')
 if subprocess.check_output(['stat','-f','-c','%T',str(base.parent)],text=True).strip() not in ('ext2/ext3','ext4'):raise SystemExit('work directory must be on ext4')
 base.mkdir(parents=True);src=base/'src';art=base/'artifacts';src.mkdir();art.mkdir()
 for p in ('runtime/host','runtime/bare','runtime/switch/source','tools','scripts'):
  shutil.copytree(a.root/p,src/p,ignore=shutil.ignore_patterns('build','__pycache__'))
 for p in ('out/lift-gen','out/pd3-gen','out/codex-imports/final'):
  shutil.copytree(a.artifacts/p,art/p)
 cpu=[x for x in re.findall(r'^LOAD (.+)$',a.map.read_text(),re.M) if re.search(r'code_\d+\.o$|guest_modules_synth.o$',x)]
 if len(cpu)!=466 or len({Path(x).name for x in cpu})!=466:raise RuntimeError('corpus identity/count mismatch')
 obj=base/'corpus';obj.mkdir();names=[]
 for name in cpu:
  p=Path(name); dest=obj/p.name;shutil.copyfile(p,dest);names.append(str(dest))
 shutil.copyfile(a.image,base/'guest_image.bin')
 g=src/'runtime/bare/gnm/gnm_driver.c'
 gs=g.read_text()
 begin=gs.index('        me1_log("[vo] SubmitFlip n=", vo_flips);')
 end=gs.index('#if !defined(__SWITCH__)',begin)
 gs=gs[:begin]+'        (void)changed; /* counters sampled separately; suppress per-flip log */\n'+gs[end:]
 g.write_text(gs)
 d=src/'runtime/switch/source/lift_dispatch.c'
 sub(d,'uint64_t me1_diag_block(uint64_t block) { lift_quota_tick(); return block; }', 'volatile uint64_t e2_guest_blocks; uint64_t me1_diag_block(uint64_t block) { __atomic_fetch_add(&e2_guest_blocks,1,__ATOMIC_RELAXED); lift_quota_tick(); return block; }')
 h=src/'runtime/host/main.c';sub(h,'#include <sys/time.h>','#include <sys/time.h>\n#include <time.h>');sub(h,'static void host_sample(int signal_number, siginfo_t *info, void *context) {','extern volatile uint64_t e2_guest_blocks;\nextern uint64_t lift_render_flips(void);\nextern _Thread_local unsigned lift_fast_hle_calls;\nstatic void host_sample(int signal_number, siginfo_t *info, void *context) {\n    struct timespec e2_now; clock_gettime(CLOCK_MONOTONIC,&e2_now); dprintf(STDOUT_FILENO,"E2_PROGRESS mono_ns=%llu blocks=%llu flips=%llu fast=%u\\n",(unsigned long long)e2_now.tv_sec*1000000000ull+(unsigned long long)e2_now.tv_nsec,(unsigned long long)__atomic_load_n(&e2_guest_blocks,__ATOMIC_RELAXED),(unsigned long long)lift_render_flips(),__atomic_load_n(&lift_fast_hle_calls,__ATOMIC_RELAXED));')
 sub(h,'    if (uc->uc_mcontext.regs[28] == (uint64_t)(uintptr_t)guest)\n        host_sample_guest_stack(uc->uc_mcontext.regs[28], uc->uc_mcontext.regs[26]);','    (void)host_sample_guest_stack;')
 sub(h,'int main(void) {','int main(void) {\n    setvbuf(stdout, NULL, _IOLBF, 0);')
 if 'lift_fast_hle_calls' not in d.read_text():
  with h.open('a') as f:f.write('\nunsigned lift_fast_hle_calls; /* baseline without T7 */\n')
 io=src/'runtime/switch/source/lift_hle_io.c';sub(io,'    if (!spec || !*spec) return 0;','''    if (!spec || !*spec) {
        static int periodic = -1; static unsigned last_mask;
        if (periodic < 0) { const char *p=getenv("ME1_CROSS_PERIODIC"); periodic=p && *p==\'1\'; }
        if (!periodic) return 0;
        uint64_t elapsed=now_us()-t0;
        uint32_t mask=(elapsed % 5000000u < 500000u) ? ME1_PAD_CROSS : 0;
        if (mask != last_mask) { me1_pad_edge_count++; printf("PAD_PERIODIC us=%llu mask=0x%x\\n",(unsigned long long)elapsed,mask); last_mask=mask; }
        return mask;
    }''')
 sub(io,'    LIFT_DIAG_PUTS("IME_NAME opened backend=internal");', '    { extern volatile uint64_t e2_guest_blocks; extern uint64_t lift_render_flips(void); extern _Thread_local unsigned lift_fast_hle_calls; printf("E2_IME mono_us=%llu blocks=%llu flips=%llu fast=%u\\n",(unsigned long long)now_us(),(unsigned long long)__atomic_load_n(&e2_guest_blocks,__ATOMIC_RELAXED),(unsigned long long)lift_render_flips(),__atomic_load_n(&lift_fast_hle_calls,__ATOMIC_RELAXED)); }\n    LIFT_DIAG_PUTS("IME_NAME opened backend=internal");')
 if a.indirect_stats:
  hs=h.read_text().replace('extern volatile uint64_t e2_guest_blocks;', 'extern unsigned long long recomp_indirect_hits;\nextern _Thread_local unsigned long recomp_lookup_calls;\nextern volatile uint64_t e2_guest_blocks;',1)
  hs=hs.replace('    struct timespec e2_now;', '    dprintf(STDOUT_FILENO,"E2_INDIRECT hits=%llu slow=%lu\\n",__atomic_load_n(&recomp_indirect_hits,__ATOMIC_RELAXED),__atomic_load_n(&recomp_lookup_calls,__ATOMIC_RELAXED));\n    struct timespec e2_now;',1)
  hs=hs.replace('__atomic_load_n(&e2_guest_blocks,__ATOMIC_RELAXED)', '(__atomic_load_n(&e2_guest_blocks,__ATOMIC_RELAXED)+__atomic_load_n(&recomp_indirect_hits,__ATOMIC_RELAXED))')
  h.write_text(hs)
  ios=io.read_text().replace('extern volatile uint64_t e2_guest_blocks; extern uint64_t lift_render_flips', 'extern volatile uint64_t e2_guest_blocks; extern unsigned long long recomp_indirect_hits; extern uint64_t lift_render_flips',1)
  ios=ios.replace('__atomic_load_n(&e2_guest_blocks,__ATOMIC_RELAXED)', '(__atomic_load_n(&e2_guest_blocks,__ATOMIC_RELAXED)+__atomic_load_n(&recomp_indirect_hits,__ATOMIC_RELAXED))')
  io.write_text(ios)
 if a.spin_stats:
  hs=h.read_text()
  hs=hs.replace('extern volatile uint64_t e2_guest_blocks;', 'extern unsigned long long lift_spin_fast_hits,lift_spin_slow_calls;\nextern volatile uint64_t e2_guest_blocks;',1)
  marker='    struct timespec e2_now;'
  stats='    dprintf(STDOUT_FILENO,"E1_SPIN fast_hits=%llu slow_calls=%llu\\n",__atomic_load_n(&lift_spin_fast_hits,__ATOMIC_RELAXED),__atomic_load_n(&lift_spin_slow_calls,__ATOMIC_RELAXED));\n'
  assert marker in hs;h.write_text(hs.replace(marker,stats+marker,1))
  ios=io.read_text();marker='    LIFT_DIAG_PUTS("IME_NAME opened backend=internal");'
  stats='    { extern unsigned long long lift_spin_fast_hits,lift_spin_slow_calls; printf("E1_SPIN_FINAL fast_hits=%llu slow_calls=%llu\\n",__atomic_load_n(&lift_spin_fast_hits,__ATOMIC_RELAXED),__atomic_load_n(&lift_spin_slow_calls,__ATOMIC_RELAXED)); }\n'
  assert marker in ios;io.write_text(ios.replace(marker,stats+marker,1))
 cmd=['make','-j'+str(a.jobs),'all','BUILD='+str(base/'build'),'ARTIFACT_ROOT='+str(art),'CORPUS='+' '.join(names),'OODLE=1','HEAP=1','RENDER_STATS=1','IO_HLE=1','EXTRA_CFLAGS=-DLIFT_YIELD_QUOTA=4096'+(' -DLIFT_SPIN_BENCH_COUNTERS' if a.spin_stats else '')+(' -DLIFT_INDIRECT_STATS' if a.indirect_stats else ''),'HOST_ROOT='+str(a.game_root)]
 (base/'build').mkdir();t=time.monotonic()
 with (base/'build.log').open('w') as log:r=subprocess.run(cmd,cwd=src/'runtime/host',stdout=log,stderr=subprocess.STDOUT)
 result={'source_root':str(a.root.resolve()),'source_revision':a.revision,'overlays':{str(x.relative_to(src)):sha(x) for x in (d,h,io,g)},'command':cmd,'rc':r.returncode,'elapsed_s':time.monotonic()-t,'image_sha256':sha(base/'guest_image.bin'),'linker':'aarch64-linux-gnu-ld.bfd','corpus_count':len(names),'map_sha256':sha(a.map)}
 if r.returncode==0:result['exe_sha256']=sha(base/'build/lift-host')
 (base/'build.json').write_text(json.dumps(result,indent=2));print('BUILD',json.dumps(result),flush=True)
 if r.returncode:raise SystemExit(r.returncode)
def wait_idle():
 while True:
  p=subprocess.run(['pgrep','-x','qemu-aarch64-st'],capture_output=True,text=True)
  if p.returncode==1:
   time.sleep(3); p=subprocess.run(['pgrep','-x','qemu-aarch64-st'],capture_output=True,text=True)
   if p.returncode==1:return
  if p.returncode not in (0,1):raise RuntimeError('pgrep failed')
  time.sleep(5)

def run_group(base, label, modes, seconds, until_ime=False, wait_free=False):
 if wait_free: wait_idle()
 ensure_free()
 procs=[]; start=time.monotonic(); contaminated=[]; next_audit=start
 for i, mode in enumerate(modes):
  d=base/label/str(i);d.mkdir(parents=True,exist_ok=False)
  shutil.copyfile(base/'guest_image.bin',d/'guest_image.bin');shutil.copyfile(base/'build/lift-host',d/'lift-host');os.chmod(d/'lift-host',0o755)
  env=dict(ME1_ENTRY='0x80',ME1_YIELD_QUOTA='4096',ME1_HLE_LIMIT='0',ME1_STOP_AT_PLACEHOLDER='0',ME1_HEAP_ALLOC='1',ME1_RENDER_STATS='0',ME1_SAMPLE_MS='1000',ME1_CROSS_PERIODIC='1',ME1_FAST_HLE=str(mode),ME1_GUEST_IMAGE=str(d/'guest_image.bin'))
  cmd=['qemu-aarch64-static','-cpu','max']
  for key,value in env.items():cmd+=['-E',key+'='+value]
  cmd += [str(d/'lift-host')];log=(d/'qemu.log').open('w');t=time.monotonic()
  mono_start_us=time.monotonic_ns()//1000
  proc=subprocess.Popen(cmd,cwd=d,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
  procs.append(dict(proc=proc,log=log,dir=d,mode=mode,start=t,mono_start_us=mono_start_us,cmd=cmd,ime=None,ime_data=None,end=None,read_offset=0,tail=''))
 while True:
  now=time.monotonic()
  if now >= next_audit:
   probe=subprocess.run(['pgrep','-x','qemu-aarch64-st'],capture_output=True,text=True)
   if probe.returncode not in (0,1): raise RuntimeError('pgrep failed during run')
   others=set(map(int,probe.stdout.split()))-{x['proc'].pid for x in procs}
   if others:
    contaminated=sorted(others);print('QEMU_CONFLICT',label,contaminated,flush=True)
    for item in procs:
     if item['proc'].poll() is None:os.killpg(item['proc'].pid,signal.SIGINT)
   next_audit=now+1.0
  for item in procs:
   logpath=item['dir']/'qemu.log'
   with logpath.open(errors='replace') as f:
    f.seek(item['read_offset']);chunk=f.read();item['read_offset']=f.tell()
   joined=item['tail']+chunk
   match=re.search(r'E2_IME mono_us=(\d+) blocks=(\d+) flips=(\d+) fast=(\d+)',joined)
   item['tail']=joined[-1000:]
   if item['ime'] is None and match:
    wall,blocks,flips,fast=map(int,match.groups());item['ime']=(wall-item['mono_start_us'])/1e6;item['ime_data']=dict(blocks=blocks,flips=flips,fast_calls=fast);print('IME',label,item['mode'],round(item['ime'],3),item['ime_data'],flush=True)
   if item['proc'].poll() is not None and item['end'] is None:item['end']=now
   if item['proc'].poll() is None and (now-item['start']>=seconds or (until_ime and item['ime'] is not None)):
    os.killpg(item['proc'].pid,signal.SIGINT)
  if all(item['proc'].poll() is not None for item in procs):break
  if now-start>seconds+15:
   for item in procs:
    if item['proc'].poll() is None:os.killpg(item['proc'].pid,signal.SIGKILL)
  time.sleep(0.25)
 result=[]
 for item in procs:
  item['log'].close(); text=(item['dir']/'qemu.log').read_text(errors='replace'); samples=[tuple(map(int,x)) for x in re.findall(r'E2_PROGRESS mono_ns=(\d+) blocks=(\d+) flips=(\d+) fast=(\d+)',text)]
  failures={term:len(re.findall(term,text)) for term in ('UNMAPPED','BAD_FREE','STACK_CHK')}
  last=samples[-1] if samples else (0,0,0,0)
  span=(samples[-1][0]-samples[0][0])/1e9 if len(samples)>1 else 0
  row=dict(contaminated_pids=contaminated,mode=item['mode'],returncode=item['proc'].returncode,ime_seconds=item['ime'],ime_data=item['ime_data'],samples=len(samples),blocks=last[1],flips=last[2],fast_calls=last[3],sample_span_s=span,blocks_per_s=(samples[-1][1]-samples[0][1])/span if span>0 else None,flips_per_s=(samples[-1][2]-samples[0][2])/span if span>0 else None,seconds=(item['end'] or time.monotonic())-item['start'],failures=failures,command=item['cmd'],log_sha256=sha(item['dir']/'qemu.log'))
  (item['dir']/'result.json').write_text(json.dumps(row,indent=2));result.append(row)
 (base/label/'summary.json').write_text(json.dumps(result,indent=2));print('DONE',label,json.dumps(result),flush=True)
 if contaminated: raise SystemExit('QEMU_CONFLICT: measurements invalid, other process left running')
 return result

def report(base, series, off_series, on_series):
 paths=[f'scale-{series}-1/0',f'scale-{series}-2/0',f'scale-{series}-2/1',f'ab-{off_series}-off/0',f'ab-{on_series}-on/0']
 rows=[]
 for rel in paths:
  d=base/rel;r=json.loads((d/'result.json').read_text());log=d/'qemu.log';text=log.read_text(errors='replace')
  if sha(log)!=r['log_sha256'] or r['contaminated_pids'] or r['returncode']!=124: raise SystemExit('Invalid run: '+rel)
  if any(x in text for x in ('UNMAPPED','BAD_FREE','STACK_CHK')):raise SystemExit('Regression marker: '+rel)
  r['exe_sha256']=sha(d/'lift-host');r['image_sha256']=sha(d/'guest_image.bin');r['presses']=len(re.findall(r'PAD_PERIODIC us=\d+ mask=0x4000',text));r['name']=rel;rows.append(r)
 if len({r['exe_sha256'] for r in rows})!=1 or len({r['image_sha256'] for r in rows})!=1:raise SystemExit('Unequal exe/image inputs')
 if any(r['samples']<2 for r in rows):raise SystemExit('Missing samples')
 if any(r['seconds']<59 or r['sample_span_s']<55 for r in rows[:3]):raise SystemExit('Incomplete 60-second scale run')
 off,on=rows[3:]
 if not off['ime_data'] or not on['ime_data'] or off['ime_data']['fast_calls'] or not on['ime_data']['fast_calls'] or not off['presses'] or not on['presses']:raise SystemExit('Missing IME, periodic input or fast-path evidence')
 if off['ime_seconds']<=0 or on['ime_seconds']<=0:raise SystemExit('Invalid IME timestamps')
 for r in rows:
  print(f"{r['name']}: flips/s={r['flips_per_s']:.3f} blocks/s={r['blocks_per_s']:.1f} IME={r['ime_seconds']} data={r['ime_data']} presses={r['presses']}")
 print(f"speedup={off['ime_seconds']/on['ime_seconds']:.4f} reduction_pct={100*(1-on['ime_seconds']/off['ime_seconds']):.3f}")
 print(f"parallel_per_instance={(rows[1]['flips_per_s']+rows[2]['flips_per_s'])/2/rows[0]['flips_per_s']:.4f} parallel_aggregate={(rows[1]['flips_per_s']+rows[2]['flips_per_s'])/rows[0]['flips_per_s']:.4f}")
 (base/'verified-results.json').write_text(json.dumps(rows,indent=2));print('REPORT_PASS')

def main():
 p=argparse.ArgumentParser();p.add_argument('--root',type=Path,default=ROOT);p.add_argument('--artifacts',type=Path);p.add_argument('--map',type=Path);p.add_argument('--image',type=Path);p.add_argument('--game-root',type=Path,default=Path('/mnt/v/masseffect/UP0006-CUSA19500_00-METR000000000000-A0100-V0100/ME1'));p.add_argument('--dir',type=Path,required=True);p.add_argument('--jobs',type=int,default=4);p.add_argument('--revision',default='unrecorded');p.add_argument('--seconds',type=int,default=900);p.add_argument('--series',default='r2');p.add_argument('--off-series');p.add_argument('--on-series');p.add_argument('--wait-free',action='store_true');p.add_argument('--spin-stats',action='store_true');p.add_argument('--indirect-stats',action='store_true');p.add_argument('action',choices=['setup','scale','ab','all','on','off','report']);a=p.parse_args()
 if a.action=='report':
  report(a.dir,a.series,a.off_series or a.series,a.on_series or a.series)
 elif a.action=='setup':
  if not all((a.artifacts,a.map,a.image)):p.error('setup requires --artifacts, --map and --image')
  setup(a)
 else:
  if a.action in ('scale','all'):
   run_group(a.dir,'scale-'+a.series+'-1',[0],60,wait_free=a.wait_free);run_group(a.dir,'scale-'+a.series+'-2',[0,0],60,wait_free=a.wait_free)
  if a.action in ('ab','all','off'):
   run_group(a.dir,'ab-'+a.series+'-off',[0],a.seconds,True,wait_free=a.wait_free)
  if a.action in ('ab','all','on'):
   run_group(a.dir,'ab-'+a.series+'-on',[1],a.seconds,True,wait_free=a.wait_free)
if __name__=='__main__':main()
