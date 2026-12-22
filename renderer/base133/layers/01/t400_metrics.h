#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <algorithm>
namespace T400 {
inline std::atomic<uint64_t> staging{}, finishes{}, external{}, fast{}, scan_initial{}, scan_changed{};
inline std::atomic<uint64_t> finish_tracker{}, finish_ranges{}, finish_both{}, imported_hit{}, imported_bytes{}, stream_hit{}, stream_bytes{}, staging_hit{}, staging_bytes{};
inline void RecordImageFinish(bool tracker,bool ranges) {
 if (tracker && ranges) ++finish_both; else if (tracker) ++finish_tracker; else if (ranges) ++finish_ranges;
}
inline std::mutex uploads_mutex;
inline std::unordered_map<uint64_t,uint64_t> uploads;
inline void Upload(uint64_t addr) { std::lock_guard lock(uploads_mutex); ++uploads[addr]; }
inline std::vector<std::pair<uint64_t,uint64_t>> Top() {
 std::lock_guard lock(uploads_mutex); std::vector<std::pair<uint64_t,uint64_t>> v(uploads.begin(),uploads.end());
 std::sort(v.begin(),v.end(),[](auto a,auto b){return a.second>b.second || (a.second==b.second && a.first<b.first);});
 if(v.size()>10)v.resize(10); return v;
}
}
