"""Deterministic ABI2 call-free read-loop instrumentation (separate output corpus).

Find cyclic CFG components after cutting guest calls, indirect transfers and
memory writes. ABI2 context-getter and PF/OF stores are transparent bookkeeping.
Each component gets a tick at every backward-edge target: no cycle can avoid it.
This is a conservative syntactic policy, not proof that a load is shared/volatile.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re

STUB = ('    // cooperative read-loop quota tick\n'
        '    stp x30, xzr, [sp, #-16]!\n'
        '    bl lift_spin_yield_asm\n'
        '    ldr x30, [sp], #16\n')

def rewrite(text):
    if 'cooperative read-loop quota tick' in text:
        raise ValueError('already instrumented input')
    lines = text.splitlines(keepends=True)
    ins, labels, pending = [], {}, []
    for row, line in enumerate(lines):
        raw = line.split('//')[0].strip()
        if not raw or raw.startswith('.'):
            continue
        if raw.endswith(':'):
            pending.append(raw[:-1]); continue
        for label in pending:
            labels[label] = len(ins)
        pending.clear()
        ins.append((row, raw))
    # Restrict to scalar polling instructions. Arithmetic/copy/FP loops are cut
    # at their guest instruction boundary, even if they also read memory.
    allowed_rows = set()
    allowed = True
    for row, line in enumerate(lines):
        m = re.search(r'// 0x[0-9a-f]+: (.*)', line)
        if m:
            guest = m[1].strip(); op = guest.split()[0]
            allowed = op in ('MOV','CMP','TEST','PAUSE','NOP') or op.startswith('J')
            if op == 'XOR':
                args = guest.split(None,1)[1].split(',')
                allowed = len(args)==2 and args[0].strip()==args[1].strip()
        if allowed: allowed_rows.add(row)
    n = len(ins)
    edges = [[] for _ in ins]
    back = []
    for i, (_, raw) in enumerate(ins):
        if ins[i][0] not in allowed_rows: continue
        op, _, arg = raw.partition(' ')
        op = op.lower(); arg = arg.strip()
        # Exact ABI2 bookkeeping exceptions; all other calls end the path.
        if op in ('br', 'ret', 'blr') or (op == 'bl' and arg != '_recomp_guest_context_v2'):
            continue
        if op.startswith(('st', 'cas', 'swp', 'ldadd')) and not (
            '[sp' in arg or re.fullmatch(r'w[45],\s*\[x6,\s*#0x9[cd]\]', arg)):
            continue
        branch = op == 'b' or op.startswith('b.') or op in ('cbz','cbnz','tbz','tbnz')
        if branch:
            target = arg.split(',')[-1].strip()
            if target in labels:
                j = labels[target]; edges[i].append(j)
                if j <= i: back.append((i,j,target))
        if op != 'b' and i+1 < n:
            edges[i].append(i+1)
    # Iterative Kosaraju avoids recursion limits on large generated chunks.
    rev = [[] for _ in ins]
    for i, js in enumerate(edges):
        for j in js: rev[j].append(i)
    seen, order = set(), []
    for start in range(n):
        if start in seen: continue
        stack = [(start, False)]
        while stack:
            i, done = stack.pop()
            if done: order.append(i); continue
            if i in seen: continue
            seen.add(i); stack.append((i, True))
            stack.extend((j, False) for j in edges[i] if j not in seen)
    component, qualifying = {}, set()
    for start in reversed(order):
        if start in component: continue
        cid = start; members = []; stack = [start]; component[start] = cid
        while stack:
            i = stack.pop(); members.append(i)
            for j in rev[i]:
                if j not in component: component[j] = cid; stack.append(j)
        cyclic = len(members)>1 or start in edges[start]
        reads = any(re.match(r'(?:ldr\w*|ldp|ldapr\w*|ldar\w*)\s', ins[i][1]) and '[sp' not in ins[i][1] for i in members)
        if cyclic and reads: qualifying.add(cid)
    sites = {}
    for i,j,label in back:
        if component[i] == component[j] and component[i] in qualifying:
            sites[j] = label
    rows = {ins[j][0]: label for j,label in sites.items()}
    output = ''.join((STUB if row in rows else '')+line for row,line in enumerate(lines))
    return output, [dict(line=ins[j][0]+1,label=sites[j], component_labels=sorted(label for label,k in labels.items() if k < n and component[k]==component[j])) for j in sorted(sites)]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path); p.add_argument('output',type=Path)
    a=p.parse_args(); a.output.mkdir(parents=True,exist_ok=False)
    report=[]
    for source in sorted(a.source.glob('code_*.s')):
        raw=source.read_bytes(); result,sites=rewrite(raw.decode('utf-8-sig'))
        if sites:
            dest=a.output/source.name; dest.write_text(result,encoding='utf-8',newline='\n')
            report.append(dict(chunk=source.stem,source=str(source),source_sha256=hashlib.sha256(raw).hexdigest(),output_sha256=hashlib.sha256(dest.read_bytes()).hexdigest(),sites=sites))
    manifest=dict(rule='call-free-read-SCC-backedge-v1',chunks=len(report),sites=sum(len(r['sites']) for r in report),files=report)
    (a.output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print(manifest['chunks'], 'chunks;',manifest['sites'],'sites')
if __name__=='__main__': main()
