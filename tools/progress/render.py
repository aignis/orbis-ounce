"""Draws the progress treemaps and rewrites the README block.

    python tools/progress/render.py            # reads out/progress/<cat>.json, writes docs/progress/<cat>.svg,
                                               # out/progress/summary.md and the block between the PROGRESS markers in README.md

Categories come from the collect_*.py scripts next to this file (see common.CATEGORIES). Missing JSON files are
skipped with a note. Layout: two-level squarified treemap (Bruls, Huizing, van Wijk, "Squarified Treemaps", 2000; same
algorithm as the `squarify` package, MIT) - groups first, items inside each group. Palette: Xenon-Recomp coverage page.
"""
import html
import pathlib
import sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import CATEGORIES, COLORS, LABELS, ROOT, STATES, load

W, H = 1000, 560
BEGIN, END = '<!-- PROGRESS:BEGIN -->', '<!-- PROGRESS:END -->'


def worst(row, side):
    s = sum(row)
    return max(max(side * side * r / (s * s), s * s / (side * side * r)) for r in row)


def squarify(weights, x, y, w, h):
    """weights sorted descending, same total as w*h after normalisation; returns [(x, y, w, h)] in input order."""
    total = float(sum(weights)) or 1.0
    areas = [wt / total * w * h for wt in weights]
    rects = []
    i = 0
    while i < len(areas):
        side = min(w, h)
        row = [areas[i]]
        j = i + 1
        while j < len(areas) and worst(row + [areas[j]], side) <= worst(row, side):
            row.append(areas[j]); j += 1
        s = sum(row)
        if w >= h:                      # lay the row as a column on the left
            cw = s / h if h else 0
            yy = y
            for a in row:
                rh = a / cw if cw else 0
                rects.append((x, yy, cw, rh)); yy += rh
            x += cw; w -= cw
        else:                           # lay the row along the top
            rh = s / w if w else 0
            xx = x
            for a in row:
                cw = a / rh if rh else 0
                rects.append((xx, y, cw, rh)); xx += cw
            y += rh; h -= rh
        i = j
    return rects


def summarize(items):
    tot = sum(i['weight'] for i in items) or 1
    by_w = {s: sum(i['weight'] for i in items if i['state'] == s) for s in STATES}
    by_n = {s: sum(1 for i in items if i['state'] == s) for s in STATES}
    return tot, by_w, by_n


def svg(title, items):
    groups = {}
    for it in items:
        groups.setdefault(it['group'], []).append(it)
    order = sorted(groups, key=lambda g: -sum(i['weight'] for i in groups[g]))
    tot, by_w, by_n = summarize(items)
    pct = 100.0 * by_w['implemented'] / tot
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H + 70}" font-family="Segoe UI, Helvetica, Arial, sans-serif">',
           f'<rect width="{W}" height="{H + 70}" fill="#14171c"/>',
           f'<text x="12" y="26" fill="#e8ecf1" font-size="20" font-weight="600">{html.escape(title)} - {pct:.1f}% implementado '
           f'(por peso), {by_n["implemented"]}/{len(items)} elementos</text>']
    lx = 12
    for s in STATES:
        if by_n[s]:
            out.append(f'<rect x="{lx}" y="38" width="12" height="12" fill="{COLORS[s]}"/>'
                       f'<text x="{lx + 16}" y="49" fill="#c8cdd4" font-size="12">{LABELS[s]} {100.0 * by_w[s] / tot:.1f}%</text>')
            lx += 150
    gr = squarify([sum(i['weight'] for i in groups[g]) for g in order], 4, 62, W - 8, H - 4)
    for g, (gx, gy, gw, gh) in zip(order, gr):
        out.append(f'<rect x="{gx:.1f}" y="{gy:.1f}" width="{gw:.1f}" height="{gh:.1f}" fill="#14171c" stroke="#14171c" stroke-width="3"/>')
        head = 16 if gw > 70 and gh > 40 else 0
        its = sorted(groups[g], key=lambda i: -i['weight'])
        ir = squarify([i['weight'] for i in its], gx + 2, gy + 2 + head, max(gw - 4, 1), max(gh - 4 - head, 1))
        for it, (x, y, w, h) in zip(its, ir):
            tip = html.escape(f"{it['name']} ({g}): peso {it['weight']}, {LABELS[it['state']]}")
            out.append(f'<g><title>{tip}</title><rect x="{x:.1f}" y="{y:.1f}" width="{max(w - 1, 0):.1f}" height="{max(h - 1, 0):.1f}" '
                       f'fill="{COLORS[it["state"]]}"/>')
            if w > 46 and h > 14:
                label = it['name'] if len(it['name']) * 6.2 < w else it['name'][:max(int(w / 6.2) - 1, 1)] + '…'
                out.append(f'<text x="{x + 3:.1f}" y="{y + 11:.1f}" fill="#0c0f12" font-size="10">{html.escape(label)}</text>')
            out.append('</g>')
        if head:
            out.append(f'<text x="{gx + 5:.1f}" y="{gy + 14:.1f}" fill="#e8ecf1" font-size="12" font-weight="600">{html.escape(g)}</text>')
    out.append('</svg>')
    return '\n'.join(out)


