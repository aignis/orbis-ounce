#pragma once
#include <cstdint>
#include <limits>
#include <vector>
#include <algorithm>
namespace T351 {
inline void* test_host{};
inline uint64_t test_bias{},test_size{};
struct Limits { uint64_t max_buffer, max_allocation, host_alignment, atom, storage_alignment, max_storage_range, max_uniform_range, uniform_alignment; };
struct Range { uint64_t offset, size; };
inline bool PowerOfTwo(uint64_t n) { return n && !(n & (n-1)); }
inline bool AlignRange(uint64_t offset, uint64_t size, uint64_t allocation_size, uint64_t atom, Range &out) {
 if (!PowerOfTwo(atom) || offset > allocation_size || size > allocation_size-offset || !size) return false;
 uint64_t start=offset & ~(atom-1), end=offset+size;
 if (end != allocation_size) {
  if(end>std::numeric_limits<uint64_t>::max()-(atom-1))return false;
  end=(end+atom-1)&~(atom-1);
  if(end>allocation_size)end=allocation_size;
 }
 out={start,end-start};return true;
}
inline bool SingleBufferSupported(uint64_t arena, uintptr_t ptr, const Limits& l) {
 return arena && PowerOfTwo(l.host_alignment) && PowerOfTwo(l.atom) && PowerOfTwo(l.storage_alignment) && PowerOfTwo(l.uniform_alignment)
    && !(ptr & (l.host_alignment-1)) && arena % l.host_alignment == 0
    && arena<=l.max_buffer && l.max_storage_range && l.max_uniform_range;
}
inline bool NeedsStaging(uint64_t offset,uint64_t alignment) { return !PowerOfTwo(alignment) || (offset & (alignment-1)); }
inline void MergeRanges(std::vector<Range>& ranges) {
 std::sort(ranges.begin(),ranges.end(),[](const Range& a,const Range& b){return a.offset<b.offset;});
 size_t out=0; for(auto r:ranges) { if(out && r.offset<=ranges[out-1].offset+ranges[out-1].size) { auto& prev=ranges[out-1]; prev.size=std::max(prev.offset+prev.size,r.offset+r.size)-prev.offset; } else ranges[out++]=r; } ranges.resize(out);
}
inline bool Slice(uint64_t base, uint64_t size, uint64_t arena, uint64_t bda, uint64_t &offset, uint64_t &address) {
 if(base>arena || size>arena-base || !size || bda>std::numeric_limits<uint64_t>::max()-base)return false;
 offset=base;address=bda+base;return true;
}
}
