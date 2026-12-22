// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Native f952 package contract for GUI/exporters:
// native.tsv: ME1_F952_NATIVE_V1, exact T8_CACHE_ID, then filename/bytes/XXH3-128.
// Copy native profile.bin + .meta/.spv/.key unchanged from one generation.
// T8::Cache::Read checks native identity and (where present) build_hash.
// Open requires byte-identical Profile; native serialization checks versions,
// WarmUp/LoadPipelineStage populate program_cache, GetProgram checks exact
// StageSpecialization (runtime/resources/bindings). Misses translate normally.
// vkpc.bin is excluded: Vulkan driver caches are not portable shader packages.
// PC-profile packages are PC evidence only; never relabel for Switch.
#include "t8_cache_io.h"
#include <fstream>
#include <sstream>
#include <set>
namespace T235 {
inline std::filesystem::path package;
inline std::set<std::string> files;
inline void Open(const void* profile,size_t size) {
 package.clear();files.clear();
#ifdef ME1_DISABLE_SHADER_IMPORT
 (void)profile;(void)size;
 std::fprintf(stderr,"T235_PACKAGE disabled=compile_option\n");
 return;
#else
#if defined(__SWITCH__) && !defined(T235_PACKAGE_HOST_TEST)
 const char* root="sdmc:/switch/me1-shader-package";
#else
 const char* root=std::getenv("ME1_T8_SHADER_PACKAGE");
#endif
 if(!root || !*root)return;
 const std::filesystem::path dir(root);std::ifstream index(dir/"native.tsv");
 if(!index){std::fprintf(stderr,"T235_PACKAGE absent\n");return;}
 auto reject=[](const char* reason){files.clear();std::fprintf(stderr,"T235_PACKAGE rejected=%s fallback=translate\n",reason);};
 std::string magic,identity;std::getline(index,magic);std::getline(index,identity);
 if(magic!="ME1_F952_NATIVE_V1" || identity!=T8_CACHE_ID){reject("compiler-serializer-abi");return;}
 std::string line;size_t total=0;
 while(std::getline(index,line)) {
  std::istringstream row(line);std::string name,hash,extra;size_t bytes{};
  if(!(row>>name>>bytes>>hash) || (row>>extra) || name.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz_.")!=std::string::npos ||
     (name!="profile.bin" && !name.ends_with(".meta") && !name.ends_with(".spv") && !name.ends_with(".key")) || name=="." || name==".." || name.size()>96 || !files.insert(name).second || ++total>10000){reject("index");return;}
  std::error_code ec;auto n=std::filesystem::file_size(dir/name,ec);
  if(ec || !n || n>T8::Cache::MaxBlob || n!=bytes){reject("size");return;}
  std::vector<unsigned char> data(n);std::ifstream f(dir/name,std::ios::binary);
  if(!f.read(reinterpret_cast<char*>(data.data()),n)){reject("read");return;}
  const auto h=XXH3_128bits(data.data(),data.size());char actual[33];
  std::snprintf(actual,sizeof(actual),"%016llx%016llx",(unsigned long long)h.high64,(unsigned long long)h.low64);
  if(hash!=actual){reject("checksum");return;}
  std::vector<unsigned char> payload;
  if(!T8::Cache::Read(dir/name,payload)){reject("blob-identity");return;}
  if(name.ends_with(".meta") || name.ends_with(".key")) {
   uint32_t version{};if(payload.size()<8){reject("version-size");return;}
   std::memcpy(&version,payload.data(),4);if(version!=478u){reject("serialization-version");return;}
  }
  if(name.ends_with(".meta")) {
   uint32_t binary_version{};std::memcpy(&binary_version,payload.data()+4,4);if(binary_version!=478u){reject("binary-version");return;}
   uint64_t key{};if(payload.size()<16){reject("metadata-size");return;}
   std::memcpy(&key,payload.data()+8,sizeof key);char expected[32];
   std::snprintf(expected,sizeof expected,"0x%016llx.meta",(unsigned long long)key);
   if(name!=expected){reject("metadata-key");return;}
  }
  if(name.ends_with(".spv")) {
   uint32_t magic{};if(payload.size()<20 || payload.size()%4){reject("spirv-size");return;}
   std::memcpy(&magic,payload.data(),4);if(magic!=0x07230203){reject("spirv-magic");return;}
  }
 }
 std::vector<unsigned char> stored;
 if(!files.contains("profile.bin") || !T8::Cache::Read(dir/"profile.bin",stored) || stored.size()!=size || std::memcmp(stored.data(),profile,size)){
  reject("profile-capabilities");return;
 }
 package=dir;std::fprintf(stderr,"T235_PACKAGE accepted files=%zu path=%s\n",files.size(),root);
#endif
}
inline std::filesystem::path Select(const std::filesystem::path& writable) {
 const auto name=writable.filename().string();
 if(!package.empty() && files.contains(name)) {
  std::fprintf(stderr,"T235_PACKAGE hit=%s\n",name.c_str());return package/name;
 }
 return writable;
}
} // namespace T235
