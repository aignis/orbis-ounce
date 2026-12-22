"""Category 4: shader stages.

Hardware stages come from gcn_recompiler.h (GCN_HW_*). The replay translates VS, PS and CS (translate_stage /
translate_cs in renderer/replay/me1_replay.cpp); LS, HS, ES and GS are not wired (no tessellation / geometry path).
A stage counts as implemented when me1_replay.cpp calls the recompiler with the matching GCN_HW_* constant.
"""
import pathlib
import re
import sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import ROOT, write

STAGE_GROUP = {'PS': 'rasterización', 'VS': 'rasterización', 'CS': 'cómputo', 'GS': 'geometría', 'ES': 'geometría',
               'HS': 'teselación', 'LS': 'teselación'}


def main():
    header = (ROOT / 'third_party' / 'shadps4_shader' / 'include' / 'gcn_recompiler.h').read_text(errors='replace')
    replay = (ROOT / 'renderer' / 'replay' / 'me1_replay.cpp').read_text(errors='replace')
    items = []
    for name in re.findall(r'GCN_HW_([A-Z]{2})\s*=', header):
        used = re.search(r'GCN_HW_' + name + r'\b', replay) is not None
        items.append(dict(name=name, group=STAGE_GROUP.get(name, 'otros'), weight=1, state='implemented' if used else 'missing'))
    write('stages', items)
    print('stages:', {i['name']: i['state'] for i in items})


if __name__ == '__main__':
    main()
