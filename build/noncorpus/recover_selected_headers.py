"""Restore selected fallback headers; prove generated shader text in control objects."""
import hashlib, json, os, re, subprocess
from pathlib import Path
W = Path(__file__).resolve().parents[2]
R = Path(os.environ.get('O2O_ROOT', W)).resolve()
U = Path('/home/icasula/e3-t5-f952-20261123/upstream')
def sha(b): return hashlib.sha256(b).hexdigest()
def git(*args): return subprocess.check_output(['git', '-C', str(U), *args])
commit = git('rev-parse', 'HEAD').decode().strip()
assert commit.startswith('f952ac205'), commit
records = []
for path in ['common/scope_exit.h', 'core/platform.h', 'video_core/renderer_vulkan/vk_shader_hle.h']:
    origin = 'src/'+path; payload = git('show', commit+':'+origin)
    assert payload == (U/origin).read_bytes()
    dest = W/'renderer/base133/base'/path
    if dest.exists(): assert dest.read_bytes() == payload, dest
    dest.parent.mkdir(parents=True, exist_ok=True); dest.write_bytes(payload)
    records.append(dict(path=str(dest.relative_to(W)), sha256=sha(payload), upstream_commit=commit, upstream_path=origin, upstream_blob=git('rev-parse', commit+':'+origin).decode().strip(), basis='Exact committed fallback header from the selected upstream source root; source root present in T3602 effective command'))
ar = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ar'
archive = R/'out/t3602/libvideocore-t3602.a'
for name, member in [('fault_buffer_process_comp.h', 'src__video_core__buffer_cache__fault_manager.cpp.o'), ('tiling_comp.h', 'src__video_core__texture_cache__tile_manager.cpp.o')]:
    origin = U.parent/'build/src/video_core/host_shaders/include/video_core/host_shaders'/name
    data = origin.read_bytes(); selected_git = None
    if name == 'tiling_comp.h':
        selected_git = dict(commit='8d73a6c6d2eb1a9baa54eedb59288c86528b81f9', path='renderer/switch_videocore/nro32/include/video_core/host_shaders/tiling_comp.h')
        data = subprocess.check_output(['git', '--git-dir='+str(R/'.git'), 'show', selected_git['commit']+':'+selected_git['path']])
    matches = re.findall(rb'R"shader_src\((.*?)\)shader_src"', data, re.S)
    assert len(matches) == 1
    compiled = subprocess.check_output([ar, 'p', str(archive), member])
    assert matches[0] in compiled, ('shader source differs from selected control object', name)
    dest = W/'third_party/noncorpus/generated/host-shaders/include/video_core/host_shaders'/name
    if dest.exists(): assert dest.read_bytes() == data
    dest.parent.mkdir(parents=True, exist_ok=True); dest.write_bytes(data)
    records.append(dict(path=str(dest.relative_to(W)), sha256=sha(data), historical_path=str(origin), selected_git=selected_git, selected_control_archive_sha256=sha(archive.read_bytes()), control_member=member, control_member_sha256=sha(compiled), embedded_shader_bytes=len(matches[0]), embedded_shader_sha256=sha(matches[0]), embedded_shader_identical=True))
(W/'build/noncorpus/selected-header-pins.json').write_text(json.dumps(dict(files=records, regenerated=False, substituted_versions=False), indent=2)+'\n')
print('PASS three exact upstream headers and two frozen shader headers, shader text identical inside control objects')
