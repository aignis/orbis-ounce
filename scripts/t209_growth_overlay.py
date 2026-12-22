#!/usr/bin/env python3
# Apply ONLY to exact19/T196: no T198 drain, no active eviction.
# Rebuild buffer_cache.cpp and buffer.cpp (included session diagnostics).
import argparse,hashlib,json
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--source',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
def once(s,old,new):
 assert s.count(old)==1,(old,s.count(old));return s.replace(old,new,1)
rel='buffer_cache/buffer_cache.cpp';s=(a.source/'src/video_core'/rel).read_text();assert 'T198::' not in s and 'T209::' not in s
s=once(s,'#include "t196_buffer_diag.h"','#include "t196_buffer_diag.h"\n#include "t209_growth.h"')
s=once(s,'    const auto original_addr = device_addr;', '    T209::PolicyScope growth_policy(instance.GetAllocator(), critical_gc_memory, wanted_size);\n    const auto original_addr = device_addr;')
head,tail=s.split('#else',1)
needle='    static constexpr int STREAM_LEAP_THRESHOLD = 16;'
head=once(head,needle,needle+'\n    const auto request_begin = device_addr;\n    const auto request_end = device_addr + wanted_size;')
head=once(head,'            if (expands_right) {','            if (T209::policy.allow && expands_right) {')
head=once(head,'            if (expands_left) {','            if (T209::policy.allow && expands_left) {')
needle='    return OverlapResult{\n        .ids = std::move(overlap_ids),'
head=once(head,needle,'''    T209::required = T209::RequiredUnion(request_begin, request_end, overlap_ids,
        [&](BufferId id) { const auto& old = slot_buffers[id];
            return std::pair<u64,u64>{old.CpuAddr(),old.SizeBytes()}; });
'''+needle)
head=once(head,'    if (begin == 0) {','    if (begin == 0) {\n        T209::required = {begin,end};')
s=head+'#else'+tail
result={rel:s,'buffer_cache/buffer.cpp':(a.source/'src/video_core/buffer_cache/buffer.cpp').read_text()}
a.output.mkdir(parents=True,exist_ok=False)
for rel,s in result.items():
 dst=a.output/'src/video_core'/rel;dst.parent.mkdir(parents=True,exist_ok=True);dst.write_text(s)
print(json.dumps({rel:hashlib.sha256(s.encode()).hexdigest() for rel,s in result.items()},indent=2))
