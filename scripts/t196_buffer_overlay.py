#!/usr/bin/env python3
"""Run after T149/final18 overlays. Rebuild the three emitted translation units.
Diagnostic implementation is included by existing t8_oom_diag.cpp in buffer.cpp.
Does not alter allocation, overlap, lifetime, synchronization or GC policy.
"""
from pathlib import Path
import argparse,json,hashlib
p=argparse.ArgumentParser();p.add_argument('--source',type=Path,required=True);p.add_argument('--cache-source',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
def replace(s,old,new):
 assert s.count(old)==1,(old,s.count(old))
 return s.replace(old,new,1)
result={}
for rel in ['buffer_cache/buffer_cache.cpp','buffer_cache/buffer.cpp','renderer_vulkan/vk_instance.cpp']:
 s=((a.cache_source if rel=='buffer_cache/buffer_cache.cpp' else a.source)/'src/video_core'/rel).read_text();assert 't196_' not in s
 if rel=='buffer_cache/buffer_cache.cpp':
  # Instrument only the first (__SWITCH__) implementation.
  head,tail=s.split('#else',1)
  head=replace(head,'#include "video_core/texture_cache/texture_cache.h"','#include "video_core/texture_cache/texture_cache.h"\n#include "t196_buffer_diag.h"')
  head=replace(head,'BufferId BufferCache::CreateBuffer(VAddr device_addr, u32 wanted_size) {','BufferId BufferCache::CreateBuffer(VAddr device_addr, u32 wanted_size) {\n    const auto original_addr = device_addr;\n    const auto original_size = wanted_size;')
  needle='    const u32 size = static_cast<u32>(overlap.end - overlap.begin);'
  head=replace(head,needle,needle+"""
    auto union_begin = device_addr;
    auto union_end = device_addr_end;
    u64 overlap_bytes = 0;
    for (const auto id : overlap.ids) {
        const auto& old = slot_buffers[id];
        union_begin = std::min(union_begin, old.CpuAddr());
        union_end = std::max(union_end, old.CpuAddr() + old.SizeBytes());
        overlap_bytes += old.SizeBytes();
    }
    t196_range(original_addr, original_size, device_addr, device_addr_end,
               union_begin, union_end, overlap.begin, overlap.end,
               overlap.ids.size(), overlap_bytes, overlap.has_stream_leap,
               scheduler.CurrentTick(), scheduler.GetMasterSemaphore()->KnownGpuTick());""")
  head=replace(head,'    auto& new_buffer = slot_buffers[new_buffer_id];','    auto& new_buffer = slot_buffers[new_buffer_id];\n    t196_lifetime("create", new_buffer_id.index, new_buffer.CpuAddr(), new_buffer.SizeBytes(), scheduler.CurrentTick(), scheduler.GetMasterSemaphore()->KnownGpuTick(), 0);')
  head=replace(head,'    scheduler.DeferOperation([this, buffer_id] { slot_buffers.erase(buffer_id); });',"""    const auto bytes = buffer.SizeBytes();
    const auto address = buffer.CpuAddr();
    const auto retirement = scheduler.CurrentTick();
    t196_lifetime("retire", buffer_id.index, address, bytes, retirement,
                   scheduler.GetMasterSemaphore()->KnownGpuTick(), retirement);
    scheduler.DeferOperation([this, buffer_id, bytes, address, retirement] {
        slot_buffers.erase(buffer_id);
        t196_lifetime("destroy", buffer_id.index, address, bytes, scheduler.CurrentTick(),
                       scheduler.GetMasterSemaphore()->KnownGpuTick(), retirement);
    });""")
  s=head+'#else'+tail
 elif rel=='buffer_cache/buffer.cpp':
  s=replace(s,'    VkResult result = vmaCreateBuffer(', '    t196_vma_begin(buffer_ci_unsafe.size);\n    VkResult result = vmaCreateBuffer(')
  s=replace(s,'    if (result != VK_SUCCESS) t8_oom_report(', '    t196_vma_end(static_cast<int32_t>(result));\n    if (result != VK_SUCCESS) t8_oom_report(')
 else:
  s=replace(s,'#include "t8_oom_diag.h"','#include "t8_oom_diag.h"\n#include "t196_buffer_diag.h"')
  needle='        .vkGetDeviceProcAddr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr,'
  # Original source contains both Switch and untouched host versions.
  assert s.count(needle)==2
  s=s.replace(needle,needle+'\n        .vkAllocateMemory = t196_wrap_allocate(VULKAN_HPP_DEFAULT_DISPATCHER.vkAllocateMemory),',1)
 result[rel]=s
# Fail before writing on unexpected source shapes.
a.output.mkdir(parents=True,exist_ok=False)
for rel,s in result.items():
 dst=a.output/'src/video_core'/rel;dst.parent.mkdir(parents=True,exist_ok=True);dst.write_text(s)
print(json.dumps({rel:hashlib.sha256(s.encode()).hexdigest() for rel,s in result.items()},indent=2))
