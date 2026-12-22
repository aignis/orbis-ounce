"""Audit of the guest imports against the runtime HLE; writes out/imports_audit.md.

Inputs:
  --names    out/pd3-gen/import_names.c            site -> import name
  --callers  callerfn.txt                          "<caller fn> <import fn>" per static call site in out/lift/code_*.s
  --probe    probe.txt                             tools/hle_probe_harness.c output per name (unimpl=0|1)
  --log      out/padtest/long1.log (optional)      counts HOST_HLE_CALL/HOST_SYNC_HLE/INIT_HLE lines per name
State classes:
  implementado         a handler with its own logic
  stub fijo            claimed by a handler/family tail that only returns a constant
  fuera de libc_shims  handled by runtime/switch/source/*.c or runtime/bare/gnm/gnm_driver.c
  sin handler          reaches unimpl_import(): logs UNIMPL_IMPORT once, returns 0 / ENOSYS
The implementado/stub split for libc_shims.c is a heuristic (the lines after the literal); the table gives file:line.
"""
import argparse, collections, json, pathlib, re

root = pathlib.Path(__file__).resolve().parents[1]
ap = argparse.ArgumentParser()
ap.add_argument('--names', required=True)
ap.add_argument('--callers', required=True)
ap.add_argument('--probe', required=True)
ap.add_argument('--log')
ap.add_argument('--out', default=str(root / 'out' / 'imports_audit.md'))
ap.add_argument('--json')
a = ap.parse_args()

sites = {}
for m in re.finditer(r'\{\s*(0x[0-9a-f]+)ull,\s*"([^"]+)"', open(a.names).read()):
    sites[int(m.group(1), 16)] = m.group(2)
site_name = {k: v for k, v in sites.items()}

per_import = collections.defaultdict(collections.Counter)
total = collections.Counter()
for line in open(a.callers):
    p = line.split()
    if len(p) != 2: continue
    nm = site_name.get(int(p[1][6:], 16))
    if nm:
        per_import[nm][p[0]] += 1
        total[nm] += 1

probe = {}
for line in open(a.probe):
    m = re.match(r'PROBE (\S+) (?:unimpl=(\d) ret=(0x[0-9a-f]+)|(crash|timeout).*)', line)
    if m: probe[m.group(1)] = ('crash' if m.group(4) else int(m.group(2)))

logcount = collections.Counter()
if a.log:
    for line in open(a.log, errors='replace'):
        m = re.match(r'(?:HOST_HLE_CALL|INIT_HLE) (\S+)', line) or re.search(r'HOST_SYNC_HLE .*name=(\S+)', line)
        if m: logcount[m.group(1)] += 1

def read(p):
    return (root / p).read_text(errors='replace').split('\n')

libc = read('runtime/bare/libc_shims.c')
ext_files = [str(p.relative_to(root)).replace('\\', '/') for p in
             list((root / 'runtime/switch/source').glob('*.c')) + [root / 'runtime/bare/oodle_hle.c']]
ext_text = {f: read(f) for f in ext_files}
gnm = '\n'.join(read('runtime/bare/gnm/gnm_driver.c'))
gnm_names = {'sceGnm' + m for m in re.findall(r'IS\("([A-Za-z0-9_]+)"\)', gnm)}
gnm_names |= {'sceVideoOut' + m for m in re.findall(r'seq\(n, "([A-Za-z0-9_]+)"\)', gnm)}

libm_src = read('runtime/bare/libm_shims.c')
libm_text = chr(10).join(libm_src)
REAL_FAMILIES = ('scePthreadMutex', 'pthread_mutex_', 'scePthreadCond', 'pthread_cond_', 'sceFios', 'sceLibcMspace')
libm_names = set(re.findall(r'D1\("(\w+)"', libm_text)) | set(re.findall(r'EQ\("(\w+)"\)', libm_text))

def libc_hits(name):
    pat = re.compile(r'"' + re.escape(name) + r'"')
    return [i for i, l in enumerate(libc) if pat.search(l)]

def ext_hit(name):
    pat = re.compile(r'"' + re.escape(name) + r'"')
    for f, lines in ext_text.items():
        for i, l in enumerate(lines):
            if pat.search(l) and not l.lstrip().startswith(('/*', '*', '//')):
                return f'{f}:{i + 1}'
    return None

CONST = r'(0|0x[0-9a-fA-F]+u?l*|-1|[A-Z][A-Z_0-9]+|[0-9]+u?)'
NEXT_CONST = re.compile(r'^\s*return\s+' + CONST + r';?\s*(/\*.*)?$')
ONE_LINE = re.compile(r'if \(.*\)\s*return\s+' + CONST + r';')
rows = []
for site, name in sorted(sites.items()):
    pr = probe.get(name)
    hits = libc_hits(name)
    ext = ext_hit(name) or ('runtime/bare/gnm/gnm_driver.c' if name in gnm_names else None)
    if pr == 0 or pr == 'crash':
        if hits:
            i = hits[0]
            l = libc[i]
            nxt = libc[i + 1] if i + 1 < len(libc) else ''
            stub = bool(ONE_LINE.search(l)) or (bool(NEXT_CONST.match(nxt)) and not l.rstrip().endswith('{'))
            state = 'stub fijo' if stub else 'implementado'
            where = f'runtime/bare/libc_shims.c:{i + 1}'
        else:
            base = name[:-1] if name.endswith('f') else name
            if name in libm_names or base in libm_names:
                state, where = 'implementado', 'runtime/bare/libm_shims.c'
            elif name.startswith(REAL_FAMILIES):
                state, where = 'implementado', 'runtime/bare/libc_shims.c: bloque de familia ' + name.split('_')[0]
            else:
                state, where = 'stub fijo', 'libc_shims.c: cola de familia (constante)'
        if ext:
            where += f'; capa previa {ext}'
    elif ext:
        state, where = 'fuera de libc_shims', ext
    else:
        state, where = 'sin handler', 'unimpl_import() en libc_shims.c'
    top = per_import[name].most_common(1)
    rows.append(dict(name=name, site=hex(site), state=state, where=where, callers=total[name],
                     top_caller=(f'{top[0][0]} ({top[0][1]})') if top else '', log=logcount[name]))

if a.json: json.dump(rows, open(a.json, 'w'), indent=1)
cnt = collections.Counter(r['state'] for r in rows)
out = ['# Auditoría de imports del guest (ME1)', '',
       f'{len(rows)} imports (`out/pd3-gen/import_names.c`). Generado por `tools/audit_imports.py`. «sitios» = sitios de llamada '
       'estáticos (`bl/b _fn_0x<site>`) en `out/lift/code_*.s`; «log» = líneas HOST_HLE_CALL/HOST_SYNC_HLE/INIT_HLE de '
       '`out/padtest/long1.log` (solo muestrea, no es un histograma completo).', '',
       'Resumen: ' + ', '.join(f'{k}: {v}' for k, v in cnt.most_common()), '',
       '| import | estado | dónde | sitios | llamador principal (sitios) | log |', '|---|---|---|---|---|---|']
order = {'sin handler': 0, 'stub fijo': 1, 'fuera de libc_shims': 2, 'implementado': 3}
for r in sorted(rows, key=lambda r: (order[r['state']], -r['callers'], r['name'])):
    out.append(f"| {r['name']} | {r['state']} | {r['where']} | {r['callers']} | {r['top_caller']} | {r['log']} |")
pathlib.Path(a.out).write_text('\n'.join(out) + '\n', encoding='utf-8')
print(cnt)
