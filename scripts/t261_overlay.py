import argparse,subprocess,sys,shutil
from pathlib import Path
p=argparse.ArgumentParser()
for n in ['source','platform','output']:p.add_argument('--'+n,type=Path,required=True)
a=p.parse_args();r=Path(__file__).resolve().parents[1]
subprocess.run([sys.executable,r/'scripts/t249_oom_overlay.py','--source',a.source,'--platform',a.platform,'--output',a.output],check=True)
def once(s,old,new):
 assert s.count(old)==1,(old,s.count(old));return s.replace(old,new,1)
p=a.output/'src/video_core/buffer_cache/buffer.cpp';s=p.read_text()
s=once(s,'#include <vk_mem_alloc.h>','#include <vk_mem_alloc.h>\n#include "m2_buffer_allocation.h"')
s=once(s,'with_bda ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0','0 /* T261 M2 shared blocks */')
s=once(s,'const VkResult r = vmaCreateBuffer(','const VkResult r = M2::CreateBuffer(')
s=once(s,'vmaDestroyBuffer(allocator, buffer, allocation);','vmaDestroyBuffer(allocator, buffer, allocation);\n        M2::Snapshot(allocator,"destroy");');p.write_text(s)
p=a.output/'src/video_core/renderer_vulkan/vk_instance.cpp';s=p.read_text()
s=once(s,'        .device = *device,\n        .pDeviceMemoryCallbacks', '        .device = *device,\n        .preferredLargeHeapBlockSize = 64ull * 1024 * 1024,\n        .pDeviceMemoryCallbacks');p.write_text(s)
growth=a.output.parent/'growth-overlay'
subprocess.run([sys.executable,r/'scripts/t209_growth_overlay.py','--source',a.output,'--output',growth],check=True)
shutil.copyfile(growth/'src/video_core/buffer_cache/buffer_cache.cpp',a.output/'src/video_core/buffer_cache/buffer_cache.cpp')
