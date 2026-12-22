// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
extern "C" int lift_t633_enqueue(const char*,size_t) __attribute__((weak));
#include "t8_frame_profile.h"
extern "C" unsigned lift_overlay_resolution_mode(void) __attribute__((weak));
namespace T633 {
// CP-thread owned. Fixed storage; no allocation, GPU calls or I/O in draw hooks.
struct Attachment { unsigned slot{}, pitch{}, height{}, hint_w{}, hint_h{}, guest_w{}, guest_h{}, vk_w{}, vk_h{}, mip{}, layers{}; unsigned long long address{}; bool operator==(const Attachment&) const = default; };
struct View { float x{},y{},w{},h{}; int sx{},sy{}; unsigned sw{},sh{}; double effective_w{},effective_h{}; bool operator==(const View&) const = default; };
struct Sample { uint64_t ns{}, ordinal{}; unsigned mode{},width{},height{},layers{},colors{},views{}; bool depth{}; std::array<Attachment,9> attachments{}; std::array<View,16> viewport{}; };
struct Collector { Sample pending{}; std::array<Sample,4> samples{}; unsigned count{},dropped{},cursor{}; uint64_t random{0x633672}; uint64_t ordinal{},next{}; bool active{}; };
inline thread_local Collector collector;
inline bool Begin() {
 auto& c=collector; ++c.ordinal; c.active=false;
 // Clock reads once every 64 draws after the collection window closes.
 if(c.next && (c.ordinal&63)) return false;
 const auto now=T8::Profile::Now(); if(now<c.next)return false;

 c.pending={};c.pending.ns=now;c.pending.ordinal=c.ordinal;
 c.pending.mode=lift_overlay_resolution_mode?lift_overlay_resolution_mode():0;
 c.active=true;return true;
}
inline void Viewport(unsigned i,float x,float y,float w,float h,int sx,int sy,unsigned sw,unsigned sh) {
 auto& c=collector;if(!c.active || i>=16)return;
 auto& s=c.pending;auto& v=s.viewport[i];v={x,y,w,h,sx,sy,sw,sh};
 const double left=std::max({0.,double(sx),std::min(double(x),double(x+w))});
 const double top=std::max({0.,double(sy),std::min(double(y),double(y+h))});
 v.effective_w=std::max(0.,std::min({double(s.width),double(sx)+sw,std::max(double(x),double(x+w))})-left);
 v.effective_h=std::max(0.,std::min({double(s.height),double(sy)+sh,std::max(double(y),double(y+h))})-top);
 s.views=std::max(s.views,i+1);
}
inline void Commit() {
 auto& c=collector;if(!c.active)return;c.active=false;
 const auto& s=c.pending;
 for(unsigned i=0;i<c.count;++i){const auto& p=c.samples[i];
  if(p.mode==s.mode && p.width==s.width && p.height==s.height && p.layers==s.layers && p.colors==s.colors && p.views==s.views && p.attachments==s.attachments && p.viewport==s.viewport)return;
 }
 if(c.count<c.samples.size())c.samples[c.count++]=s;
 else {
  // Bounded reservoir across the draw stream; seed persists across windows.
  // Includes repeated states as draw-weighted observations, no semantic classification.
  c.random^=c.random<<13;c.random^=c.random>>7;c.random^=c.random<<17;
  const auto slot=c.random/(~uint64_t(0)/(++c.cursor+4)+1);
  if(slot<c.samples.size())c.samples[slot]=s;
  ++c.dropped;
 }
}
// Preformatted bounded batch, handed to sampler with one nonblocking enqueue.
inline thread_local std::array<char,32768> batch;
inline thread_local size_t batch_size;
inline thread_local unsigned truncated;
inline void Line(FILE*, const char* format, ...) {
 va_list args;va_start(args,format);
 int n=std::vsnprintf(batch.data()+batch_size,batch.size()-batch_size,format,args);va_end(args);
 if(n>0 && size_t(n)<batch.size()-batch_size-128)batch_size+=size_t(n);
 else ++truncated;
}
inline void Flush(FILE* out=stdout) {
 auto& c=collector;if(!c.count)return;
 const auto now=T8::Profile::Now(); batch_size=0;truncated=0;
 Line(out,"T633 batch timestamp_ns=%llu samples=%u replaced_states=%u config_status=unverified effective=viewport_scissor_renderarea_intersection_not_fragment_coverage\n",(unsigned long long)now,c.count,c.dropped);
 for(unsigned j=0;j<c.count;++j){const auto& s=c.samples[j];
  Line(out,"T633 sample=%u timestamp_ns=%llu draw=%llu selected_boot=%s render_area=0,0,%u,%u layers=%u colors=%u views=%u\n",j,(unsigned long long)s.ns,(unsigned long long)s.ordinal,s.mode?"fixed720":"Original",s.width,s.height,s.layers,s.colors,s.views);
  for(unsigned i=0;i<9;++i){const auto& a=s.attachments[i];if(!a.vk_w)continue;
   Line(out,"T633 sample=%u attachment=%s slot=%u guest_address=%llx guest_pitch_height=%ux%u guest_hint=%ux%u guest_image=%ux%u vk_allocation=%ux%u view_mip=%u view_extent=%ux%u view_layers=%u\n",j,i==8?"depth":"color",a.slot,a.address,a.pitch,a.height,a.hint_w,a.hint_h,a.guest_w,a.guest_h,a.vk_w,a.vk_h,a.mip,std::max(a.vk_w>>a.mip,1u),std::max(a.vk_h>>a.mip,1u),a.layers);
  }
  for(unsigned i=0;i<s.views;++i){const auto& v=s.viewport[i];Line(out,"T633 sample=%u viewport=%u vk_viewport=%.3f,%.3f,%.3f,%.3f vk_scissor=%d,%d,%u,%u effective_extent=%.3f,%.3f effective_pixels=%.0f\n",j,i,v.x,v.y,v.w,v.h,v.sx,v.sy,v.sw,v.sh,v.effective_w,v.effective_h,v.effective_w*v.effective_h);}
 }
 if(truncated) {int n=std::snprintf(batch.data()+batch_size,batch.size()-batch_size,"T633 truncated_rows=%u\n",truncated);if(n>0)batch_size+=size_t(n);}
 if(out==stdout) {if(lift_t633_enqueue)lift_t633_enqueue(batch.data(),batch_size);}
 else std::fwrite(batch.data(),1,batch_size,out);
 c.count=0;c.dropped=0;c.cursor=0;c.next=now+5000000000ull;
}
}
