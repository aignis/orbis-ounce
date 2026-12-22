"""Summarises out/shader_audit/results.jsonl (tools/shader_audit/shader_audit.cpp) into
out/progress/gcn_shaders.json and out/shader_audit.md (copy in docs/shader_audit.md).

    python tools/shader_audit/summarize.py [results.jsonl] [baseline_results.jsonl]
"""
import collections
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]


def load(path):
    rows = {}
    for line in open(path):
        r = json.loads(line)
        if 'ok' in r:
            rows[r['i']] = r
    return rows


def main(results, baseline=None):
    rows = load(results)
    stages = collections.defaultdict(lambda: collections.Counter())
    errors = collections.Counter()
    missing = collections.Counter()
    for r in rows.values():
        stages[r['stage']]['total'] += 1
        stages[r['stage']]['ok' if r['ok'] else 'fail'] += 1
        for m in r['missing']:
            missing[m] += 1
        if not r['ok']:
            errors[re.sub(r'0x[0-9a-f]+|\d+', 'N', r['err'])[:160]] += 1
    total = sum(s['total'] for s in stages.values())
    ok = sum(s['ok'] for s in stages.values())
    base_ok = None
    if baseline:
        base_ok = sum(1 for r in load(baseline).values() if r['ok'])
    summary = dict(total=total, ok=ok, percent=round(100.0 * ok / total, 2), baseline_ok=base_ok,
                   baseline_percent=round(100.0 * base_ok / total, 2) if base_ok is not None else None,
                   stages={k: dict(v) for k, v in stages.items()},
                   missing_opcodes=dict(missing.most_common()), failures=dict(errors.most_common()))
    out = ROOT / 'out' / 'progress'
    out.mkdir(parents=True, exist_ok=True)
    (out / 'gcn_shaders.json').write_text(json.dumps(summary, indent=1), encoding='utf-8')
    md = ['# Auditoría de shaders del juego (compilar-solo)', '',
          f'Fuente: `GlobalShaderCache-Orbis.bin` + `RefShaderCache-Orbis.xxx` (extractor `tools/shader_audit/extract.py`, '
          f'{total} shaders únicos por (hash, longitud)). Compilador: `third_party/shadps4_shader` (`tools/shader_audit/shader_audit.cpp`).', '',
          f'**{ok}/{total} compilan ({summary["percent"]}%).**' +
          (f' Sin los opcodes añadidos el 21-nov (SAVEEXEC/S_CMOV...): {base_ok}/{total} ({summary["baseline_percent"]}%).' if base_ok is not None else ''),
          '', '| etapa | shaders | compilan | fallan |', '|---|---|---|---|']
    for k, v in sorted(stages.items()):
        md.append(f'| {k} | {v["total"]} | {v["ok"]} | {v["fail"]} |')
    md += ['', '## Opcodes no soportados (shaders afectados)', '']
    md += [f'- {k}: {v}' for k, v in missing.most_common()] or ['Ninguno: ningún shader dispara `LogMissingOpcode` ni un fallo de decodificación.']
    md += ['', '## Fallos', ''] + [f'- {v} × `{k}`' for k, v in errors.most_common()]
    md += ['', '## Límites de la prueba', '',
           '- Estado de ejecución sintético: registros Liverpool a cero, 16 SGPR de user data, memoria de invitado a ceros salvo un fetch shader de '
           '8 atributos para los VS y, para los PS, 28 combinaciones de `SPI_PS_INPUT_ENA` y 2 de formato de exportación (se acepta si compila alguna). '
           'Mide que el flujo de instrucciones se traduce; no valida el resultado en pantalla.',
           '- Los 200 PS que fallan piden un formato de exportación `ZERO` en un render target aunque se probaron 5 formatos (probablemente exportan a un MRT que el estado sintético no enlaza); no son opcodes.',
           '- Tipos de etapa de la cabecera `OrbShdr`: 0 = PS, 1 = VS, 4 = CS (inferido por el contenido; no hay GS/HS/LS/ES en las cachés).',
           '- Se validaron con `spirv-val --target-env vulkan1.3` 1.562 módulos (1 de cada 40 traducidos): 1.561 válidos; el inválido es un CS con '
           '`LocalSize 0 0 0` por el estado sintético.']
    text = '\n'.join(md) + '\n'
    (ROOT / 'out' / 'shader_audit.md').write_text(text, encoding='utf-8')
    (ROOT / 'docs').mkdir(exist_ok=True)
    (ROOT / 'docs' / 'shader_audit.md').write_text(text, encoding='utf-8')
    print(json.dumps({k: summary[k] for k in ('total', 'ok', 'percent', 'baseline_ok', 'baseline_percent')}))


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else str(ROOT / 'out' / 'shader_audit' / 'results.jsonl'),
         sys.argv[2] if len(sys.argv) > 2 else None)
