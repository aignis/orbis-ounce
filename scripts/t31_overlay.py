import argparse,subprocess,shutil
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--source',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
r=Path(__file__).resolve().parents[1]
subprocess.run(['python3',str(r/'scripts/t292_overlay.py'),'--source',str(a.source),'--output',str(a.output)],check=True)
b=a.output/'src/video_core'
# Header constants do not change any object layout. Keep the 40-bit PC fixture.
h=Path('/home/icasula/e2-t180-nro18/out/t180/overlay/include/video_core/buffer_cache/buffer_cache.h').read_text()
h=h.replace('static constexpr u64 CACHING_NUMPAGES = u64{1} << (40 - CACHING_PAGEBITS);',"""#ifdef __SWITCH__
    static constexpr u64 CACHING_NUMPAGES = u64{1} << (36 - CACHING_PAGEBITS);
#else
    static constexpr u64 CACHING_NUMPAGES = u64{1} << (40 - CACHING_PAGEBITS);
#endif""")
p=a.output/'include/video_core/buffer_cache/buffer_cache.h';p.parent.mkdir(parents=True,exist_ok=True);p.write_text(h)
p=b/'buffer_cache/buffer_cache.cpp';s=p.read_text().replace('#include "t292_budget.h"','#include "t292_budget.h"\n#include "t31_metrics.h"')
s=s.replace('t292_pc_bank.inc','t31_pc_bank.inc')
s=s.replace('StagingBufferSize = 512_MB','StagingBufferSize = 128_MB').replace('DeviceBufferSize = 128_MB','DeviceBufferSize = 64_MB')
s=s.replace('    lru_cache.ForEachItemBelow(gc_tick,', '    const bool aggressive = before >= T292::Budget();\n    const auto ticks_to_destroy = std::min<uint64_t>(aggressive ? 80 : 160, gc_tick);\n    lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy,')
s=s.replace('before < T292::Budget()', 'before < T292::Budget()/2')
s=s.replace('    const auto original_addr = device_addr;', '    T31::CheckVA(device_addr, wanted_size, CACHING_NUMPAGES * CACHING_PAGESIZE);\n    const auto original_addr = device_addr;')
s=s.replace('    const auto [data, offset] = staging_buffer.Map(size, instance.StorageMinAlignment());','    if (size > StagingBufferSize) return ObtainBuffer(gpu_addr, size, false, false);\n    const auto [data, offset] = staging_buffer.Map(size, instance.StorageMinAlignment());')
s=s.replace('    const auto [staging, offset] = staging_buffer.Map(total_size_bytes);','    T31::Peak(T31::staging_peak, total_size_bytes);\n    const auto [staging, offset] = staging_buffer.Map(total_size_bytes);')
s=s.replace('    vk::BufferCopy copy = {\n        .srcOffset = 0,','    T31::Peak(T31::staging_peak, num_bytes);\n    vk::BufferCopy copy = {\n        .srcOffset = 0,')
s=s.replace('// For large one time transfers use a temporary host buffer.','++T31::fallback;\n        // For large one time transfers use a temporary host buffer.')
p.write_text(s)
p=b/'buffer_cache/buffer.cpp';s=p.read_text();s='#include "t31_metrics.h"\n'+s
s=s.replace('    mapped_size = size;', '    if (usage == MemoryUsage::DeviceLocal) T31::Peak(T31::device_peak, offset + size);\n    if (usage == MemoryUsage::Upload) T31::Peak(T31::staging_peak, size);\n    mapped_size = size;')
p.write_text(s)
p=b/'texture_cache/texture_cache.cpp';s=p.read_text().replace('#include "t292_budget.h"','#include "t292_budget.h"\n#include "t31_metrics.h"')
s=s.replace('trigger_gc_memory = pressure_gc_memory = critical_gc_memory = T292::Budget();', 'trigger_gc_memory = T292::Budget()/2;\n    pressure_gc_memory = T292::Budget()*7/10;\n    critical_gc_memory = T292::Budget()*85/100;')
s=s.replace('        --num_deletions;\n        auto& image = slot_images[image_id];','        ++T31::visited;\n        auto& image = slot_images[image_id];')
s=s.replace('if (tiled && download) {','if (tiled && download) {\n            ++T31::skipped;').replace('if (download && !pressured) {','if (download && !pressured) {\n            ++T31::skipped;')
s=s.replace('        FreeImage(image_id);\n        if (total_used_memory', '        --num_deletions;\n        ++T31::evicted;\n        FreeImage(image_id);\n        if (total_used_memory')
# Number currently registered: registration/unregistration functions inspected by the bank.
s=s.replace('void TextureCache::RegisterImage(ImageId image_id) {','void TextureCache::RegisterImage(ImageId image_id) {\n    ++T31::registered;')
s=s.replace('void TextureCache::UnregisterImage(ImageId image_id) {','void TextureCache::UnregisterImage(ImageId image_id) {\n    --T31::registered;')
p.write_text(s)
p=b/'renderer_vulkan/vk_instance.cpp';s=p.read_text().replace('    limits.fill(3200ull * 1024 * 1024);','    limits.fill(0);').replace('        .pHeapSizeLimit = limits.data(),','');p.write_text(s)
