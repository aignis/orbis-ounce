// SPDX-License-Identifier: GPL-2.0-or-later
#include "lift_audio3d.h"
#include "lift_hle_io.h"
#include "lift_audio_cadence.h"
#include "lift_audio_timing.h"
#include "lift_audio3d_upstream.inc"
#include <limits>

namespace Libraries::AudioOut {
static s32 io(const char *name,u64 x=0,u64 y=0,u64 z=0,u64 w=0,u64 v=0,u64 t=0) {
 u64 a[38]{},r=0;a[5]=x;a[4]=y;a[3]=z;a[2]=w;a[10]=v;a[11]=t;
 me1_io_hle(name,a,nullptr,0,&r);return (s32)r;
}
s32 sceAudioOutInit(){return io("sceAudioOutInit");}
s32 sceAudioOutOpen(s32 user,OrbisAudioOutPort type,s32 index,u32 len,u32 freq,OrbisAudioOutParamExtendedInformation fmt){
 return io("sceAudioOutOpen",user,(u32)type,index,len,freq,(u32)fmt.data_format.Value());
}
s32 sceAudioOutOutput(s32 h,void *p){return me1_audio_native_output(h,p);}
s32 sceAudioOutClose(s32 h){return io("sceAudioOutClose",(u32)h);}
}

