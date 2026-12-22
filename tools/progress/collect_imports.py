"""Category 1: system imports. Input: the rows.json written by tools/audit_imports.py --json.
Weight = sqrt(static call sites) (min 1; a plain count lets malloc swallow the map) so a heavily used import takes more area. Group = library family by name prefix."""
import json, re, sys
import pathlib, sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import write

GROUPS = [('sceGnm', 'GNM'), ('sceVideoOut', 'VideoOut'), ('scePthread', 'pthread'), ('pthread_', 'pthread'), ('sceKernel', 'kernel'),
          ('sceNet', 'red'), ('sceHttp', 'HTTP'), ('sceSsl', 'SSL'), ('sceNp', 'NP'), ('sceAudio', 'audio'), ('sceNgs2', 'audio'),
          ('scePad', 'pad'), ('sceUser', 'usuario/sistema'), ('sceSystem', 'usuario/sistema'), ('sceSysmodule', 'usuario/sistema'),
          ('sceFios', 'FIOS'), ('sceSaveData', 'guardado'), ('sceMsgDialog', 'diálogos/IME'), ('sceIme', 'diálogos/IME'),
          ('sceCommonDialog', 'diálogos/IME'), ('_ZN', 'C++/toolkit'), ('_Z', 'C++/toolkit'), ('sce', 'otros sce'), ('__', 'libc'), ('_', 'libc')]
STATE = {'implementado': 'implemented', 'fuera de libc_shims': 'implemented', 'stub fijo': 'stub', 'sin handler': 'missing'}


def group(name):
    for pre, g in GROUPS:
        if name.startswith(pre):
            return g
    return 'libc'


def main(rows_path):
    rows = json.load(open(rows_path))
    items = [dict(name=r['name'], group=group(r['name']), weight=max(1, r['callers']) ** 0.5, state=STATE[r['state']]) for r in rows]
    write('imports', items)
    print('imports:', len(items))


if __name__ == '__main__':
    main(sys.argv[1])
