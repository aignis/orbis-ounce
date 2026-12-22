"""Category 2: lifted x86-64 instructions.

Counts the `// 0xADDR: MNEMONIC ...` comment that precedes every lifted instruction in out/lift/code_*.s (leading
`Prefix(0x..)` tokens are skipped). `// UNSUPPORTED: ...` lines count as missing. Weight = occurrences, so the area of a
cell is proportional to how often the game executes that mnemonic statically.
"""
import collections
import pathlib
import re
import sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import write

RE = re.compile(r'^    // (0x[0-9a-f]+: |UNSUPPORTED: )(.*)$')
STRING_OPS = {'movsb', 'movsw', 'movsq', 'stosb', 'stosw', 'stosd', 'stosq', 'cmpsb', 'scasb', 'scasd', 'lodsb', 'lodsd'}
SYSTEM = {'cpuid', 'rdtsc', 'rdtscp', 'syscall', 'xgetbv', 'ud2', 'int3', 'nop', 'hlt', 'pause'}
SSE_FLOAT_HEAD = ('cvt', 'sqrt', 'xorp', 'andp', 'orp', 'andnp', 'movap', 'movup', 'movss', 'movh', 'movl', 'shufp', 'unpck',
                  'max', 'min', 'rcp', 'rsqrt', 'cmpp', 'cmpss', 'comis', 'ucomis')


def group(mnemonic):
    m = mnemonic.lower()
    if m in STRING_OPS: return 'cadenas'
    if m in SYSTEM: return 'sistema/otros'
    if m.startswith('v'): return 'AVX'
    if m.startswith('j') or m in ('call', 'ret'): return 'saltos/llamadas'
    if m.startswith(('cmov', 'set', 'test')) or m == 'cmp': return 'compare/test'
    if m.startswith(('lock', 'cmpxchg', 'xadd', 'mfence', 'sfence', 'lfence')): return 'atómicas/barreras'
    if m.startswith(('mov', 'lea', 'push', 'pop', 'xchg', 'cdq', 'cqo', 'cwd', 'cbw', 'cwde', 'cdqe')):
        if m in ('movd', 'movq', 'movdqa', 'movdqu', 'movmskps', 'movmskpd', 'movntdq'): return 'SSE entero'
        if m.startswith(SSE_FLOAT_HEAD): return 'SSE float'
        return 'mov/lea/stack'
    if m.startswith(SSE_FLOAT_HEAD) or m.endswith(('ss', 'sd', 'ps', 'pd')): return 'SSE float'
    if m.startswith('p'): return 'SSE entero'
    return 'ALU entera'


def main(lift_dir):
    ok, bad = collections.Counter(), collections.Counter()
    for f in sorted(pathlib.Path(lift_dir).glob('code_*.s')):
        with open(f, errors='replace') as fh:
            for line in fh:
                if not line.startswith('    // '):
                    continue
                m = RE.match(line)
                if not m:
                    continue
                toks = [t for t in m.group(2).split() if not t.startswith('Prefix(')]
                if toks:
                    (bad if m.group(1) == 'UNSUPPORTED: ' else ok)[toks[0].upper()] += 1
    items = [dict(name=k, group=group(k), weight=v, state='implemented') for k, v in ok.items()]
    items += [dict(name=k, group=group(k), weight=v, state='missing') for k, v in bad.items()]
    write('x86', items)
    print('x86: mnemonics', len(ok), 'unsupported', dict(bad), 'instructions', sum(ok.values()))


if __name__ == '__main__':
    main(sys.argv[1])
