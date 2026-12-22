#!/usr/bin/env python3
"""Audit the AArch64 instruction mnemonics in an assembled lift corpus.

The audit reads assembler sources in the ELF_DIR layout and counts executable
instruction lines (comments, labels and assembler directives are excluded).
Run: python scripts/audit_lift_isa.py [ELF_DIR] [OUTPUT]
"""
from collections import Counter
from pathlib import Path
import re
import sys

DEFAULT_DIR = Path('out/lift-elf-noflagm2')
DEFAULT_OUTPUT = Path('out/isa-audit/mnemonics.txt')
LINE = re.compile(r'^([a-z][a-z0-9]*(?:\.[a-z]+)?)(?:\s+(.*))?$', re.I)

CSSC_MNEMONICS = {'abs', 'ctz', 'smax', 'smin', 'umax', 'umin', 'uabd'}
FEATURES = {
    'ldapr': ('RCpc', 'SUPPORTED by A78C; console execution not isolated'),
    'ldaprb': ('RCpc', 'SUPPORTED by A78C; console execution not isolated'),
    'ldaprh': ('RCpc', 'SUPPORTED by A78C; console execution not isolated'),
    'ldaddal': ('LSE', 'SUPPORTED by A78C; console execution not isolated'),
    'swpal': ('LSE', 'SUPPORTED by A78C; console execution not isolated'),
    'casal': ('LSE', 'SUPPORTED by A78C; console execution not isolated'),
    'caspal': ('LSE', 'SUPPORTED by A78C; console execution not isolated'),
    'cfinv': ('FlagM', 'SUPPORTED by A78C; console probe passed (#38)'),
    'rmif': ('FlagM', 'SUPPORTED by A78C; console probe passed (#38)'),
    'setf8': ('FlagM', 'SUPPORTED by A78C; console probe passed (#38)'),
    'setf16': ('FlagM', 'SUPPORTED by A78C; console probe passed (#38)'),
}

# Mnemonics emitted here are AArch64 base / ARMv8.2-A operations. Feature
# mnemonics above take their more specific verdict; unknown spellings are
# left for manual review rather than silently assumed supported.
BASE = set('''
abs add adds addp adcs adr adrp and ands asr b b.cc b.cs b.eq b.ge b.gt b.hi
b.hs b.le b.lo b.ls b.lt b.mi b.ne b.pl b.vc b.vs bfi bic bics bit bl brk
bsl cbnz cbz ccmp cfinv cmlt cmgt cmhi cmn cmp cmeq csel csinv cset dmb dup
 eor ext fadd faddp fcmge fcmgt fcmeq fcmp fcvt fcvtl fcvtl2 fcvtzs fcvtn
fcvtn2 fdiv fmov fmul frecpe frecps frintm frintn frintp frintsqrt frintx
frintz frsqrte frsqrts fsub fsqrt ldp ldr ldrb ldrh ldrsb ldrsh ldrsw ldr
ld1r lsl lsr mov movi movk movn movz mrs msr msub mul mvn mvni neg negs
negs nop orn orr rbit ret rev rev16 rmif ror sbcs scvtf sdiv setf16 setf8
shl smov smax smin smulh smull smull2 sqadd sqxtn sqxtn2 sqxtun sqxtun2 sshl
sshr stlr stlrb stlrh stp str strb strh sub subs sxtb sxth sxtl sxtl2 sxtw
swpal tbl tbnz tbz tst trn1 trn2 uabd uaddlp ucvtf udiv umax uminv umov
umulh umin uminv uqadd uqsub ush l ushl ushr uxtb uxth uxtl uxtl2 uzp1 uzp2
zip1 zip2 casal caspal ldaddal clz ubfx umull'''.split())
BASE.discard('ush')  # guard against a line-wrap typo in the list above
BASE.add('ushr')

UNSUPPORTED = {
    'axflag': 'UNSUPPORTED: FEAT_FlagM2 is absent on A78C',
    'xaflag': 'UNSUPPORTED: FEAT_FlagM2 is absent on A78C',
    'bfdot': 'UNSUPPORTED: FEAT_BF16 is absent on A78C',
    'bfcvt': 'UNSUPPORTED: FEAT_BF16 is absent on A78C',
    'bfmmla': 'UNSUPPORTED: FEAT_BF16 is absent on A78C',
    'smmla': 'UNSUPPORTED: FEAT_I8MM is absent on A78C',
    'ummla': 'UNSUPPORTED: FEAT_I8MM is absent on A78C',
    'usmmla': 'UNSUPPORTED: FEAT_I8MM is absent on A78C',
    'frint32x': 'UNSUPPORTED: FEAT_FRINTTS is absent on A78C',
    'frint32z': 'UNSUPPORTED: FEAT_FRINTTS is absent on A78C',
    'frint64x': 'UNSUPPORTED: FEAT_FRINTTS is absent on A78C',
    'frint64z': 'UNSUPPORTED: FEAT_FRINTTS is absent on A78C',
    'irg': 'UNSUPPORTED: FEAT_MTE is absent on A78C',
    'addg': 'UNSUPPORTED: FEAT_MTE is absent on A78C',
    'subg': 'UNSUPPORTED: FEAT_MTE is absent on A78C',
    'stg': 'UNSUPPORTED: FEAT_MTE is absent on A78C',
    'ldg': 'UNSUPPORTED: FEAT_MTE is absent on A78C',
}

