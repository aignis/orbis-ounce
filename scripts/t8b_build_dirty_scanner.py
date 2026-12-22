# Build & validate the isolated XXH3 DirtyScanner prototype (over drain-completion, no new cache).
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import os, sys, subprocess, json, shutil, hashlib, re, struct, zlib, threading

project = Path(__file__).resolve().parents[1]
root = Path(sys.argv[1]).resolve()
assert not root.exists(), f"destination already exists: {root}"
assert str(root).startswith(str(Path.home()) + '/'), f"must build in WSL ext4 home: {root}"
root.mkdir()

base = Path.home() / 'e3-t8-videocore-20261123'
o2 = Path.home() / 'e3-t8b-o2-v2-20261123'
up = Path.home() / 'e3-t5-f952-20261123/upstream'
build = up.parent / 'build'
old = Path.home() / 'e3-t8b-nodrain-native-20261123'
movie_src = Path('/mnt/v/masseffect/me1-sw2/out/jobdump/run-20261122-movie')

env = dict(os.environ, T8_OVERLAY_ROOT=str(root), TMPDIR=str(root), T8_DRAIN_OVERLAY_INPUT=str(project / 'scripts/t8_drain_overlay.py'), T8_DRAIN_LIBRARY=str(Path.home() / 'e3-t8b-drain-v3-20261124/libshadps4_videocore_sw2.a'),
           DEVKITPRO='/opt/devkitpro', DEVKITA64='/opt/devkitpro/devkitA64')
commands = []
commands_lock = threading.Lock()

def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def run(cmd, label, cwd=None, extra=None, timeout=900, expected=0):
    cmd = [str(x) for x in cmd]
    e = dict(env)
    e.update(extra or {})
    p = subprocess.run(cmd, cwd=cwd, env=e, capture_output=True, text=True, timeout=timeout)
    out = p.stdout + p.stderr
    (root / (label + '.log')).write_text(out)
    with commands_lock:
        commands.append(dict(command=cmd, cwd=str(cwd), extra=extra, exit=p.returncode))
        (root / 'commands.json').write_text(json.dumps(commands, indent=2))
        print(label, p.returncode, flush=True)
    assert p.returncode == expected, (label, out[-2400:])
    return out

def write_png_from_bgra(bgra_bytes, w, h, dest):
    raw = bytearray()
    stride = w * 4
    for y in range(h):
        raw.append(0)
        row = bgra_bytes[y * stride:(y + 1) * stride]
        for i in range(0, stride, 4):
            raw.extend((row[i + 2], row[i + 1], row[i], row[i + 3]))
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    ihdr = struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', zlib.compress(bytes(raw), 6)) + chunk(b'IEND', b'')
    dest.write_bytes(png)

