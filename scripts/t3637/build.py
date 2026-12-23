"""Targeted profiler OFF and single-member libgcc build. Run under Ubuntu WSL.
python3 scripts/t3637/build.py --work /home/icasula/me1-build/t3637 --output /mnt/v/masseffect/me1-sw2/out/t3637
Never invokes historical preparers, regenerates corpus, or installs SDK files.
"""
import argparse, hashlib, json, os, shutil, struct, subprocess
from pathlib import Path

R = Path('/mnt/v/masseffect/me1-sw2')
HERE = Path(__file__).resolve().parent
TC = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
P = 'runtime/switch/profiler/'
PIN = '7b03bfb361cdf2e60a0d4323da28db232cdb5483'
ADAPTER = '9f3e300b5535c1493ac01b1fd783204652d9791f'

def sha(p):
    with Path(p).open('rb') as f: return hashlib.file_digest(f, 'sha256').hexdigest()

def run(cmd): return subprocess.check_output(list(map(str, cmd)), stderr=subprocess.STDOUT)
def blob(commit, path): return run(['git', '--git-dir='+str(R/'.git'), 'show', commit+':'+path])
def save(p, data): p.write_text(json.dumps(data, indent=2)+'\n')

def elf(path):
    b=path.read_bytes(); h=struct.unpack_from('<16sHHIQQQIHHHHHH',b)
    rows=[struct.unpack_from('<IIQQQQIIQQ',b,h[6]+i*h[11]) for i in range(h[12])]
    names=rows[h[13]]; strings=b[names[4]:names[4]+names[5]]
    def name(at): return strings[at:].split(b'\0',1)[0].decode()
    return {name(s[0]): b[s[4]:s[4]+s[5]] for s in rows if s[2]&2 and s[1]!=8}

def symbols(path):
    return sorted(' '.join(x.split()[1:]) for x in run([TC+'nm','-g','--defined-only',path]).decode().splitlines())

