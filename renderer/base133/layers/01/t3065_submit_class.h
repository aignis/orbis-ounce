// Narrow proof class: inline debug markers only, with no CE or guest pointers.
#pragma once
#include <span>
#include <cstdint>
namespace T3065 {
inline bool Protected(std::span<const uint32_t> words) {
 for(size_t i=0;i<words.size();) {
  const uint32_t h=words[i];if((h>>30)==2){++i;continue;}
  if((h>>30)!=3 || ((h>>8)&255)!=0x10)return false;
  const size_t count=(h>>16)&0x3fff,n=count+2;
  if(n>words.size()-i)return false;
  // Only marker push/pop, inline payload. Exclude patched flips and all addresses.
  const auto tag=words[i+1];
  if(tag==0x68750001u) {if(!count || count*2>(n-2)*4)return false;}
  else if(tag!=0x68750002u || !count)return false;
  i+=n;
 }
 return !words.empty();
}
}
