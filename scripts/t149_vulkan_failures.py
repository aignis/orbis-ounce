#!/usr/bin/env python3
"""Add emergency phase/failure records to final Vulkan overlay sources.
Run AFTER the graphics/OOM overlays and compile these output translation units
with -I<output>/include. No source in the input tree is overwritten.
"""
from pathlib import Path
import argparse,re,json,shutil,hashlib
p=argparse.ArgumentParser();p.add_argument('--source',type=Path,required=True);p.add_argument('--base',type=Path);p.add_argument('--output',type=Path,required=True);a=p.parse_args();a.output.mkdir(parents=True,exist_ok=False)
root=Path(__file__).resolve().parents[1];(a.output/'include').mkdir();shutil.copyfile(root/'runtime/switch/source/lift_session.h',a.output/'include/lift_session.h')
files=['buffer_cache/buffer.cpp','renderer_vulkan/vk_instance.cpp','renderer_vulkan/vk_graphics_pipeline.cpp','renderer_vulkan/vk_compute_pipeline.cpp','renderer_vulkan/vk_pipeline_cache.cpp']
rows=[]
for name in files:
 path=a.source/'src/video_core'/name
 if not path.exists() and a.base:path=a.base/'src/video_core'/name
 source=path.read_text();assert 'T149_VULKAN_EMERGENCY' not in source,'already instrumented'
 phase=Path(name).stem;failures=0;phases=0
 pattern=r'(?m)^([ \t]*)ASSERT_MSG\((\w+)\s*==\s*(vk::Result::eSuccess|VK_SUCCESS)\s*,'
 def failure(m):
  global failures
  before=source[:m.start()];calls=re.findall(r'\b((?:vmaCreate|create)[A-Z]\w*)\s*\(',before)
  operation=calls[-1] if calls else 'VulkanResultCheck';failures+=1
  size='buffer_ci_unsafe.size' if name=='buffer_cache/buffer.cpp' else '0'
  bits='alloc_ci.memoryTypeBits' if name=='buffer_cache/buffer.cpp' else '0'
  return (m[1]+'#ifdef __SWITCH__\n'+m[1]+f'if ({m[2]} != {m[3]}) (void)lift_session_failure("{phase}","{operation}",static_cast<int32_t>({m[2]}),{size},-1,{bits});\n'+m[1]+'#endif\n'+m[0])
 # Raw VMA results are recorded immediately, before any optional OOM dump.
 raw=r'(?m)^([ \t]*)((?:const )?VkResult (\w+) = (vmaCreate\w+)\([^;]*;)'
 def vma_result(m):
  global failures,phases
  failures+=1
  size='buffer_ci_unsafe.size' if m[4]=='vmaCreateBuffer' else '0'
  bits='alloc_ci.memoryTypeBits' if m[4]=='vmaCreateBuffer' else '0'
  before=''
  if m[4]=='vmaCreateAllocator':
   phases+=1;before=m[1]+f'#ifdef __SWITCH__\n{m[1]}(void)lift_session_phase("{phase}","{m[4]}");\n{m[1]}#endif\n'
  return before+m[0]+'\n'+m[1]+'#ifdef __SWITCH__\n'+m[1]+f'if ({m[3]} != VK_SUCCESS) (void)lift_session_failure("{phase}","{m[4]}",static_cast<int32_t>({m[3]}),{size},-1,{bits});\n'+m[1]+'#endif'
 source=re.sub(pattern,failure,source)
 source=re.sub(raw,vma_result,source)
 # Record BEFORE potentially fatal driver calls. A subsequent failure record
 # is independent and carries the actual VkResult; a phase never claims failure.
 call=r'(?m)^([ \t]*)(auto \[[^]\n]+\] =\s*[^;]+?\b(create[A-Z]\w*)\([^;]*;)'
 def phase_call(m):
  global phases
  phases+=1
  return m[1]+'#ifdef __SWITCH__\n'+m[1]+f'(void)lift_session_phase("{phase}","{m[3]}");\n'+m[1]+'#endif\n'+m[0]
 source=re.sub(call,phase_call,source)
 source='#ifdef __SWITCH__\n// T149_VULKAN_EMERGENCY\n#include "lift_session.h"\n#endif\n'+source
 out=a.output/'src/video_core'/name;out.parent.mkdir(parents=True,exist_ok=True);out.write_text(source)
 rows.append(dict(file=name,phase_records=phases,failure_records=failures,input_sha256=hashlib.sha256(path.read_bytes()).hexdigest(),output_sha256=hashlib.sha256(out.read_bytes()).hexdigest()))
assert sum(x['failure_records'] for x in rows)>0
(a.output/'manifest.json').write_text(json.dumps(rows,indent=2)+'\n');print(json.dumps(rows,indent=2))