// All library state transitions are serialized. Device calls never hold io_lock.
// Upstream's per-port recursive mutex remains internal to its queue operations.
static std::mutex audio3d_mutex;
struct AudioTimingScope {
 LiftAudioTiming fallback{},*timing;
 AudioTimingScope(const char *name,unsigned port):timing(lift_audio_timing_hle_begin(&fallback,port,lift_audio_timing_op(name))){}
 ~AudioTimingScope(){lift_audio_timing_hle_end(timing);}
};
extern "C" int me1_audio3d_hle(const char *name,const uint64_t *a,uint8_t *g,uint64_t size,uint64_t *ret) {
 using namespace Libraries::Audio3d;
 AudioTimingScope timing(name,(unsigned)a[5]);
 std::lock_guard guard(audio3d_mutex);
 lift_audio_timing_locked(timing.timing);
 const u64 x=a[5],y=a[4],z=a[3],w=a[2],v=a[10];
 auto match=[&](const char *n){return std::strcmp(name,n)==0;};
 auto valid=[&](u64 off,u64 len){return g && off && off<size && len<=size-off;};
 auto done=[&](s32 r){*ret=(u32)r;return 1;};
 auto bad=[&](){return done(ORBIS_AUDIO3D_ERROR_INVALID_PARAMETER);};
 if(match("sceAudio3dInitialize"))return done(sceAudio3dInitialize((s64)x));
 if(match("sceAudio3dGetDefaultOpenParameters")) {
  if(!valid(x,32))return bad();
  OrbisAudio3dOpenParameters params{};auto r=sceAudio3dGetDefaultOpenParameters(&params);
  std::memcpy(g+x,&params,32);return done(r);
 }
 if(!state)return done(ORBIS_AUDIO3D_ERROR_NOT_READY);
 if(match("sceAudio3dTerminate"))return done(sceAudio3dTerminate());
 if(match("sceAudio3dPortOpen")) {
  if(!valid(y,8)||!valid(z,4))return bad();
  u64 bytes;std::memcpy(&bytes,g+y,8);
  bytes &= ~7ull;
  if(bytes!=16 && bytes!=24 && bytes!=32 && bytes!=40)return bad();
  if(!valid(y,bytes))return bad();
  OrbisAudio3dOpenParameters params{};std::memcpy(&params,g+y,bytes);
  // The existing Switch AudioOut backend supports grains of 256..2048 frames.
  if(params.granularity>2048)return done(ORBIS_AUDIO3D_ERROR_NOT_SUPPORTED);
  u32 port=~0u;s32 r=sceAudio3dPortOpen((s32)x,&params,&port);std::memcpy(g+z,&port,4);if(!r) {
   const auto &effective=state->ports[port].parameters;
   lift_audio_cadence_3d_open(port,effective.granularity,effective.queue_depth,(unsigned)effective.buffer_mode);
  }return done(r);
 }
 if(!state->ports.contains((u32)x))return done(ORBIS_AUDIO3D_ERROR_INVALID_PORT);
 if(match("sceAudio3dPortClose"))return done(sceAudio3dPortClose((u32)x));
 auto observed=[&](unsigned op,auto invoke,unsigned frames=0){
  auto &p=state->ports[(u32)x];unsigned before=p.mixed_queue.size();
  uint64_t begin=lift_audio_cadence_ns();s32 r=invoke();
  lift_audio_cadence_3d_link((u32)x,p.audio_out_handle);
  lift_audio_cadence_3d((u32)x,op,p.parameters.granularity,p.parameters.queue_depth,before,p.mixed_queue.size(),frames,(u32)r,begin,lift_audio_cadence_ns());
  return done(r);
 };
 if(match("sceAudio3dPortAdvance"))return observed(LAC_ADVANCE,[&]{return sceAudio3dPortAdvance((u32)x);});
 if(match("sceAudio3dPortFlush"))return done(sceAudio3dPortFlush((u32)x));
 if(match("sceAudio3dPortPush")) {
  if(y>1)return bad();
  return observed(LAC_PUSH,[&]{return sceAudio3dPortPush((u32)x,(OrbisAudio3dBlocking)y);});
 }
 if(match("sceAudio3dPortGetQueueLevel")) {
  if((y&&!valid(y,4))||(z&&!valid(z,4))||(!y&&!z))return bad();
  u32 level=0,available=0;s32 r=sceAudio3dPortGetQueueLevel((u32)x,&level,&available);
  if(y)std::memcpy(g+y,&level,4);
  if(z)std::memcpy(g+z,&available,4);
  return done(r);
 }
 if(match("sceAudio3dObjectReserve")) {
  if(!valid(y,4))return bad();
  u32 object=~0u;s32 r=sceAudio3dObjectReserve((u32)x,&object);std::memcpy(g+y,&object,4);return done(r);
 }
 if(match("sceAudio3dObjectUnreserve"))return done(sceAudio3dObjectUnreserve((u32)x,(u32)y));
 if(match("sceAudio3dBedWrite")) {
  if(y!=2 && y!=6 && y!=8)return bad();
  if(z>1 || !v || v>2048 || !valid(w,v*y*(z?4:2)))return bad();
  return observed(LAC_BED,[&]{return sceAudio3dBedWrite((u32)x,(u32)y,(OrbisAudio3dFormat)z,g+w,(u32)v);},(u32)v);
 }
 if(match("sceAudio3dObjectSetAttributes")) {
  if(!state->ports[(u32)x].objects.contains((u32)y))return done(ORBIS_AUDIO3D_ERROR_INVALID_OBJECT);
  if(!z || z>64 || !valid(w,z*24))return bad();
  // Copy the ABI structs; nested guest PCM pointers must never reach the mixer.
  std::vector<OrbisAudio3dAttribute> attrs(z);
  std::vector<OrbisAudio3dPcm> pcms(z);
  static_assert(sizeof(OrbisAudio3dAttribute)==24 && sizeof(OrbisAudio3dPcm)==24);
  for(u64 i=0;i<z;i++) {
   u32 id;u64 ptr,len;std::memcpy(&id,g+w+i*24,4);std::memcpy(&ptr,g+w+i*24+8,8);std::memcpy(&len,g+w+i*24+16,8);
   attrs[i].attribute_id=(OrbisAudio3dAttributeId)id;attrs[i].value_size=len;
   if(id==9){attrs[i].value=nullptr;continue;}
   if(id<1 || id>11 || !valid(ptr,len) || !len || len>4096)return bad();
   attrs[i].value=g+ptr;
   if(id==1) {
    if(len<24)return bad();
    u32 fmt,n;u64 pcm;std::memcpy(&fmt,g+ptr,4);std::memcpy(&pcm,g+ptr+8,8);std::memcpy(&n,g+ptr+16,4);
    if(fmt>1 || !n || n>2048 || !valid(pcm,(u64)n*(fmt?4:2)) || (pcm&((fmt?4:2)-1)))return bad();
    pcms[i]={(OrbisAudio3dFormat)fmt,g+pcm,n};attrs[i].value=&pcms[i];
   }
   // Guest ABI: priority is u32, position is float[3], gain/spread are float.
   // Keep validation and the mixer keyed by the same attribute enum.
   switch(attrs[i].attribute_id) {
   case OrbisAudio3dAttributeId::ORBIS_AUDIO3D_ATTRIBUTE_POSITION:
    if(len!=3*sizeof(float))return bad();
    break;
   case OrbisAudio3dAttributeId::ORBIS_AUDIO3D_ATTRIBUTE_GAIN:
   case OrbisAudio3dAttributeId::ORBIS_AUDIO3D_ATTRIBUTE_SPREAD:
   case OrbisAudio3dAttributeId::ORBIS_AUDIO3D_ATTRIBUTE_PRIORITY:
    if(len!=4)return bad();
    break;
   default: break;
   }
  }
  return done(sceAudio3dObjectSetAttributes((u32)x,(u32)y,z,attrs.data()));
 }
 return done(ORBIS_AUDIO3D_ERROR_NOT_SUPPORTED);
}
