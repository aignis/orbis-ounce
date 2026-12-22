// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <deque>
#include <unordered_map>
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t;
using s16=int16_t; using s32=int32_t; using s64=int64_t;
#define PS4_SYSV_ABI
constexpr int ORBIS_OK=0;
constexpr int ORBIS_AUDIO_OUT_ERROR_ALREADY_INIT=(int)0x8026000e;
namespace Libraries::UserService {using OrbisUserServiceUserId=s32;}
namespace Libraries::AudioOut {
enum class OrbisAudioOutParamFormat:u32 {S16Mono,S16Stereo,S16_8CH,FloatMono,FloatStereo,Float_8CH,S16_8CH_Std,Float_8CH_Std};
enum class OrbisAudioOutPort:u32 {Audio3d=127};
struct OrbisAudioOutParamExtendedInformation {
 struct {OrbisAudioOutParamFormat v{}; void Assign(OrbisAudioOutParamFormat x){v=x;} OrbisAudioOutParamFormat Value()const{return v;}} data_format;
};
struct OrbisAudioOutOutputParam {s32 handle; u32 pad; void *ptr;};
s32 sceAudioOutInit();
s32 sceAudioOutOpen(s32,OrbisAudioOutPort,s32,u32,u32,OrbisAudioOutParamExtendedInformation);
s32 sceAudioOutOutput(s32,void*);
s32 sceAudioOutClose(s32);
}
