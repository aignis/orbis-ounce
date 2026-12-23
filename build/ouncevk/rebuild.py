#!/usr/bin/env python3
"""T3639: isolated offline reconstruction; no installed or historical output mutation."""
from pathlib import Path
import subprocess,os,json,hashlib,shutil,re,time,argparse
P=argparse.ArgumentParser();P.add_argument('--cache-identity',type=Path);P.add_argument('--root',default='/tmp/me1-build/t3639');P.add_argument('--output',default='/mnt/v/masseffect/me1-sw2/out/t3639');a=P.parse_args()
T=Path(a.root);O=Path(a.output);H=Path('/home/icasula/e2-ouncevk-va-reserve-06d7dbd');R=Path('/home/icasula/e3-ouncevk');C='68c926c2a31b6cf05e7c10df814d878ef84247cf'
if T.exists() or O.exists():raise SystemExit('Refuse existing root/output; choose fresh paths')
T.mkdir(parents=True);O.mkdir(parents=True,exist_ok=True);S=T/'source';B=T/'build';env=dict(os.environ);env.update(CARGO_NET_OFFLINE='true',TMPDIR=str(T),RUSTUP_TOOLCHAIN='nightly-2026-07-02');env.pop('CARGO_TARGET_DIR',None);env['PATH']=str(H/'cargo/bin')+':'+env['PATH'];env.update(CARGO_HOME=str(H/'cargo'),RUSTUP_HOME=str(H/'rustup'))
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def save(n,d): (O/n).write_text(json.dumps(d,indent=2)+'\n')
lock=json.loads((Path(__file__).parent/'inputs.lock.json').read_text())
for filename,expected in lock['files'].items():
 if sha(filename)!=expected: raise SystemExit('Pinned input changed: '+filename)
commands=[]
def run(cmd,name,cwd=None):
 commands.append(dict(command=list(map(str,cmd)),cwd=str(cwd or T)));save('commands.json',commands)
 with (O/(name+'.log')).open('w') as f:
  x=subprocess.run(list(map(str,cmd)),cwd=cwd or T,env=env,stdout=f,stderr=subprocess.STDOUT)
 if x.returncode:raise RuntimeError(name+' failed; see '+str(O/(name+'.log')))
def tree(p):return {str(x.relative_to(p)):sha(x) for x in sorted(p.rglob('*')) if x.is_file()}
start=time.time();inputs={}
for label,p in [('sdk',Path('/opt/devkitpro/libounce')),('scripts',H/'scripts'),('cross_include',H/'cross-include'),('host_tools',H/'src/build/host-tools/bin'),('crate_cache',H/'src/subprojects/packagecache')]:inputs[label]=dict(path=str(p),files=tree(p))
assert sha('/opt/devkitpro/libounce/lib/libounce.a')=='d61f7706841512fef961010114b56d226a0ac2d2a6c12287d2d65ddee929bd71'
save('inputs.json',inputs)
run(['git','clone','--shared','--no-checkout',R,S],'clone');run(['git','checkout','--detach',C],'checkout',S)
run(['python3',Path(__file__).parent/'verify_sources.py',S,C,O,'--materialize'],'materialize-blobs')
shutil.copytree(H/'src/subprojects/packagecache',S/'subprojects/packagecache',dirs_exist_ok=True)
# Keep historical tools and SDK read-only inputs; generate all target intermediates anew.
D=T/'scripts';D.mkdir()
for n in ['horizon.cross','rust.cross','host.ini','rustc-wrapper.sh','build-sysroot.sh','configure-native-headless.sh','build-host-tools.sh']:
 text=(H/'scripts'/n).read_text().replace(str(H/'src/switch2/toolchain/rust'),str(S/'switch2/toolchain/rust')).replace(str(H/'scripts'),str(D))
 (D/n).write_text(text);(D/n).chmod(0o755)
# Explicit nightly for all rust invocations; block Cargo network access.
run(['bash',D/'build-sysroot.sh'],'sysroot',S)
# configure script already expresses the historical options and target list.
# Direct setup and Ninja are separate so command graph/dependencies are recorded.
text=(D/'configure-native-headless.sh').read_text();text=text[:text.index('cd "$SRC"')]
text+='\nmeson setup --wrap-mode=nodownload "$CROSS_BUILD" "$SRC" "${options[@]}"\n'
(D/'configure-only.sh').write_text(text)
env.update(SRC=str(S),CROSS_BUILD=str(B),NATIVE_PREFIX=str(T/'host-tools'),HOST_BUILD=str(T/'host-build'),NVK_LIBOUNCE_NX='/opt/devkitpro/libounce')
run(['bash',D/'build-host-tools.sh'],'host-tools',S)
env['PATH']=str(T/'host-tools/bin')+':'+env['PATH']
run(['bash',D/'configure-only.sh'],'configure',S)
if a.cache_identity:run(['python3',Path(__file__).parent/'pin_cache_identity.py',B,a.cache_identity,O],'pin-cache-identity',S)
pack=Path('/mnt/v/masseffect/me1-sw2/out/t2602/package.sh').read_text().replace('/tmp/me1-build/t2602/build',str(B));(T/'package.sh').write_text(pack)
targets=['src/nouveau/vulkan/libnvk.a']+re.search('DRIVER_ARCHIVES="(.*?)"',pack,re.S)[1].split()
run(['ninja','-C',B,'-t','commands',*targets],'graph')
run(['ninja','-C',B,'-j','6',*targets],'compile')
run(['sh',T/'package.sh',O/'driver'],'package',S)
lib=O/'driver/lib/libouncevk.a';old=Path('/mnt/v/masseffect/me1-sw2/out/t2602/driver/lib/libouncevk.a');nm='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm'
def symbols(p):
 text=subprocess.check_output([nm,'-g','--defined-only',str(p)],text=True)
 return sorted(l.split()[-2:] for l in text.splitlines() if len(l.split())>=3)
assert symbols(lib)==symbols(old),'Export ABI mismatch'
save('exports.json',dict(identical=True,symbols=symbols(lib)))
save('generated.json',tree(B))
run(['python3',Path(__file__).parent/'audit.py',T,O],'audit')
run(['python3',Path(__file__).parent/'verify_sources.py',S,C,O],'source-identity')
save('result.json',dict(commit=C,library_sha256=sha(lib),library_bytes=lib.stat().st_size,seconds=time.time()-start,exports_identical=True,git_sha1=(B/'src/git_sha1.h').read_text(),old_git_sha1=(H/'src/build/native-headless/src/git_sha1.h').read_text(),limits=['SDK pinned by bytes; SDK source commit unavailable','Host generators rebuilt from the declared driver commit; system LLVM and SDK retained by hash']))
print('PASS',sha(lib),flush=True)