FEATURE_PROBES = {
    'FEAT_FlagM2 (axflag, xaflag)': ('UNSUPPORTED by A78C', ('axflag', 'xaflag')),
    'FEAT_BF16': ('UNSUPPORTED by A78C', ('bfdot', 'bfcvt', 'bfmmla')),
    'FEAT_I8MM': ('UNSUPPORTED by A78C', ('smmla', 'ummla', 'usmmla')),
    'FEAT_SVE': ('UNSUPPORTED by A78C', ('ptrue', 'whilelo', 'add z', 'ld1w z')),
    'FEAT_SME': ('UNSUPPORTED by A78C', ('smstart', 'smstop', 'zero za')),
    'FEAT_MTE': ('UNSUPPORTED by A78C', ('irg', 'addg', 'subg', 'stg', 'ldg')),
    'FEAT_FRINTTS': ('UNSUPPORTED by A78C', ('frint32x', 'frint32z', 'frint64x', 'frint64z')),
    'FEAT_RCPC': ('present in corpus; supported by A78C, no isolated console probe', ('ldapr', 'ldaprb', 'ldaprh')),
    'FEAT_LSE': ('present in corpus; supported by A78C, no isolated console probe', ('ldaddal', 'swpal', 'casal', 'caspal')),
    'FEAT_FlagM': ('present in corpus; supported and console probe passed (#38)', ('cfinv', 'rmif', 'setf8', 'setf16')),
}

SYSREG_VERDICTS = {
    'nzcv': 'SUPPORTED architectural flags register; corpus use observed',
    'cntpct_el0': 'SUPPORTED; console-tested (#31)',
    'cntfrq_el0': 'A78C register; no isolated console probe recorded',
    'cntvct_el0': 'ABSENT; direct EL0 read killed the NRO on console (#30)',
    'gcspr_el0': 'ABSENT; GCS is not implemented on A78C',
    'tpidr2_el0': 'ABSENT; SME is not implemented on A78C',
}

