#!/usr/bin/env python3
import argparse,hashlib,json
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('--source',type=Path,required=True)
p.add_argument('--output',type=Path,required=True)
a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
def once(s,old,new):
 assert s.count(old)==1,(old,s.count(old))
 return s.replace(old,new,1)
result={}
for rel in ['buffer_cache/buffer.cpp','renderer_vulkan/vk_instance.cpp']:
 s=(a.source/'src/video_core'/rel).read_text()
 if rel.endswith('buffer.cpp'):
  s=once(s,'#include <vk_mem_alloc.h>','#include <vk_mem_alloc.h>\n#include "m2_buffer_allocation.h"')
  s=once(s,'    const VmaAllocationCreateFlags bda_flag =\n        with_bda ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0;','    const VmaAllocationCreateFlags bda_flag = 0; // M2: BDA uses shared VMA blocks.')
  s=once(s,'        vmaDestroyBuffer(allocator, buffer, allocation);','        vmaDestroyBuffer(allocator, buffer, allocation);\n        M2::Snapshot(allocator, \"destroy\");')
  s=once(s,'VkResult result = vmaCreateBuffer(','VkResult result = M2::CreateBuffer(')
 else:
  assert s.count('        .device = *device,\n        .pVulkanFunctions = &functions,')==2
  positions=[i for i in range(len(s)) if s.startswith('void Instance::CreateAllocator() {',i)]
  assert len(positions)==2 and '#else' in s[positions[0]:positions[1]]
  needle='        .device = *device,\n        .pVulkanFunctions = &functions,'
  assert s[positions[0]:positions[1]].count(needle)==s[positions[1]:].count(needle)==1
  s=s.replace('        .device = *device,\n        .pVulkanFunctions = &functions,','        .device = *device,\n        .preferredLargeHeapBlockSize = 64ull * 1024 * 1024,\n        .pVulkanFunctions = &functions,')
 dst=a.output/'src/video_core'/rel;dst.parent.mkdir(parents=True,exist_ok=True);dst.write_text(s)
 result[rel]=hashlib.sha256(s.encode()).hexdigest()
print(json.dumps(result,indent=2))
