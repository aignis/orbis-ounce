// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
#include <span>
#include <vector>
#include <deque>
#include <map>
#include <mutex>
#include <memory>
#include <stdexcept>

namespace T2538 {
// Resolve only command edges owned by a captured submit, never arbitrary guest data.
struct Registry {
 std::mutex mutex;
 std::map<const uint32_t*, std::span<const uint32_t>> edges;
};
inline Registry registry;
// Shared with unowned GFX/ASC submissions; no Liverpool/Task layout changes.
inline std::atomic<bool> producer_seen{};
inline std::span<const uint32_t> Resolve(const uint32_t* packet, std::span<const uint32_t> live) {
 std::lock_guard lock(registry.mutex);
 auto it=registry.edges.find(packet);
 return it==registry.edges.end()?live:it->second;
}
struct Commands {
 std::shared_ptr<void> root_owner;
 std::deque<std::vector<uint32_t>> copies;
 std::map<const uint32_t*,std::span<const uint32_t>> edges;
 size_t bytes{};
 bool has_indirect=false,live=false,installed=false;
 ~Commands(){
  if(installed){std::lock_guard lock(registry.mutex);for(auto& [key,value]:edges)registry.edges.erase(key);}
 }
 // An allowlist deliberately excludes writes, draws/dispatches, waits and unknown
 // packets. Their effects/producer provenance cannot be inferred from PM4 bytes.
 static bool Pure(uint32_t op){
  switch(op){case 0x10:case 0x33:case 0x3f: // NOP, IB_CONST, IB
   case 0x68:case 0x69:case 0x76:case 0x79: return true; // SET_*_REG
   default:return false;}
 }
 void Audit(std::span<const uint32_t> words){
  for(size_t i=0;i<words.size();){
   uint32_t h=words[i];if((h>>30)==2){++i;continue;}
   if((h>>30)!=3)throw std::invalid_argument("invalid PM4 packet type");
   size_t n=((h>>16)&0x3fff)+2;
   if(n>words.size()-i)throw std::invalid_argument("truncated PM4 packet");
   uint32_t op=(h>>8)&255;
   if(!Pure(op))live=true;
   if(op==0x33 || op==0x3f){has_indirect=true;if(n!=4)live=true;}
   i+=n;
  }
 }
 template<class Read> void Scan(std::span<const uint32_t> words,Read read,unsigned depth=0){
  if(depth>32)throw std::invalid_argument("PM4 indirect depth exceeds 32");
  for(size_t i=0;i<words.size();){
   uint32_t header=words[i],type=header>>30;
   if(type==2){++i;continue;}
   if(type!=3)throw std::invalid_argument("invalid PM4 packet type"); // unsupported syntax stays on existing CP path
   size_t n=((header>>16)&0x3fff)+2;
   if(n>words.size()-i)throw std::invalid_argument("truncated PM4 packet");
   uint32_t op=(header>>8)&255;
   if(!Pure(op))live=true;
   if(op==0x33 || op==0x3f){
    has_indirect=true;
    if(n!=4) {live=true; i+=n;continue;} // conditional IB variant is not a plain IB
    uint64_t address=uint64_t(words[i+1])|(uint64_t(words[i+2]&0xffff)<<32);
    size_t count=words[i+3]&0xfffff;
    if(!count || (address&3))throw std::invalid_argument("invalid PM4 indirect span");
    if(count>(16u*1024u*1024u-bytes)/4)throw std::invalid_argument("PM4 indirect budget exceeds 16 MiB");
    // Stop reading an indirect once a potential producer was encountered. It may
    // not exist yet; CP must resolve it live after the original dependency.
    if(!live){
     auto source=read(address,count);
     bytes+=count*4;
     copies.emplace_back(source.begin(),source.end());
     auto& copy=copies.back();
     edges.emplace(words.data()+i,std::span<const uint32_t>(copy));
     Scan(copy,read,depth+1);
    }
   }
   i+=n;
  }
 }
 void Install(){
  // If any producer is possible, discard every speculative edge. In particular
  // no earlier copied stream may hide commands generated later in the batch.
  if(live){edges.clear();copies.clear();return;}
  std::lock_guard lock(registry.mutex);
  try {for(auto& [key,value]:edges)registry.edges.emplace(key,value);installed=true;}
  catch(...){for(auto& [key,value]:edges)registry.edges.erase(key);throw;}
 }
};
inline void ObserveExternal(std::span<const uint32_t> d,std::span<const uint32_t> c={}) noexcept {
 try {
  Commands audit;audit.Audit(d);audit.Audit(c);
  // Unowned indirect command graphs have no immutable version to audit here.
  if(audit.live || audit.has_indirect)producer_seen.store(true,std::memory_order_release);
 }catch(...){producer_seen.store(true,std::memory_order_release);}
}
} // namespace T2538