def main():
    (ROOT / 'docs' / 'progress').mkdir(parents=True, exist_ok=True)
    lines = ['| Categoría | Implementado (por peso) | Elementos | Mapa |', '|---|---|---|---|']
    detail = []
    for cat, title in CATEGORIES:
        items = load(cat)
        if not items:
            print(f'{cat}: sin datos (ejecuta collect_{cat}.py), omitida')
            continue
        (ROOT / 'docs' / 'progress' / f'{cat}.svg').write_text(svg(title, items), encoding='utf-8')
        tot, by_w, by_n = summarize(items)
        lines.append(f'| {title} | {100.0 * by_w["implemented"] / tot:.1f}% | {by_n["implemented"]}/{len(items)} | '
                     f'[docs/progress/{cat}.svg](docs/progress/{cat}.svg) |')
        detail.append(f'![{title}](docs/progress/{cat}.svg)')
        print(f'{cat}: {100.0 * by_w["implemented"] / tot:.1f}% por peso, {by_n["implemented"]}/{len(items)} elementos')
    extra = []
    sj = ROOT / 'out' / 'progress' / 'gcn_shaders.json'
    if sj.exists():
        import json
        sh = json.loads(sj.read_text(encoding='utf-8'))
        extra = ['', f'Shaders del juego traducidos (compilar-solo, `docs/shader_audit.md`): {sh["ok"]}/{sh["total"]} ({sh["percent"]}%). '
                     'En la categoría GCN los elementos de shaders pesan raíz cuadrada del recuento.']
    block = '\n'.join([BEGIN, '## Progreso', '',
                       'Generado por `python tools/progress/render.py` (datos de `tools/progress/collect_*.py`). '
                       'Peso: imports = raíz cuadrada de los sitios de llamada, x86 = apariciones del mnemónico, GCN = 1 por opcode. '
                       'Colores: verde implementado, azul sin verificar, amarillo parcial, naranja stub, gris ausente.', '',
                       *lines, *extra, '', *detail, END])
    readme = ROOT / 'README.md'
    text = readme.read_text(encoding='utf-8') if readme.exists() else ''
    if BEGIN in text and END in text:
        a, b = text.index(BEGIN), text.index(END) + len(END)
        text = text[:a] + block + text[b:]
    else:
        text = text.rstrip('\n') + '\n\n' + block + '\n'
    readme.write_text(text, encoding='utf-8')
    (ROOT / 'out' / 'progress').mkdir(parents=True, exist_ok=True)
    (ROOT / 'out' / 'progress' / 'summary.md').write_text(block + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
