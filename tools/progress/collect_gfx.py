"""Category 5: PM4 packets and texture / vertex formats supported by the replay (renderer/replay/me1_replay.cpp).

All three inventories are parsed from the source, not curated by hand:
  * PM4: universe = IT_* enum of runtime/bare/gnm/gnm_driver.c (what the game's GNM driver emits) plus every opcode the
    replay names; `case 0x..` of the dispatch switch in process_dcb. A packet the replay executes (draws, dispatches,
    register writes, index type, instance count) is implemented; one it only counts/skips (events, waits, DMA, indirect
    buffers, acquire) is partial; no case at all = missing.
  * Texture formats: universe = shadPS4 AmdGpu::DataFormat (pixel_format.h); supported = `case N:` of gcn_image_vk_format_hand.
  * Vertex formats: universe = the vertex-capable DataFormat values 1..14; supported = data formats named by gcn_vertex_format.
"""
import pathlib
import re
import sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import ROOT, write

EXECUTED = {0x15, 0x27, 0x2d, 0x2a, 0x2f, 0x68, 0x69, 0x76, 0x79}


def function_body(text, signature):
    a = text.index(signature)
    depth, i = 0, text.index('{', a)
    start = i
    while True:
        if text[i] == '{': depth += 1
        elif text[i] == '}':
            depth -= 1
            if depth == 0: return text[start:i + 1]
        i += 1


def main():
    replay = (ROOT / 'renderer' / 'replay' / 'me1_replay.cpp').read_text(errors='replace')
    driver = (ROOT / 'runtime' / 'bare' / 'gnm' / 'gnm_driver.c').read_text(errors='replace')
    items = []
    # --- PM4
    names = {int(v, 16): n[3:] for n, v in re.findall(r'\b(IT_[A-Z0-9_]+)\s*=\s*(0x[0-9a-f]+)', driver)}
    names.update({int(v, 16): n for v, n in re.findall(r'case (0x[0-9a-f]+): return "([A-Z0-9_]+)";', function_body(replay, 'const char* opcode_name')) })
    dcb = function_body(replay, 'void process_dcb')
    sw = dcb[dcb.index('switch (op)'):]
    sw = sw[:sw.index('default:')]
    handled = {int(h, 16) for h in re.findall(r'case (0x[0-9a-f]+):', sw)}
    for op, n in sorted(names.items()):
        state = 'implemented' if op in EXECUTED else 'partial' if op in handled else 'missing'
        items.append(dict(name=n, group='PM4', weight=1, state=state))
    # --- texture formats
    enum = (ROOT / 'third_party' / 'shadps4_shader' / 'src' / 'video_core' / 'amdgpu' / 'pixel_format.h').read_text(errors='replace')
    enum = enum[enum.index('enum class DataFormat'):]
    enum = enum[:enum.index('};')]
    fmts = {int(v): n for n, v in re.findall(r'Format(\w+)\s*=\s*(\d+)', enum) if n != 'Invalid'}
    # Supported texture formats = the data formats the upload/detile path handles (the hand table's cases); shadPS4's table
    # (renderer/replay/shadps4/.../liverpool_to_vk.cpp, used first by gcn_image_vk_format) names the Vulkan format.
    tex = {int(c) for c in re.findall(r'case (\d+):', function_body(replay, 'VkFormat gcn_image_vk_format_hand'))}
    for v, n in sorted(fmts.items()):
        items.append(dict(name=n, group='textura', weight=1, state='implemented' if v in tex else 'missing'))
    # --- vertex formats
    # Vertex formats: shadPS4's SurfaceFormat table (gcn_vertex_format asks it first) plus the hand table.
    ltv = (ROOT / 'renderer' / 'replay' / 'shadps4' / 'video_core' / 'renderer_vulkan' / 'liverpool_to_vk.cpp').read_text(errors='replace')
    by_name = {n: v for v, n in fmts.items()}
    vert = {by_name[n] for n in re.findall(r'CreateSurfaceFormatInfo\(AmdGpu::DataFormat::Format(\w+),[^;]*?vk::Format::e(?!Undefined)', ltv, re.S) if n in by_name}
    vert |= {int(d) for d in re.findall(r'data == (\d+)', function_body(replay, 'VkFormat gcn_vertex_format_hand'))}
    for v in range(1, 15):
        if v in fmts:
            items.append(dict(name=fmts[v], group='vértice', weight=1, state='implemented' if v in vert else 'missing'))
    write('gfx', items)
    for g in ('PM4', 'textura', 'vértice'):
        sub = [i for i in items if i['group'] == g]
        print('gfx', g, sum(i['state'] == 'implemented' for i in sub), '/', len(sub), 'partial', sum(i['state'] == 'partial' for i in sub))


if __name__ == '__main__':
    main()
