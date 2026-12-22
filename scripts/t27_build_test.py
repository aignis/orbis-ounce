# Build T27 on WSL ext4 using CI clang-19/libc++.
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
(pc / 'src/backend.cpp').write_text((project / 'renderer/switch_videocore/abi/backend.cpp').read_text() + (project / 'tests/t27_submit/backend_probe.inc').read_text())
shutil.copy2(old / 'readback.o', pc / 'readback.o')

# Copy ONLY the overlay headers needed on PC (never Switch platform stubs like sdl_window.h/core/memory.h)
pc_inc = root / 'pc-inc'
for rel in [
    't8_dirty_scanner.h',
    't27_submit.h',
    't8_fps_hud.h',
    't8_frame_profile.h',
    't8_invalidation_queue.h',
    't8_shutdown_guard.h',
    'lift_vc_profile.h',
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
pc_items = [(name, path) for name, path in pc_items if name not in ['regressions', 'bink_main']]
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


# Exercise the actual ABI and inherited queue, rather than mock queues.
main = (old / 'src/main.cpp').read_text()
main = main.replace('extern Frontend::WindowSDL* g_window;', 'extern Frontend::WindowSDL* g_window;\nextern "C" void t27_queue_probe(uint64_t);\nextern "C" void t27_close_probe(uint64_t);')
main = main.replace('  const auto& info=m.at("presentation");', '  t27_queue_probe(cap.submits.front().dcb);\n  const auto& info=m.at("presentation");')
main = main.replace('  trace("present",lift_vc_present(0,1));', """  // Rewrite inputs through backing aliases before first present.
  if(std::getenv("T27_REWRITE_GUEST")){
   size_t rewritten=0;
   for(auto r:cap.ranges){
    if(r.guest<0x400000 || (r.guest<target+(32ULL<<20) && r.guest+r.size>target))continue;
    std::vector<uint8_t> poison(r.size,0xA5);
    check(memory->TryWriteBacking(reinterpret_cast<void*>(r.guest),poison.data(),poison.size()),"resource poison");
    rewritten+=poison.size();
   }
   std::fprintf(stderr,"T27_TEST guest_rewrite_bytes=%zu\\n",rewritten);
  }
  trace("present",lift_vc_present(0,1));""")
main=main.replace('  lift_vc_shutdown();std::fprintf', '  t27_close_probe(cap.submits.front().dcb);std::fprintf')
(pc/'src/t27_main.cpp').write_text(main)
run([*flags,'-c',pc/'src/t27_main.cpp','-o',pc/'main.o'],'pc-main')
link_pc(pc/'main.o',pc/'native-replay','pc-link')
results={}
for mode in ['sync','async','sync-repeat']:
 for rewrite in ([False] if mode=='sync-repeat' else [False,True]):
  label=mode+('-rewrite' if rewrite else '-stable');rd=pc/label;rd.mkdir();(rd/'user-data').mkdir()
  extra=dict(SDL_AUDIO_DRIVER='dummy',SDL_VIDEODRIVER='x11',LP_NUM_THREADS='1',T27_ASYNC_SUBMIT='1' if mode=='async' else '0',XDG_DATA_HOME=str(rd/'user-data'))
  if rewrite:extra['T27_REWRITE_GUEST']='1'
  out=run(['xvfb-run','-a','-e',rd/'xvfb.log','-s','-screen 0 1280x720x24 -extension GLX',pc/'native-replay',up.parent/'generic-1686-v1/manifest.json','0x56420000'],label,cwd=rd,extra=extra,timeout=240)
  assert 'T8B_ERROR' not in out and 'T8B_NATIVE_FAIL' not in out
  if mode=='async':
   assert 'guest_progress_while_gpu_blocked=1 pending=2' in out
   assert 'backpressure=PASS callbacks=1,2' in out
   assert 'shutdown_pending=PASS' in out
  if rewrite:assert re.search(r'guest_rewrite_bytes=[1-9][0-9]*',out)
  assert 'resource_bytes_while_blocked=PASS bytes=64' in out
  assert 'write_data_eop=PASS bytes=4433221188776655' in out
  paths=sorted(rd.glob('present-*.rgba'))
  assert len(paths)==3, paths
  results[label]=dict(snapshot_sha256=sha(rd/'t27-snapshot.bin'),images={x.name:sha(x) for x in paths},async_submits=out.count('T27_SUBMIT sync=0'),guest_dependency_fallbacks=out.count('guest_dependency=1'))
# This archived frame has a known +/-1 channel raster variation across PC runs.
# Compare every byte, expose differences, and enforce the historical 40-pixel/1-unit bound.
comparisons={}
for a,b in [('sync-stable','async-stable'),('sync-rewrite','async-rewrite'),('sync-stable','sync-repeat-stable'),('async-stable','async-rewrite')]:
 for image in results[a]['images']:
  left=(pc/a/image).read_bytes();right=(pc/b/image).read_bytes()
  assert len(left)==len(right)
  changed=sum(left[i:i+4]!=right[i:i+4] for i in range(0,len(left),4))
  maximum=max(abs(x-y) for x,y in zip(left,right))
  comparisons[a+'/'+b+'/'+image]=dict(changed_pixels=changed,max_channel_delta=maximum,bit_exact=left==right)
  assert changed<=40 and maximum<=1,(a,b,image,changed,maximum)
assert len({r['snapshot_sha256'] for r in results.values()})==1,'resource bytes differ between modes'
summary=dict(scope='Real video_core ABI producer with guest backing; no lifted game execution in this PC bank.',comparisons=comparisons,base='4d323e05',toolchain=flags[0],results=results,queue_capacity=2,cp_guest_overlap=False,gpu_producer_overlap=True)
(root/'summary.json').write_text(json.dumps(summary,indent=2))
print('T27_PASS',flush=True)