def main():
    ap=argparse.ArgumentParser();ap.add_argument('--work',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);a=ap.parse_args()
    w=a.work.resolve();w.mkdir(parents=True,exist_ok=False);o=a.output.resolve();o.mkdir(parents=True,exist_ok=True)
    src=w/'source';src.mkdir(); sources={}
    def extract(c,p):
        dest=src/p;dest.parent.mkdir(parents=True,exist_ok=True);data=blob(c,p);dest.write_bytes(data)
        sources[str(dest)]=dict(commit=c,path=p,sha256=sha(dest),blob_sha256=hashlib.sha256(data).hexdigest());return dest
    for n in ['profiler.c','profiler.h','capture.c','capture.h','bridge.S']: extract(PIN,P+n)
    # All six profiler files are identical in the two fixed producer commits.
    for n in ['profiler.c','profiler.h','capture.c','capture.h','bridge.S','switch_capture.c']: assert blob(PIN,P+n)==blob(ADAPTER,P+n),n
    extract(ADAPTER,P+'switch_capture.c')
    for n in ['guest_context.h','guest_context_abi.h']: extract(ADAPTER,'runtime/bare/'+n)
    old=Path('/home/icasula/e2-t1214-profiler/out/t1214/off')
    config=json.loads((old/'configuration.json').read_text());original=old/'libguest_profiler_switch.a'
    assert sha(original)==config['library_sha256']=='858187e103fa22767be0ed3735867f8a4d73fdc36663c4550e7473dd2ea315bf'
    assert (config['enabled'],config['depth'],config['records'],config['delay_seconds'],config['duration_seconds'],config['hz'])==(False,512,8192,180,45,100)
    assert sha(R/'out/t1205/switch/commands.json')=='ac97dcf2be229bbd292dd389080fb422544ae2a0d268386694ba4d47754c5465'
    flags=json.loads((R/'out/t1205/switch/commands.json').read_text())['flags']
    flags=[x for x in flags if not x.startswith('-I')]+['-I'+str(src/P),'-I'+str(src/'runtime/bare'),'-I/opt/devkitpro/libounce/include','-I/opt/devkitpro/portlibs/switch/include']
    rows=[]; sdk={}
    members=run([TC+'ar','t',original]).decode().splitlines()
    assert members==['profiler.c.o','bridge.S.o','capture.c.o','switch_capture.c.o']
    for member in members:
        n=member[:-2]; target=o/member;dep=w/(member+'.d')
        if n=='switch_capture.c':
            # Retain exact adapter configuration, SDK precedence and definitions.
            af=config['command'][1:config['command'].index('-c')];af=[x for x in af if not x.startswith('-I') or '/opt/devkitpro/' in x]
            af+=['-I'+str(src/P),'-I'+str(src/'runtime/bare')]
        else: af=flags
        cmd=[TC+'gcc',*af,'-MD','-MF',dep,'-c',src/(P+n),'-o',target]
        (o/(member+'.log')).write_bytes(run(cmd))
        original_object=w/('original-'+member);original_object.write_bytes(run([TC+'ar','p',original,member]));assert sha(original_object)==config['members'][member]
        current=elf(target);baseline=elf(original_object)
        differences=sorted(k for k in set(current)|set(baseline) if current.get(k)!=baseline.get(k))
        assert symbols(target)==symbols(original_object),(member,'exported symbol ABI')
        # Loaded section differences are material and must not silently pass.
        assert not differences,(member,differences)
        deps=dep.read_text().replace('\\\n',' ').split(':',1)[1].split(); dependencies=[]
        for path in deps:
            f=Path(path).resolve(); digest=sha(f);dependencies.append(dict(path=str(f),sha256=digest))
            if str(f) not in sources: sdk[str(f)]=digest
        row=dict(member=member,command=list(map(str,cmd)),source=sources[str(src/(P+n))],dependencies=dependencies,sha256=sha(target),historical_sha256=sha(original_object),binary_equal=sha(target)==sha(original_object),allocated_sections_equal=True,defined_symbols_equal=True)
        save(o/(member+'.receipt.json'),row);rows.append(row)
    library=o/'libguest_profiler_switch.a';run([TC+'ar','rcs',library,*[o/m for m in members]])
    assert run([TC+'ar','t',library]).decode().splitlines()==members
    for m in members: assert run([TC+'ar','p',library,m])==(o/m).read_bytes()
    # Direct CPU/QEMU contracts: capture lifecycle and full register bridge ABI.
    test=src/'tests/t1205';
    for n in ['switch/gate.c','fixture.s','fixture_wrapper.S','gate.c','transform.py']:extract(PIN,'tests/t1205/'+n)
    import importlib.util
    spec=importlib.util.spec_from_file_location('transform',test/'transform.py');mod=importlib.util.module_from_spec(spec);spec.loader.exec_module(mod)
    fixture=w/'fixture.s';fixture.write_text(mod.transform((test/'fixture.s').read_text(),{'fixture_sample'})[0])
    cf=['-O2','-static','-pthread','-DPF_DEPTH=512','-DPF_RECORDS=8192','-I'+str(src/P)]
    run(['aarch64-linux-gnu-gcc',*cf,src/(P+'profiler.c'),src/(P+'capture.c'),test/'switch/gate.c','-o',w/'gate'])
    logs=[]
    for mode in range(5): logs.append(run(['qemu-aarch64-static',w/'gate',str(mode),w/('capture-'+str(mode)+'.bin')]).decode())
    run(['aarch64-linux-gnu-gcc',*cf,src/(P+'profiler.c'),src/(P+'bridge.S'),fixture,test/'fixture_wrapper.S',test/'gate.c','-o',w/'abi'])
    for mode in range(2): logs.append(run(['qemu-aarch64-static',w/'abi',str(mode)]).decode())
    (o/'contracts.log').write_text('\n'.join(logs))
    # T1417 helper compiles baseline then patched unwind-dw2 only; no install.
    libwork=w/'libgcc';tar=R/'out/t1417-unwinder-nosve/sources/gcc-15.2.0.tar.xz'
    (o/'libgcc-build.log').write_bytes(run(['python3',HERE/'libgcc/build.py',libwork,'--tarball',tar]))
    lr=json.loads((libwork/'receipt.json').read_text());assert lr['changed_members']==['unwind-dw2.o/'] and lr['unchanged_members']==407 and lr['baseline_executable_sections_identical']
    for n in ['libgcc.a','unwind-dw2.o','baseline.o','original.o','receipt.json','members.json','isa.dis']:
        dest=o/'libgcc'/n;dest.parent.mkdir(exist_ok=True);shutil.copy2(libwork/n,dest)
    save(o/'receipt.json',dict(status='PASS_TARGETED_REBUILD',profiler=rows,profiler_sha256=sha(library),sources=sources,sdk_dependencies=sdk,toolchain_sha256=sha(Path(TC+'gcc')),libgcc=lr,libgcc_recipe_sha256=sha(HERE/'libgcc/build.py'),configuration=config,contracts='QEMU capture modes 0..4 and GPR/SIMD/NZCV/FPCR/FPSR ABI modes 0..1 PASS',limitations='SDK headers pinned by bytes, not rebuilt; baseline executable equality and member isolation do not reproduce SDK compiler build. No Switch graphical or final-link validation. Debug paths can differ.'))
    run(['python3',HERE/'verify.py',o])
    print('PASS targeted profiler OFF (4 members), QEMU contracts, libgcc (1/408 replaced)',flush=True)

if __name__=='__main__': main()
