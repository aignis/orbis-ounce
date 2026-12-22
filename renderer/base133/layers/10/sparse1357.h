#pragma once
#include <mutex>
#include <cstdio>
#include <cstdint>
#include <cstring>
namespace Guard1357 {
inline constexpr uint64_t bytes=0xf8000000ull;
inline bool requested{},cfg_valid=true,supported{},feature_enabled{},created{},va_valid{},import_seen{},import_above{},coverage{};
inline bool frozen{};inline std::once_flag freeze_once;inline uint64_t handle{},device{},va{},sparse_space{},max_buffer{};inline int rc=-2147483647;
inline bool Parse(FILE* f,bool& valid){
 if(!f){valid=true;return false;}
 int c=fgetc(f);bool on=c=='1';valid=c=='0'||c=='1';
 while((c=fgetc(f))!=EOF)if(c!=' '&&c!='\r'&&c!='\n'&&c!='\t')valid=false;
 return valid&&on;
}
inline bool CoversWindow(uint64_t address){return address && address<=0xfe000000ull && address<=UINT64_MAX-bytes && address+bytes>=0x100000000ull;}
inline void Import(uint64_t address){import_seen=true;import_above=address>=0x100000000ull;coverage=requested&&cfg_valid&&supported&&feature_enabled&&created&&va_valid&&CoversWindow(va)&&import_above;}
}
