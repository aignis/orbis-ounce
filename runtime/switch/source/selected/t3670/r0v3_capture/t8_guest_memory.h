// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef __SWITCH__
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <vector>
namespace T8 {
struct Range {std::uint64_t begin,end;};
inline unsigned char* guest_base{};
inline std::uint64_t guest_size{};
inline std::vector<Range> captured;
inline std::vector<Range> mapped;
inline bool Mapped(std::uint64_t a,std::uint64_t n){
 if(a>guest_size || n>guest_size-a)return false;
 for(auto r:mapped)if(r.begin<=a && a+n<=r.end)return true;
 return false;
}
inline void Note(const char* text){std::fprintf(stderr,"T8_BRIDGE %s\n",text);}
inline bool Captured(std::uint64_t a,std::uint64_t n){
 if(a>guest_size || n>guest_size-a)return false;
 for(auto r:captured)if(r.begin<=a && a+n<=r.end)return true;
 return false;
}
inline unsigned char* GuestToHost(std::uint64_t a,std::uint64_t n=1){
 if(!guest_base || a>guest_size || n>guest_size-a)throw std::runtime_error("guest address outside allocated arena");
 return guest_base+a;
}
inline std::uint64_t GuestOffset(const void* pointer){
 const auto p=reinterpret_cast<std::uintptr_t>(pointer),b=reinterpret_cast<std::uintptr_t>(guest_base);
 if(guest_base && p>=b && p-b<guest_size)return p-b;
 if(p<guest_size)return p;
 throw std::runtime_error("backing write is neither guest offset nor arena pointer");
}
template<class T>inline T GuestCast(std::uint64_t a){
 if constexpr(std::is_pointer_v<T>)return a?reinterpret_cast<T>(GuestToHost(a)):nullptr;
 else return static_cast<T>(a);
}
}
#endif
