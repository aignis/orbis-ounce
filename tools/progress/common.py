"""Shared bits of the progress panel (tools/progress/).

Colours follow the Xenon-Recomp coverage page (https://github.com/nimauria/Xenon-Recomp, tools/coverage/generate.py);
only the palette is reused, the inventories here are ours.
Each category writes out/progress/<cat>.json: a list of {"name", "group", "weight", "state"}.
"""
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / 'out' / 'progress'

STATES = ['implemented', 'unverified', 'partial', 'stub', 'missing']
COLORS = {'implemented': '#3dbb79', 'unverified': '#55a6e9', 'partial': '#f2bc5a', 'stub': '#d98b6a', 'missing': '#88919e'}
LABELS = {'implemented': 'implementado', 'unverified': 'sin verificar', 'partial': 'parcial', 'stub': 'stub', 'missing': 'ausente'}

CATEGORIES = [
    ('imports', 'Imports del sistema'),
    ('x86', 'Instrucciones x86-64 liftadas'),
    ('gcn', 'Opcodes GCN (shaders)'),
    ('stages', 'Etapas de shader'),
    ('gfx', 'PM4, texturas y vértices (replay)'),
]


def write(cat, items):
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / f'{cat}.json').write_text(json.dumps(items, indent=1, ensure_ascii=False), encoding='utf-8')


def load(cat):
    p = OUT / f'{cat}.json'
    return json.loads(p.read_text(encoding='utf-8')) if p.exists() else None
