"""Apply NRO30 policy to the sealed exact27 overlay (also patches its PC branches)."""
import argparse,re,shutil
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('--source',type=Path,required=True)
p.add_argument('--output',type=Path,required=True)
a=p.parse_args()
shutil.copytree(a.source,a.output,dirs_exist_ok=False)
def edit(rel,fn):
 p=a.output/'src/video_core'/rel
 s=fn(p.read_text())
 s=s.replace('namespace VideoCore {','#include "t292_budget.h"\nnamespace VideoCore {') if 'namespace VideoCore {' in s else s.replace('namespace Vulkan {','#include "t292_budget.h"\nnamespace Vulkan {')
 p.write_text(s)
def buffers(s):
 s=s.replace('    memory_tracker = std::make_unique<MemoryTracker>(tracker);','    memory_tracker = std::make_unique<MemoryTracker>(tracker);\n#include "t292_pc_bank.inc"')
 # Use a single allocator-wide accounting basis, independently of EXT_memory_budget.
 s=re.sub(r'    // Set up garbage collection parameters.*?\n}\n',
          '    trigger_gc_memory = critical_gc_memory = T292::Budget();\n}\n',s,flags=re.S)
 s=s.replace('    if (dirty_scanner) {','    T292::Touch(&buffer, scheduler.CurrentTick());\n    if (dirty_scanner) {')
 # Some native branches lack the scanner: mark entry rather than upload-only touch.
 s=s.replace('bool is_texel_buffer) {\n', 'bool is_texel_buffer) {\n    T292::Touch(&buffer, scheduler.CurrentTick());\n')
 s=s.replace('    const size_t dst_base_offset = overlap.CpuAddr()',
             '    T292::Touch(&new_buffer, scheduler.CurrentTick());\n    T292::Touch(&overlap, scheduler.CurrentTick());\n    const size_t dst_base_offset = overlap.CpuAddr()')
 # Image/metadata writes bypass ObtainBuffer(is_written). Preserve GPU ownership.
 s=s.replace('            buffer.Fill(buffer.Offset(device_addr), size, ZmaskUncompressed);',
             '            gpu_modified_ranges.Add(device_addr, size);\n            buffer.Fill(buffer.Offset(device_addr), size, ZmaskUncompressed);')
 s=s.replace('    tile_manager.TileImage(image, buffer_copies, buffer.Handle(), buf_offset, copy_size);',
             '    gpu_modified_ranges.Add(device_addr, size);\n    tile_manager.TileImage(image, buffer_copies, buffer.Handle(), buf_offset, copy_size);')
 start='void BufferCache::RunGarbageCollector() {'
 body='void BufferCache::RunGarbageCollector() {\n#ifdef T292_PC_BANK\n    if (T292::bank_pending) { T292::bank_pending=false; T292::bank(std::getenv("T292_PROTECTION") != nullptr); }\n#endif\n    ++gc_tick;\n    const auto before = T292::BlockBytes(instance.GetAllocator());\n    if (!T292_BUFFER_GC || before < T292::Budget()) return;\n    unsigned count = 0;\n    uint64_t retired = 0;\n    lru_cache.ForEachItemBelow(gc_tick, [&](BufferId id) {\n        Buffer& buffer = slot_buffers[id];\n        if (buffer.is_deleted || !T292::Old(&buffer, scheduler.CurrentTick()) ||\n            gpu_modified_ranges.Intersects(buffer.CpuAddr(), buffer.SizeBytes()) ||\n            IsRegionGpuModified(buffer.CpuAddr(), buffer.SizeBytes())) return false;\n        // Unregister immediately; physical destruction keeps exact27\'s deferred lifetime.\n        // Every page must upload again, including bytes not rewritten by the CPU.\n        memory_tracker->MarkRegionAsCpuModified(buffer.CpuAddr(), buffer.SizeBytes());\n        retired += buffer.SizeBytes();\n        DeleteBuffer(id);\n        return ++count == 64;\n    });\n    if (retired) T292::RecordEvicted(retired);\n    if (count) std::fprintf(stderr, "T292_GC blocks_before=%llu retired=%llu count=%u tick=%llu\\n",\n        (unsigned long long)before, (unsigned long long)retired, count,\n        (unsigned long long)scheduler.CurrentTick());\n}\n\n'
 s=re.sub(r'void BufferCache::RunGarbageCollector\(\) \{.*?(?=void BufferCache::TouchBuffer)',lambda m:body,s,flags=re.S)
 s=s.replace('        SynchronizeBuffer(buffer, start, size, false, false);','        SynchronizeBuffer(buffer, start, size, false, false);\n        gpu_modified_ranges.Add(start, size);\n')
 s=s.replace('    Unregister(buffer_id);','    T292::last_use.erase(&buffer);\n    Unregister(buffer_id);')
 return s
def textures(s):
 s=re.sub(r'    // Set up garbage collection parameters.*?\n}\n',
          '    trigger_gc_memory = pressure_gc_memory = critical_gc_memory = T292::Budget();\n}\n',s,flags=re.S)
 s=s.replace('    if (instance.CanReportMemoryUsage()) {\n        total_used_memory = instance.GetDeviceMemoryUsage();\n    }',
             '    total_used_memory = T292::BlockBytes(instance.GetAllocator());')
 return s
def instance(s):
 s=s.replace('    const VmaAllocatorCreateInfo allocator_info = {',
             '    std::array<VkDeviceSize, VK_MAX_MEMORY_HEAPS> limits;\n    limits.fill(3200ull * 1024 * 1024);\n    (void)T292::Budget();\n    const VmaAllocatorCreateInfo allocator_info = {')
 s=s.replace('        .pVulkanFunctions = &functions,','        .pHeapSizeLimit = limits.data(),\n        .pVulkanFunctions = &functions,')
 return s
edit('buffer_cache/buffer_cache.cpp',buffers)
edit('texture_cache/texture_cache.cpp',textures)
edit('renderer_vulkan/vk_instance.cpp',instance)