def audit(directory: Path) -> str:
    files = sorted(directory.glob('*.s'))
    if not files:
        raise SystemExit(f'no .s files found in {directory}')
    mnemonics = Counter()
    sysregs = Counter()
    hints = Counter()
    cssc_scalar = Counter()
    sve_operands = 0
    sme_operands = 0
    encoded_directives = Counter()
    for path in files:
        with path.open('r', encoding='utf-8', errors='replace') as source:
            for raw in source:
                line = raw.split('//', 1)[0].split(';', 1)[0].strip()
                if not line or line.startswith('#') or line.endswith(':'):
                    continue
                if line.split(None, 1)[0].lower() in ('.inst', '.word', '.long'):
                    encoded_directives[line.split(None, 1)[0].lower()] += 1
                    continue
                if line.startswith('.'):
                    continue
                match = LINE.match(line)
                if not match:
                    continue
                mnemonic = match.group(1).lower()
                operands = (match.group(2) or '').strip()
                if re.search(r'(?<![a-z0-9_])[zp]\d+(?:\.|\b)', operands, re.I):
                    sve_operands += 1
                if re.search(r'(?<![a-z0-9_])za(?:\d+)?(?:\.|\b)', operands, re.I):
                    sme_operands += 1
                if mnemonic in CSSC_MNEMONICS:
                    first = operands.split(',', 1)[0].strip().lower()
                    if re.match(r'^[xw](?:[0-9]|[12][0-9]|30|zr)\b', first):
                        cssc_scalar[mnemonic] += 1
                if mnemonic in ('.inst', '.word', '.long'):
                    encoded_directives[mnemonic] += 1
                    continue
                mnemonics[mnemonic] += 1
                if mnemonic == 'mrs':
                    parts = [p.strip().lower() for p in operands.split(',')]
                    if len(parts) > 1:
                        sysregs[parts[1]] += 1
                elif mnemonic == 'msr':
                    first = operands.split(',', 1)[0].strip().lower()
                    if first and not first.startswith(('x', 'w', 'sp')):
                        sysregs[first] += 1
                elif mnemonic == 'hint':
                    hints[operands or '(no operand)'] += 1
    if encoded_directives:
        raise SystemExit(f'encoded instruction directives need disassembly review: {dict(encoded_directives)}')

    total = sum(mnemonics.values())
    lines = [
        'AArch64 lifted corpus ISA audit',
        f'Source: {directory} ({len(files)} assembly files)',
        f'Instruction lines: {total:,}; unique mnemonics: {len(mnemonics)}',
        'CPU baseline: Cortex-A78C / ARMv8.2-A; dotprod, RCPC, LSE, FlagM, PAuth, SSBS, RDM and FP16.',
        'Console evidence includes the FlagM probe (#38), CNTVCT avoidance/test (#30-31), and no isolated RCPC/LSE instruction probe.',
        '',
        'MNEMONIC\tCOUNT\tVERDICT',
    ]
    unclassified = []
    for mnemonic, count in sorted(mnemonics.items()):
        if mnemonic in UNSUPPORTED:
            verdict = UNSUPPORTED[mnemonic]
        elif mnemonic in FEATURES:
            feature, verdict = FEATURES[mnemonic]
            verdict = f'{feature}: {verdict}'
        elif mnemonic in BASE or mnemonic.startswith('b.'):
            verdict = 'SUPPORTED by AArch64 base / ARMv8.2-A; not individually probed'
        else:
            verdict = 'REVIEW: mnemonic not classified by this audit'
            unclassified.append(mnemonic)
        lines.append(f'{mnemonic}\t{count}\t{verdict}')

    lines += ['', 'SYSTEM REGISTERS (mrs/msr operand, frequency, verdict)']
    for reg in sorted(set(sysregs) | set(SYSREG_VERDICTS)):
        count = sysregs.get(reg, 0)
        verdict = SYSREG_VERDICTS.get(reg, 'REVIEW: system register not explicitly classified')
        lines.append(f'{reg}\t{count}\t{verdict}')
        if reg not in SYSREG_VERDICTS:
            unclassified.append(f'system register {reg}')

    lines += ['', 'HINT REVIEW']
    if hints:
        for operand, count in sorted(hints.items()):
            lines.append(f'hint {operand}\t{count}\tReview hint semantics for A78C; no hint assumed harmless')
    else:
        lines.append(f'No explicit HINT mnemonics; NOP={mnemonics.get("nop", 0)} is the architectural HINT #0 alias (AArch64 base).')

    lines += ['', 'FEATURE CHECKS (mnemonic or operand-form counts)']
    unsupported_present = []
    for feature, (status, candidates) in FEATURE_PROBES.items():
        counts = [f'{name}={mnemonics.get(name, 0)}' for name in candidates]
        if feature == 'FEAT_SVE':
            counts.append(f'SVE vector-operand instructions={sve_operands}')
            present = sve_operands > 0
        elif feature == 'FEAT_SME':
            counts.append(f'SME ZA-operand instructions={sme_operands}')
            present = sme_operands > 0 or any(mnemonics.get(name, 0) for name in candidates)
        else:
            present = any(mnemonics.get(name, 0) for name in candidates)
        if status.startswith('UNSUPPORTED') and present:
            unsupported_present.append(feature)
        lines.append(f'{feature}\t{status}\t' + ', '.join(counts))

    cssc_total = sum(cssc_scalar.values())
    cssc_counts = ', '.join(f'{name}={cssc_scalar.get(name, 0)}' for name in sorted(CSSC_MNEMONICS))
    lines.append(f'FEAT_CSSC\tUNSUPPORTED by A78C\tscalar forms={cssc_total} ({cssc_counts})')
    if cssc_total:
        unsupported_present.append('FEAT_CSSC')

    if unclassified:
        conclusion = 'CONCLUSION: review required; unclassified items: ' + ', '.join(sorted(set(unclassified)))
    elif unsupported_present:
        conclusion = 'CONCLUSION: unsupported instructions are present: ' + ', '.join(unsupported_present)
    else:
        conclusion = 'CONCLUSION: no further unsupported instruction mnemonics found in the assembled corpus.'
    lines += ['', conclusion, 'Note: source-level assembly mnemonics are counted; directives, labels, and comments are excluded.']
    return '\n'.join(lines) + '\n'

if __name__ == '__main__':
    source = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_DIR
    output = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_OUTPUT
    report = audit(source)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(report, encoding='utf-8')
    print(f'wrote {output}')
    print(report.splitlines()[-2])
