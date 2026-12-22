"""Category 3: GCN opcodes.

Universe = the unified `Opcode` enum of shadPS4's frontend/opcodes.h (the `// SOP2`, `// VOPC`, ... comments mark the
encoding group). Supported = `Opcode::NAME` appears in frontend/translate/*.cpp of third_party/shadps4_shader (our
vendored recompiler; shadPS4 is GPL-2.0-or-later). Weight 1 per opcode.
"""
import re
import pathlib, sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import ROOT, write

base = ROOT / 'third_party' / 'shadps4_shader' / 'src' / 'shader_recompiler' / 'frontend'
MARK = re.compile(r'\s*// (SOP2|SOPK|SOP1|SOPC|SOPP|VOPC|VOP2|VOP1|VOP3|VINTRP|SMRD|DS|MUBUF|MTBUF|MIMG|EXP|VOP3P)\s*$')


def main():
    text = (base / 'opcodes.h').read_text(errors='replace').split('\n')
    marks = [i for i, l in enumerate(text) if MARK.match(l)]
    end = next(i for i in range(marks[-1], len(text)) if '};' in text[i])
    group, names = None, {}
    for i in range(marks[0], end):
        m = MARK.match(text[i])
        if m:
            group = m.group(1)
            continue
        m = re.match(r'\s*([A-Z][A-Z0-9_]+)\s*(?:=|,)', text[i])
        if m and group and not m.group(1).startswith(('OP_', 'NUM_', 'UNK')):
            names[m.group(1)] = group
    used = set()
    for f in (base / 'translate').glob('*.cpp'):
        used |= set(re.findall(r'Opcode::([A-Z][A-Z0-9_]+)', f.read_text(errors='replace')))
    items = [dict(name=n, group=g, weight=1, state='implemented' if n in used else 'missing') for n, g in names.items()]
    # Game shaders translated (tools/shader_audit): one item per stage and outcome; weight = sqrt(count) so 62K shaders do not
    # drown the 929 opcodes (the exact count and percentage are in out/shader_audit.md and the README summary).
    summary = ROOT / 'out' / 'progress' / 'gcn_shaders.json'
    if summary.exists():
        import json
        sh = json.loads(summary.read_text(encoding='utf-8'))
        for stage, v in sorted(sh['stages'].items()):
            if v.get('ok'):
                items.append(dict(name=f'{stage} traducidos ({v["ok"]})', group='shaders del juego traducidos', weight=v['ok'] ** 0.5, state='implemented'))
            if v.get('fail'):
                items.append(dict(name=f'{stage} sin traducir ({v["fail"]})', group='shaders del juego traducidos', weight=v['fail'] ** 0.5, state='missing'))
    write('gcn', items)
    print('gcn: opcodes', len(items), 'with case', sum(i['state'] == 'implemented' for i in items))


if __name__ == '__main__':
    main()
