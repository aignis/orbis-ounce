"""Run isolated behavioral contracts against a frozen copy of the HLE C source."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

CASES=['strlen','memcpy','strncpy-padding','strcpy-terminator','strcpy-unused-rdx',
       'memmove-overlap-right','memmove-overlap-left','malloc-small','calloc-small',
       'malloc-overflow','calloc-overflow','audit-errno','audit-stdio','audit-unimpl-enosys','audit-msgdialog','audit-savedata-create','audit-getstack']

def main():
    root=Path(__file__).resolve().parents[1]
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--candidate',type=Path,default=root/'runtime/bare/libc_shims.c')
    ap.add_argument('--out',type=Path,default=root/'out/codex-hle')
    args=ap.parse_args()
    runs=args.out.resolve()/'runs';runs.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=runs))
    data=args.candidate.read_bytes();(out/'candidate.c').write_bytes(data)
    fixture=(root/'tests/hle/libc_contract.c').read_bytes();(out/'contract.c').write_bytes(fixture)
    report=dict(source=str(args.candidate.resolve()),source_sha256=hashlib.sha256(data).hexdigest(),contract_sha256=hashlib.sha256(fixture).hexdigest(),artifact_directory=str(out),cases=[],production_modified=False,game_data_used=False)
    clang=shutil.which('clang') or 'C:/Program Files/LLVM/bin/clang.exe'
    try:
        result=subprocess.run([clang,'-std=c11','-O2','-fno-builtin','-Wall','-Wextra','-Werror','-Wno-unused-variable','-Wno-unused-but-set-global','-D_CRT_SECURE_NO_WARNINGS',str(out/'contract.c'),str(out/'candidate.c'),'-o',str(out/'contract.exe')],capture_output=True,text=True)
        (out/'build.log').write_text(result.stdout+result.stderr,encoding='utf8')
        if result.returncode: raise RuntimeError('compile failed; see build.log')
        for name in CASES:
            try:
                result=subprocess.run([str(out/'contract.exe'),name],capture_output=True,text=True,timeout=5)
                passed=result.returncode==0 and name+': PASS' in result.stdout
                item=dict(case=name,result='PASS' if passed else 'FAIL',exit_code=result.returncode,stdout=result.stdout,stderr=result.stderr)
            except subprocess.TimeoutExpired:
                item=dict(case=name,result='TIMEOUT')
            report['cases'].append(item)
            print(name+': '+item['result'])
        report['result']='PASS' if all(x['result']=='PASS' for x in report['cases']) else 'FAIL'
    except (OSError,RuntimeError) as exc:
        report.update(result='ERROR',error=str(exc))
    (out/'verification.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    print('artifacts: '+str(out))
    return 0 if report['result']=='PASS' else 1

if __name__=='__main__':raise SystemExit(main())
