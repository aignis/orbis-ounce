"""Regress the reviewed FP-fiber contract, including the actual linked object.

Linux/WSL, AArch64 GCC/QEMU. Probe/caller are reused from the Investigator's
inv-fp-fibers-0deedb7 bank. Guest entry is a C fixture, not the full HLE bridge.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--out', type=Path, required=True)
p.add_argument('--object', type=Path, required=True)
p.add_argument('--elf', type=Path, required=True)
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
fixture = root / 'runtime/switch/test/fp_fibers'
source = root / 'runtime/switch/source/lift_threads.c'
asm = (root / 'runtime/bare/threads.S').read_text().split('// C -> guest for a thread entry')[0]
objcopy = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objcopy'
objdump = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objdump'
digest = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()

def run(args, log):
    proc = subprocess.run(list(map(str, args)), stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=60)
    log.write_bytes(proc.stdout)
    if proc.returncode:
        raise RuntimeError(f'command failed: {args[0]}: {log}')
    return proc.stdout.decode()

rows = {}
for mode, omit in [('fixed', ()), ('omit-both', ('fpcr', 'fpsr')),
                   ('omit-fpcr', ('fpcr',)), ('omit-fpsr', ('fpsr',)), ('linked', ())]:
    case = out / mode
    case.mkdir()
    obj = case / 'ctx.o'
    if mode == 'linked':
        run([objcopy, '--redefine-sym', 'call_guest_thread=unused_call_guest_thread',
             a.object.resolve(), obj], case / 'objcopy.txt')
    else:
        text = asm
        for reg, offset in [('fpcr', 624), ('fpsr', 632)]:
            if reg in omit:
                text = text.replace(f'    mrs x2, {reg}\n    str x2, [x0, #{offset}]\n', '')
                text = text.replace(f'    ldr x2, [x1, #{offset}]\n    msr {reg}, x2\n', '')
        for reg in omit:
            assert not re.search(r'\b(?:mrs|msr)\s+[^\n]*\b' + reg + r'\b', text)
        (case / 'ctx.S').write_text(text)
        obj = case / 'ctx.S'
    run(['aarch64-linux-gnu-gcc', '-O1', '-g', '-static', '-Wall', '-Wextra',
         '-I' + str(source.parent), fixture / 'probe.c', fixture / 'caller.S', source,
         obj, '-o', case / 'probe.elf'], case / 'build.txt')
    proc = subprocess.run(['qemu-aarch64-static', '-cpu', 'cortex-a76',
                           str(case / 'probe.elf')], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=20)
    (case / 'run.txt').write_bytes(proc.stdout)
    expected = 0 if mode in ('fixed', 'linked') else 1
    failures = 0 if expected == 0 else 35
    assert proc.returncode == expected, (mode, proc.returncode)
    assert f'FP_FIBERS checks=36 failures={failures}'.encode() in proc.stdout, mode
    assert f'CALLER_REGISTERS preserved=1 result={expected}'.encode() in proc.stdout, mode
    rows[mode] = {'role': 'positive' if not expected else 'negative_expected_failure',
                  'checks': 36, 'failures': failures, 'exit': proc.returncode,
                  'executable_sha256': digest(case / 'probe.elf')}

instructions = []
for name, path in [('object', a.object.resolve()), ('elf', a.elf.resolve())]:
    text = run([objdump, '-d', '--disassemble=ctx_switch', path], out / (name + '.txt'))
    code = re.findall(r'^\s*[0-9a-f]+:\s+([0-9a-f]{8})\s', text, re.M)
    assert len(code) == 61, (name, len(code))
    instructions.append(code)
assert instructions[0] == instructions[1], 'linked ctx_switch differs from tested object'
run(['aarch64-linux-gnu-gcc', '-O2', '-c', root / 'runtime/bare/threads.c',
     '-o', out / 'bare-threads.o'], out / 'bare-build.txt')
report = {'status': 'PASS', 'scope': 'FPCR/FPSR across cooperative switches; C guest fixture',
          'cases': rows, 'ctx_switch_instructions': len(instructions[0]),
          'linked_object': {'path': str(a.object.resolve()), 'sha256': digest(a.object)},
          'elf': {'path': str(a.elf.resolve()), 'sha256': digest(a.elf)},
          'inputs': {str(path.relative_to(root)): digest(path) for path in
                     [source, root / 'runtime/bare/threads.c', root / 'runtime/bare/threads.S',
                      fixture / 'probe.c', fixture / 'caller.S']},
          'pending': ['Horizon execution', 'full guest/HLE crossings', 'initial FP policy',
                      'full MXCSR equivalence']}
(out / 'results.json').write_text(json.dumps(report, indent=2) + '\n')
print('FP_FIBERS_PASS positives=2 negatives=3 checks_each=36 linked_instructions=61')
