#!/usr/bin/env python3
"""Instrument exact GetScratchBuffer call AFTER overlays. Compile emitted unit
and rebuild lift_session.o; existing renderer units and sources are untouched.
--source is tile_manager.cpp used by the16 archive; --output must be new.
"""
from pathlib import Path
import argparse,hashlib,json,re,shutil
p=argparse.ArgumentParser();p.add_argument('--source',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
source=a.source.read_text();assert 'T175_SCRATCH_FAILURE' not in source,'already instrumented'
method=re.search(r'TileManager::ScratchBuffer TileManager::GetScratchBuffer\(u32 size\) \{.*?\n\}',source,re.S)
assert method,'GetScratchBuffer shape changed'
body=method[0]
pattern=r'(    const auto result = vmaCreateBuffer\(instance.GetAllocator\(\), &buffer_ci_unsafe, &alloc_info,\s*&buffer, &allocation, nullptr\);)(\s*ASSERT\(result == VK_SUCCESS\);)'
record=r"""
#ifdef __SWITCH__
    if (result != VK_SUCCESS) {
        const LiftBufferAllocationFailure failure{
            .result = static_cast<int32_t>(result),
            .size = buffer_ci_unsafe.size,
            .buffer_usage = buffer_ci_unsafe.usage,
            .buffer_flags = buffer_ci_unsafe.flags,
            .memory_usage = static_cast<uint32_t>(alloc_info.usage),
            .allocation_flags = alloc_info.flags,
            .required_flags = alloc_info.requiredFlags,
            .preferred_flags = alloc_info.preferredFlags,
            .requested_memory_type_bits = alloc_info.memoryTypeBits,
            .pool_present = alloc_info.pool != nullptr,
        };
        (void)lift_session_buffer_failure("tile_scratch", &failure);
    }
#endif
"""
changed,n=re.subn(pattern,lambda m:m[1]+record+m[2],body);assert n==1,'VMA call/assert shape changed'
source=source[:method.start()]+changed+source[method.end():]
source='#ifdef __SWITCH__\n// T175_SCRATCH_FAILURE\n#include "lift_session.h"\n#endif\n'+source
# Validate all input before creating the destination.
a.output.mkdir(parents=True,exist_ok=False)
dst=a.output/'src/video_core/texture_cache/tile_manager.cpp';dst.parent.mkdir(parents=True);dst.write_text(source)
inc=a.output/'include';inc.mkdir();shutil.copyfile(Path(__file__).resolve().parents[1]/'runtime/switch/source/lift_session.h',inc/'lift_session.h')
manifest=dict(source=str(a.source),input_sha256=hashlib.sha256(a.source.read_bytes()).hexdigest(),output=str(dst),output_sha256=hashlib.sha256(dst.read_bytes()).hexdigest(),failure_records=1,phase='tile_scratch',operation='vmaCreateBuffer',rebuild=['lift_session.o','tile_manager.cpp.o'],scope='No VMA queries or optional OOM logger on failure; request fields only; selected memory type unavailable.')
(a.output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n');print(json.dumps(manifest,indent=2))
