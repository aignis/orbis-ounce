#!/usr/bin/env python3
# Produce isolated sources from the accepted f952 overlay.
import argparse, os, subprocess, tempfile
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--upstream',type=Path,required=True);p.add_argument('--instance-overlay',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
# The baseline is pinned by integration's own recipe and shadPS4 f952 git objects.
root=Path(__file__).resolve().parents[1]
def git(repo,*args): return subprocess.check_output(['git','-C',str(repo),*args])
base='b7c806118ef2da52b6038164e6ba0418f4a13e47'
upstream_commit='f952ac205b8b31f52e47c37a15e0b22b9558f2aa'
recipe=git(root,'show',base+':scripts/t8_prepare_overlay.py')
for rel in ('src/video_core/buffer_cache/buffer.cpp','src/video_core/renderer_vulkan/vk_instance.cpp'):
 expected=git(a.upstream,'show',upstream_commit+':'+rel)
 if (a.upstream/rel).read_bytes()!=expected: raise SystemExit('untrusted upstream source: '+rel)
# Run precisely the integration recipe through its instance generation in an isolated output.
marker=b"rel='video_core/renderer_vulkan/vk_platform.cpp'"
if recipe.count(marker)!=1: raise SystemExit('unexpected integration generator')
with tempfile.TemporaryDirectory() as tmp:
 t=Path(tmp); (t/'e3-t5-f952-20261123').mkdir(); (t/'e3-t5-f952-20261123/upstream').symlink_to(a.upstream.resolve(),target_is_directory=True)
 output=t/'overlay'; env=dict(os.environ,HOME=str(t),T8_OVERLAY_ROOT=str(output))
 subprocess.run(['python3','-c',recipe.split(marker,1)[0].decode('utf-8')],env=env,check=True)
 generated=output/'src/video_core/renderer_vulkan/vk_instance.cpp'
 if generated.read_bytes()!=a.instance_overlay.read_bytes(): raise SystemExit('instance overlay differs from integration recipe')
 print('BASELINE_SOURCES_BYTE_IDENTICAL integration='+base+' upstream='+upstream_commit,flush=True)
b=(a.upstream/'src/video_core/buffer_cache/buffer.cpp').read_text()
needle='    ASSERT_MSG(result == VK_SUCCESS, "Failed allocating buffer with error {}",'
assert b.count(needle)==1
b=b.replace('#include <vk_mem_alloc.h>','#include <vk_mem_alloc.h>\n#ifdef __SWITCH__\n#include "t8_oom_diag.cpp"\n#endif',1).replace(needle,'#ifdef __SWITCH__\n    if (result != VK_SUCCESS) t8_oom_report(allocator, &buffer_ci_unsafe, &alloc_ci, result);\n#endif\n'+needle,1)
i=a.instance_overlay.read_text();assert i.startswith('#ifdef __SWITCH__\n');i=i.replace('#include <vk_mem_alloc.h>','#include <vk_mem_alloc.h>\n#include "t8_oom_diag.h"',1)
needle='    const VkResult result = vmaCreateAllocator(&allocator_info, &allocator);\n    if (result != VK_SUCCESS) {'
replacement='    const VkResult result = vmaCreateAllocator(&allocator_info, &allocator);\n    if (result == VK_SUCCESS) {\n        auto query = reinterpret_cast<PFN_vkGetDeviceBufferMemoryRequirements>(\n            VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr(*device, "vkGetDeviceBufferMemoryRequirements"));\n        t8_oom_init(allocator, *device, supports_memory_budget, allocator_info.flags, query);\n    }\n    if (result != VK_SUCCESS) {'
assert i.count(needle)==2;i=i.replace(needle,replacement,1)
for path,data in [('src/video_core/buffer_cache/buffer.cpp',b),('src/video_core/renderer_vulkan/vk_instance.cpp',i)]:
 target=a.output/path;target.parent.mkdir(parents=True,exist_ok=True);target.write_text(data)
