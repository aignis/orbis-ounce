# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep guest-dependent work inside the cooperative HLE interval.
The queue and Vulkan ownership remain upstream's; only completion policy changes.
"""
import shutil

def generate(root, upstream, project):
    shutil.copy2(project / 'renderer/switch_videocore/include/t27_submit.h', root / 'include/t27_submit.h')
    p = root / 'include/video_core/renderer_vulkan/vk_rasterizer.h'
    text = p.read_text()
    needle = '    void OnSubmit();'
    assert needle in text
    text = text.replace(needle, needle + "\n    void T27MarkGuestDependency() { t27_guest_dependency = true; }\n    bool T27TakeGuestDependency() { return std::exchange(t27_guest_dependency, false); }")
    needle = '    bool attachment_feedback_loop{};'
    assert needle in text
    text = text.replace(needle, needle + '\n    bool t27_guest_dependency{};')
    p.write_text('#include <utility>\n' + text)
    p = root / 'src/video_core/renderer_vulkan/vk_rasterizer.cpp'
    text = p.read_text()
    assert '    if (uses_dma) {' in text
    text = text.replace('    if (uses_dma) {', '    if (uses_dma) {\n        t27_guest_dependency = true;')
    p.write_text(text)
    # Buffer readback callbacks otherwise capture stack locals by reference.
    # Complete guest writes before returning to guest, in both comparison modes.
    p = root / 'src/video_core/buffer_cache/buffer_cache.cpp'
    text = p.read_text()
    needle = '        scheduler.DeferOperation(write_data);'
    assert needle in text
    text = text.replace(needle, '        scheduler.Finish();\n        write_data();')
    p.write_text(text)
    p = root / 'src/video_core/texture_cache/texture_cache.cpp'
    text = p.read_text()
    needle = 'void TextureCache::DownloadImageMemory(ImageId image_id, bool sync) {'
    assert needle in text
    text = text.replace(needle, needle + '\n    sync = true; // T27: no guest writes may outlive the cooperative HLE.')
    p.write_text(text)

    # EOP/EOS/ReleaseMem and command-processor guest stores must not become
    # visible to the cooperative guest while preceding GPU work is still live.
    p = root / 'src/video_core/amdgpu/liverpool.cpp'
    text = p.read_text()
    for opcode in ['EventWrite', 'EventWriteEos', 'EventWriteEop', 'ReleaseMem', 'WriteData']:
        needle = 'case PM4ItOpcode::' + opcode + ': {'
        assert needle in text
        text = text.replace(needle, needle + '\n                if (rasterizer) rasterizer->T27MarkGuestDependency();')
    p.write_text(text)