def analyze_bink_frame(rgba_bytes, w, h):
    # Check for bright/dark green Y=0 Bink corruption (G >> R and G >> B with low R,B)
    # and compute non-black pixel stats + sha256.
    total = w * h
    green_block_px = 0
    nonblack = 0
    step = 4
    for y in range(0, h, 2):
        row_off = y * w * 4
        for x in range(0, w, 2):
            off = row_off + x * 4
            r, g, b = rgba_bytes[off], rgba_bytes[off + 1], rgba_bytes[off + 2]
            if r > 4 or g > 4 or b > 4:
                nonblack += 1
            if g >= 40 and g > r + 25 and g > b + 25 and r < 30 and b < 30:
                green_block_px += 1
    sampled = (h // 2) * (w // 2)
    return dict(
        sha256=hashlib.sha256(rgba_bytes).hexdigest(),
        sampled_pixels=sampled,
        nonblack_sampled=nonblack,
        green_y0_sampled=green_block_px,
        green_y0_pct=round(100.0 * green_block_px / max(1, sampled), 4),
    )

def diff_rgba(a, b):
    dp = 0
    md = 0
    for i in range(0, len(a), 4):
        d = max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
        if d:
            dp += 1
            if d > md:
                md = d
    return dp, md

# 1. Verify base O2 archive and generate real overlay (drain + dirty scanner, NO persistent cache)
archive_base = Path.home() / 'e2-cache-rename-sw2-v3/libshadps4_videocore_sw2.a'
assert sha(archive_base) == '4b91fd7cc2f132f98b35c96255c4b5cb94296de12b528d2edcca0bc2a64e2976'
run(['python3', project / 'scripts/t8_prepare_overlay.py'], 'overlay')
assert (root / 'include/t8_dirty_scanner.h').exists()
assert (root / 'include/t8_cache_io.h').exists()

# 2. Build PC real-overlay objects (with no-op PageManager, clean PC cache, -DT8_DIRTY_SCANNER_TEST)
pc = root / 'native'
pc.mkdir()
shutil.copytree(old / 'src', pc / 'src')
shutil.copy2(project / 'renderer/switch_videocore/abi/backend.cpp', pc / 'src/backend.cpp')
shutil.copy2(old / 'readback.o', pc / 'readback.o')

# Copy ONLY the overlay headers needed on PC (never Switch platform stubs like sdl_window.h/core/memory.h)
pc_inc = root / 'pc-inc'
for rel in [
    't8_dirty_scanner.h',
    't8_cache_io.h',
    't8_cache_identity.h',
    'common/serdes.h',
    'video_core/cache_storage.h',
    'video_core/renderer_vulkan/vk_pipeline_cache.h',
    'video_core/texture_cache/image.h',
    'video_core/amdgpu/liverpool.h',
    'video_core/renderer_vulkan/vk_rasterizer.h',
    'video_core/buffer_cache/buffer_cache.h',
    'video_core/texture_cache/texture_cache.h',
]:
    dst = pc_inc / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(root / 'include' / rel, dst)

# Write a no-op PageManager for PC so Linux mprotect traps NEVER interfere with dirty scanner tests!
(pc / 'src/page_manager_noop.cpp').write_text('''#include <bit>
#include <cstdio>
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
namespace VideoCore {
struct PageManager::Impl { Vulkan::Rasterizer* rasterizer{}; };
PageManager::PageManager(Vulkan::Rasterizer* r) : impl(std::make_unique<Impl>(Impl{r})) {
    std::fprintf(stderr, "T8_PC_NOOP_PAGEMANAGER active (zero mprotect traps)\\n");
}
PageManager::~PageManager() = default;
void PageManager::OnGpuMap(VAddr, size_t) {}
void PageManager::OnGpuUnmap(VAddr addr, size_t size) {
    if (impl && impl->rasterizer) impl->rasterizer->GetDirtyScanner().OnUnmap(addr, size);
}
template <bool track> void PageManager::UpdatePageWatchers(VAddr, u64) const {}
template <bool track, bool read> void PageManager::UpdatePageWatchersForRegion(VAddr, RegionBits&) const {}
template void PageManager::UpdatePageWatchers<true>(VAddr, u64) const;
template void PageManager::UpdatePageWatchers<false>(VAddr, u64) const;
template void PageManager::UpdatePageWatchersForRegion<true, true>(VAddr, RegionBits&) const;
template void PageManager::UpdatePageWatchersForRegion<true, false>(VAddr, RegionBits&) const;
template void PageManager::UpdatePageWatchersForRegion<false, true>(VAddr, RegionBits&) const;
template void PageManager::UpdatePageWatchersForRegion<false, false>(VAddr, RegionBits&) const;
}
''')

prior = json.loads((old / 'commands.json').read_text())
flags = [('-O2' if x in ['-O0', '-O1', '-O3'] else x).replace(str(old), str(pc)) for x in prior[0]['command'][:-4]]
flags[1:1] = ['-O2', '-DME1_PC_PIPELINE_CACHE_OVERLAY', '-DT8_CACHE_HORIZON_TEST', '-I' + str(up / 'externals/xxhash'), '-DT8_DIRTY_SCANNER_TEST', '-I' + str(pc_inc), '-I' + str(project / 'renderer/switch_videocore/abi'), '-I' + str(project)]

pc_items = [
    ('backend', pc / 'src/backend.cpp'),
    ('liverpool', root / 'src/video_core/amdgpu/liverpool.cpp'),
    ('rasterizer', root / 'src/video_core/renderer_vulkan/vk_rasterizer.cpp'),
    ('shader_hle', root / 'src/video_core/renderer_vulkan/vk_shader_hle.cpp'),
    ('pipeline_cache', root / 'src/video_core/renderer_vulkan/vk_pipeline_cache.cpp'),
    ('pipeline_serialization', root / 'src/video_core/renderer_vulkan/vk_pipeline_serialization.cpp'),
    ('cache_storage', root / 'src/video_core/cache_storage.cpp'),
    ('image', root / 'src/video_core/texture_cache/image.cpp'),
    ('fault_manager', up / 'src/video_core/buffer_cache/fault_manager.cpp'),
    ('buffer', root / 'src/video_core/buffer_cache/buffer_cache.cpp'),
    ('texture', root / 'src/video_core/texture_cache/texture_cache.cpp'),
    ('page_manager', pc / 'src/page_manager_noop.cpp'),
    ('videoout', up / 'src/core/libraries/videoout/driver.cpp'),
    ('presenter', up / 'src/video_core/renderer_vulkan/vk_presenter.cpp'),
    ('memory', up / 'src/core/memory.cpp'),
    ('regressions', project / 'renderer/switch_videocore/tests/dirty_scanner_regressions.cpp'),
    ('bink_main', project / 'renderer/switch_videocore/tests/bink_multiframe_replay.cpp'),
]
pc_objs = {name: pc / (name + '.o') for name, _ in pc_items}
with ThreadPoolExecutor(max_workers=6) as ex:
    futs = [ex.submit(run, [*flags, '-c', src_path, '-o', pc_objs[name]], 'pc-' + name) for name, src_path in pc_items]
    for fut in futs:
        fut.result()

def link_pc(main_obj, out_bin, label):
    cmd = []
    replacements = {
        'CMakeFiles/shadps4.dir/src/video_core/texture_cache/image.cpp.o': str(pc_objs['image']),
        'CMakeFiles/shadps4.dir/src/video_core/cache_storage.cpp.o': str(pc_objs['cache_storage']),
        'CMakeFiles/shadps4.dir/src/video_core/renderer_vulkan/vk_pipeline_serialization.cpp.o': str(pc_objs['pipeline_serialization']),
        'CMakeFiles/shadps4.dir/src/video_core/amdgpu/liverpool.cpp.o': str(pc_objs['liverpool']),
        'CMakeFiles/shadps4.dir/src/video_core/renderer_vulkan/vk_rasterizer.cpp.o': str(pc_objs['rasterizer']),
        'CMakeFiles/shadps4.dir/src/video_core/renderer_vulkan/vk_shader_hle.cpp.o': str(pc_objs['shader_hle']),
        'CMakeFiles/shadps4.dir/src/video_core/renderer_vulkan/vk_pipeline_cache.cpp.o': str(pc_objs['pipeline_cache']),
        'CMakeFiles/shadps4.dir/src/video_core/buffer_cache/fault_manager.cpp.o': str(pc_objs['fault_manager']),
        'CMakeFiles/shadps4.dir/src/video_core/buffer_cache/buffer_cache.cpp.o': str(pc_objs['buffer']),
        'CMakeFiles/shadps4.dir/src/video_core/texture_cache/texture_cache.cpp.o': str(pc_objs['texture']),
        'CMakeFiles/shadps4.dir/src/video_core/page_manager.cpp.o': str(pc_objs['page_manager']),
        'CMakeFiles/shadps4.dir/src/core/libraries/videoout/driver.cpp.o': str(pc_objs['videoout']),
        'CMakeFiles/shadps4.dir/src/video_core/renderer_vulkan/vk_presenter.cpp.o': str(pc_objs['presenter']),
        'CMakeFiles/shadps4.dir/src/core/memory.cpp.o': str(pc_objs['memory']),
    }
    hit = set()
    for token in prior[3]['command']:
        t = token.replace(str(old), str(pc))
        for suffix, repl in replacements.items():
            if t.endswith(suffix):
                t = repl
                hit.add(suffix)
                break
        if t == str(pc / 'backend.o'):
            t = str(pc_objs['backend'])
        elif t == str(pc / 'main.o'):
            t = str(main_obj)
        elif t == str(pc / 'native-replay'):
            t = str(out_bin)
        cmd.append(t)
    assert len(hit) == len(replacements), (hit, set(replacements) - hit)
    run(cmd, label, cwd=build)

reg_bin = pc / 'dirty-scanner-regressions'
bink_bin = pc / 'bink-multiframe-replay'
link_pc(pc_objs['regressions'], reg_bin, 'pc-link-regressions')
link_pc(pc_objs['bink_main'], bink_bin, 'pc-link-bink')

# 3. Run ALL 12 real-overlay regressions (clean PC cache, timeout 120s)
reg_dir = pc / 'run-regressions'
reg_dir.mkdir()
reg_cache = reg_dir / 'clean-cache'
reg_cache.mkdir()
reg_out = run(
    ['xvfb-run', '-a', '-e', reg_dir / 'xvfb.log', '-s', '-screen 0 1280x720x24 -extension GLX', reg_bin],
    'run-regressions',
    cwd=reg_dir,
    extra=dict(SDL_AUDIO_DRIVER='dummy', SDL_VIDEODRIVER='x11', LP_NUM_THREADS='1', XDG_DATA_HOME=str(reg_cache)),
    timeout=120,
)
assert 'T8_PC_NOOP_PAGEMANAGER active' in reg_out
assert 'ALL_DIRTY_SCANNER_REGRESSIONS_PASS' in reg_out

# 4. Real multi-frame Bink Normandy validation (flip_001..flip_004 in ONE session, no InvalidateMemory)
bink_caps = [
    ('flip_001.me1cap', '0x55c20000'),
    ('flip_002.me1cap', '0x56420000'),
    ('flip_003.me1cap', '0x55c20000'),
    ('flip_004.me1cap', '0x56420000'),
]
bink_local = root / 'bink-caps'
bink_local.mkdir()
for fname, _ in bink_caps:
    src_f = movie_src / fname
    assert src_f.exists(), f"missing Bink capture: {src_f}"
    shutil.copy2(src_f, bink_local / fname)

bink_dir = pc / 'run-bink-multiframe'
bink_dir.mkdir()
bink_cache = bink_dir / 'clean-cache'
bink_cache.mkdir()
bink_args = []
for fname, tgt in bink_caps:
    bink_args.extend([str(bink_local / fname), tgt])

bink_out = run(
    ['xvfb-run', '-a', '-e', bink_dir / 'xvfb.log', '-s', '-screen 0 1280x720x24 -extension GLX', bink_bin, *bink_args],
    'run-bink-multiframe',
    cwd=bink_dir,
    extra=dict(SDL_AUDIO_DRIVER='dummy', SDL_VIDEODRIVER='x11', LP_NUM_THREADS='1', XDG_DATA_HOME=str(bink_cache)),
    timeout=240,
)
assert 'T8B_BINK_DONE frames=4' in bink_out and 'T8B_ERROR' not in bink_out

# Parse per-flip dirty counters and analyze presented RGBA frames
flip_lines = re.findall(r'T8B_DIRTY_FLIP [^\n]+', bink_out)
assert len(flip_lines) == 4, flip_lines
rgba_files = sorted(bink_dir.glob('present-*.rgba'), key=lambda p: int(p.stem.split('-')[1]))
assert len(rgba_files) == 4, rgba_files

bink_frames = []
prev_bytes = None
for idx, (rf, fline) in enumerate(zip(rgba_files, flip_lines), 1):
    data = rf.read_bytes()
    stats = analyze_bink_frame(data, 1920, 1080)
    write_png_from_bgra(data, 1920, 1080, bink_dir / f'bink_frame_{idx}.png')
    diff_from_prev = None
    if prev_bytes is not None:
        dp, md = diff_rgba(prev_bytes, data)
        diff_from_prev = dict(diff_pixels=dp, max_delta=md)
    prev_bytes = data
    counters = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', fline)}
    bink_frames.append(dict(frame=idx, file=bink_caps[idx - 1][0], target=bink_caps[idx - 1][1],
                            counters=counters, stats=stats, diff_from_prev=diff_from_prev))
    # Verify anomalies == 0 on every flip
    assert counters['t8_scan_unmapped'] == 0, (idx, counters)
    assert counters['t8_upload_unscanned'] == 0, (idx, counters)
    assert counters['t8_never_gpu_modified'] == 0, (idx, counters)

# Also render flip_002 fresh in its own single-frame session and compare against multi-frame frame 2!
bink_ref2 = pc / 'run-bink-ref-frame2'
bink_ref2.mkdir()
ref2_cache = bink_ref2 / 'clean-cache'
ref2_cache.mkdir()
ref2_out = run(
    ['xvfb-run', '-a', '-e', bink_ref2 / 'xvfb.log', '-s', '-screen 0 1280x720x24 -extension GLX',
     bink_bin, str(bink_local / 'flip_002.me1cap'), '0x56420000'],
    'run-bink-ref-frame2',
    cwd=bink_ref2,
    extra=dict(SDL_AUDIO_DRIVER='dummy', SDL_VIDEODRIVER='x11', LP_NUM_THREADS='1', XDG_DATA_HOME=str(ref2_cache)),
    timeout=180,
)
assert 'T8B_BINK_DONE frames=1' in ref2_out
ref2_rgba = sorted(bink_ref2.glob('present-*.rgba'))[0].read_bytes()
mf2_rgba = rgba_files[1].read_bytes()
ref2_dp, ref2_md = diff_rgba(mf2_rgba, ref2_rgba)
write_png_from_bgra(ref2_rgba, 1920, 1080, bink_ref2 / 'bink_ref_frame2.png')
bink_frame2_vs_fresh = dict(diff_pixels=ref2_dp, max_delta=ref2_md)
print('BINK_FRAME2_VS_FRESH', bink_frame2_vs_fresh, flush=True)
# Verify Frame 1 matches pure upstream f952 flip_001 bit-for-bit (proving green blocks in flip_001 are pre-existing upstream #498, not dirty-scanner regressions)
up_f1 = Path.home() / 'e3-t8b-flip001-diag-20261123/present-1.rgba'
bink_frame1_vs_upstream = None
if up_f1.exists():
    f1_dp, f1_md = diff_rgba(rgba_files[0].read_bytes(), up_f1.read_bytes())
    bink_frame1_vs_upstream = dict(bit_exact=(rgba_files[0].read_bytes() == up_f1.read_bytes()), diff_pixels=f1_dp, max_delta=f1_md)
    assert bink_frame1_vs_upstream['bit_exact'], bink_frame1_vs_upstream
    print('BINK_FRAME1_VS_UPSTREAM', bink_frame1_vs_upstream, flush=True)

# 5. Build Switch 2 library (-O2 -mno-outline-atomics -mtp=soft, NO test hooks!)
c = json.loads((base / 'toolchain-flags.json').read_text())
sw = [('-O2' if x == '-O0' else x).replace(str(base / 'include'), str(root / 'include')) for x in c['flags']]
sw += ['-mno-outline-atomics', '-D__SWITCH2__', '-include', str(root / 'include/t8_guest_memory.h')]

switch_sources = [
    ('backend.cpp.o', project / 'renderer/switch_videocore/abi/backend.cpp'),
    ('platform.o', project / 'renderer/switch_videocore/platform.cpp'),
    ('src__video_core__cache_storage.cpp.o', root / 'src/video_core/cache_storage.cpp'),
    ('src__video_core__renderer_vulkan__vk_pipeline_cache.cpp.o', root / 'src/video_core/renderer_vulkan/vk_pipeline_cache.cpp'),
    ('src__video_core__renderer_vulkan__vk_pipeline_serialization.cpp.o', root / 'src/video_core/renderer_vulkan/vk_pipeline_serialization.cpp'),
    ('src__video_core__amdgpu__liverpool.cpp.o', root / 'src/video_core/amdgpu/liverpool.cpp'),
    ('src__video_core__renderer_vulkan__vk_rasterizer.cpp.o', root / 'src/video_core/renderer_vulkan/vk_rasterizer.cpp'),
    ('src__video_core__renderer_vulkan__vk_shader_hle.cpp.o', root / 'src/video_core/renderer_vulkan/vk_shader_hle.cpp'),
    ('src__video_core__texture_cache__image.cpp.o', root / 'src/video_core/texture_cache/image.cpp'),
    ('src__video_core__buffer_cache__fault_manager.cpp.o', up / 'src/video_core/buffer_cache/fault_manager.cpp'),
    ('src__video_core__page_manager.cpp.o', root / 'src/video_core/page_manager.cpp'),
    ('src__video_core__buffer_cache__buffer_cache.cpp.o', root / 'src/video_core/buffer_cache/buffer_cache.cpp'),
    ('src__video_core__texture_cache__texture_cache.cpp.o', root / 'src/video_core/texture_cache/texture_cache.cpp'),
    ('src__shader_recompiler__backend__spirv__spirv_emit_context.cpp.o', root / 'src/shader_recompiler/backend/spirv/spirv_emit_context.cpp'),
    ('src__shader_recompiler__ir__passes__shader_info_collection_pass.cpp.o', up / 'src/shader_recompiler/ir/passes/shader_info_collection_pass.cpp'),
]
objects = [root / name for name, _ in switch_sources]
with ThreadPoolExecutor(max_workers=6) as ex:
    futs = [
        ex.submit(run, [c['cc'], *sw, '-I' + str(project / 'renderer/switch_videocore/abi'), '-c', source, '-o', root / name], 'switch-' + name)
        for name, source in switch_sources
    ]
    for fut in futs:
        fut.result()

archive = root / 'libshadps4_videocore_sw2.a'
shutil.copy2(archive_base, archive)
prefix = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
run([prefix + 'ar', 'rD', archive, *objects], 'archive')
run([c['cc'], '-specs=/opt/devkitpro/libounce/switch.specs', '-mcpu=cortex-a78c+crypto', '-mtp=soft', '-fPIE',
     '-o', root / 'bank.elf', o2 / 'link_bank.cpp.o', '-Wl,--whole-archive', archive, '-Wl,--no-whole-archive',
     '-L/opt/devkitpro/portlibs/switch2/lib', '-L/opt/devkitpro/libounce/lib', '-lkaihen', '-lvulkan', '-lnx', '-lm'],
    'whole-archive')
assert not run([prefix + 'nm', '-u', root / 'bank.elf'], 'bank-undefined').strip()
run(['python3', project / 'scripts/t8b_audit_switch_tls.py', archive, root / 'tls-audit.json', '--require-clean'], 'tls-audit')

names = subprocess.check_output([prefix + 'ar', 't', str(archive)], text=True).splitlines()
assert len(names) == 185, len(names)
rows = []
changed = []
for name in names:
    before = subprocess.check_output([prefix + 'ar', 'p', str(archive_base), name])
    after = subprocess.check_output([prefix + 'ar', 'p', str(archive), name])
    same = (before == after)
    if not same:
        changed.append(name)
    rows.append(dict(member=name, sha256=hashlib.sha256(after).hexdigest(), same_as_accepted_O2=same))
assert set(changed).issubset({p.name for p in objects}), (changed, [p.name for p in objects])
for req_member in [
    'backend.cpp.o',
    'src__video_core__amdgpu__liverpool.cpp.o',
    'src__video_core__renderer_vulkan__vk_rasterizer.cpp.o',
    'src__video_core__buffer_cache__buffer_cache.cpp.o',
    'src__video_core__texture_cache__texture_cache.cpp.o',
]:
    assert req_member in changed, (req_member, changed)

summary = dict(
    base_sha256=sha(archive_base),
    archive_bytes=archive.stat().st_size,
    archive_sha256=sha(archive),
    member_count=len(names),
    changed_members=changed,
    member_manifest=rows,
    regressions_passed=True,
    bink_multiframe=bink_frames,
    bink_frame1_vs_upstream=bink_frame1_vs_upstream,
    bink_frame2_vs_fresh=bink_frame2_vs_fresh,
)
(root / 'summary.json').write_text(json.dumps(summary, indent=2))
# Archive stays in the isolated build directory pending audit.
print('DIRTY_SCANNER_READY', summary['archive_bytes'], summary['archive_sha256'], flush=True)
