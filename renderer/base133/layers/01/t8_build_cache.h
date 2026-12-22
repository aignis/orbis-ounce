// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <cstdint>
#ifndef T8_SHADER_CACHE_KEY
#define T8_SHADER_CACHE_KEY "shared-v1"
#endif
extern "C" const char* lift_session_build(void) __attribute__((weak));
namespace T8::Cache {
inline std::string BuildComponent(const char* build) {
 // Hex encoding preserves the complete build ID without path traversal or truncation collisions.
 std::string out="phase0-v1-";
 if(!build || !*build) return out+"no-build-disabled";
 constexpr char hex[]="0123456789abcdef";
 for(const unsigned char* c=(const unsigned char*)build;*c;++c){out+=hex[*c>>4];out+=hex[*c&15];}
 return out;
}
inline bool HasBuild() {return true;}
inline std::string BuildComponent(){return T8_SHADER_CACHE_KEY;}
}
