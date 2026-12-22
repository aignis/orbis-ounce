#!/usr/bin/env python3
"""Route lifted guest functions to native (HLE) replacements (P-D37).

Inserts "b <target>" as the first instruction of each listed lifted function in
out/lift-elf/code_NNN.s and deletes the chunk's .o so scripts/assemble-lift.ps1 rebuilds it.
Idempotent: functions that are already patched are left alone. Prints "changed N".

    python tools/patch_hle_fn.py            # apply PATCHES
    python tools/patch_hle_fn.py --check    # report only
"""
import glob
import os
import sys

ELF_DIR = os.path.join(os.path.dirname(__file__), '..', 'out', 'lift-elf')

# guest function -> native entry (assembly stub that follows the lifted calling convention)
PATCHES = {
    '_fn_0x43e70': 'me1_oodle_hle',   # OodleLZ_Decompress: the lifted decoder corrupts data
}


def main():
    check = '--check' in sys.argv
    pending = dict(PATCHES)
    changed = 0
    # ME1_HLE_SKIP=_fn_0x43e70[,...]: remove those patches (to test the lifted original)
    skip = [x for x in os.environ.get('ME1_HLE_SKIP', '').split(',') if x]
    for name in skip:
        pending.pop(name, None)
    if skip and not check:
        for f in sorted(glob.glob(os.path.join(ELF_DIR, 'code_*.s'))):
            with open(f, encoding='utf-8', errors='replace') as fh:
                lines = fh.readlines()
            keep = [ln for i, ln in enumerate(lines)
                    if not (ln.endswith('// me1 HLE patch\n') and i > 0 and lines[i - 1].strip()[:-1] in skip)]
            if len(keep) != len(lines):
                with open(f, 'w', encoding='utf-8', newline='\n') as fh:
                    fh.writelines(keep)
                obj = f[:-2] + '.o'
                if os.path.exists(obj):
                    os.remove(obj)
                print(f'unpatched {len(lines) - len(keep)} in {os.path.basename(f)}')
                changed += 1
    bink_file = os.path.join(ELF_DIR, 'code_124.s')
    with open(bink_file, encoding='utf-8') as fh:
        bink_text = fh.read()
    anchor = '    bl _fn_0x5f1c90\n    // 0x5f22fe: TEST EAX, EAX\n'
    patched = ('    bl _fn_0x5f1c90\n'
               '    cbnz w19, 1f\n'
               '    bl me1_bink_not_started_yield  // me1 Bink cooperative retry\n'
               '1:\n    // 0x5f22fe: TEST EAX, EAX\n')
    if patched in bink_text:
        print('Bink retry: already patched')
    elif bink_text.count(anchor) == 1:
        if not check:
            with open(bink_file, 'w', encoding='utf-8', newline='\n') as fh:
                fh.write(bink_text.replace(anchor, patched))
            obj = bink_file[:-2] + '.o'
            if os.path.exists(obj):
                os.remove(obj)
            changed += 1
        print('Bink retry: cooperative yield')
    else:
        print('Bink retry: expected instruction sequence not found')
        return 1
    for f in sorted(glob.glob(os.path.join(ELF_DIR, 'code_*.s'))):
        if not pending:
            break
        with open(f, encoding='utf-8', errors='replace') as fh:
            lines = fh.readlines()
        dirty = False
        for i, line in enumerate(lines):
            name = line.strip()[:-1] if line.rstrip().endswith(':') else None
            if name not in pending:
                continue
            target = pending.pop(name)
            patch = f'    b {target}  // me1 HLE patch\n'
            if i + 1 < len(lines) and lines[i + 1] == patch:
                print(f'{name}: already -> {target}')
                continue
            print(f'{name}: -> {target} in {os.path.basename(f)}')
            if not check:
                lines.insert(i + 1, patch)
                dirty = True
                changed += 1
        if dirty:
            with open(f, 'w', encoding='utf-8', newline='\n') as fh:
                fh.writelines(lines)
            obj = f[:-2] + '.o'
            if os.path.exists(obj):
                os.remove(obj)
    for name in pending:
        print(f'{name}: NOT FOUND')
    print(f'changed {changed}')
    return 1 if pending else 0


if __name__ == '__main__':
    sys.exit(main())
