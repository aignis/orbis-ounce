// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stddef.h>
// V3 is independent of T2559/V2: the old reader's full-coverage gate is unchanged.
extern "C" {
enum R0V3Kind { RV_SEND=1,RV_OWN,RV_BIND,RV_ENTER,RV_LEAVE,RV_STREAM,RV_PACKET,RV_EDGE,RV_CPU_WRITE,RV_GPU_RECORD,RV_CP_DONE,RV_FRAME,RV_ERROR,RV_END,RV_EXTERNAL_ROOT };
struct R0V3Event { uint32_t kind,route;uint64_t source,task,stream,ticket,address,va,count,aux; };
int lift_r0v3_enabled() __attribute__((weak));
void lift_r0v3_event(const R0V3Event*,const void*,size_t) noexcept __attribute__((weak));
void lift_r0v3_fail(uint32_t) noexcept __attribute__((weak));
void lift_r0v3_arm() __attribute__((weak));
void lift_r0v3_stop() __attribute__((weak));
void lift_r0v3_request_capture() __attribute__((weak));
void lift_r0v3_poll_capture() __attribute__((weak));
}
namespace T2736 {
inline bool On(){return lift_r0v3_enabled&&lift_r0v3_event&&lift_r0v3_enabled();}
inline thread_local const void* current_task{};
inline uint64_t Id(const void* p){return reinterpret_cast<uintptr_t>(p);}
inline void Fail(unsigned why) noexcept {if(lift_r0v3_fail&&On())lift_r0v3_fail(why);}
inline void Emit(unsigned k,const void* source=nullptr,const void* task=nullptr,const void* stream=nullptr,uint64_t ticket=0,const void* p=nullptr,uint64_t count=0,uint64_t va=0,unsigned route=0,uint64_t aux=0,const void* bytes=nullptr,size_t n=0) noexcept {
 if(!On())return; R0V3Event e{k,route,Id(source),Id(task?task:current_task),Id(stream),ticket,Id(p),va,count,aux};lift_r0v3_event(&e,bytes,n);
}
inline void Enter(const void* source,const void* task,unsigned queue=0){if(!On())return;current_task=task;Emit(RV_ENTER,source,task,nullptr,0,nullptr,0,0,queue);}
inline void Leave(const void* source,const void* task){if(!On())return;Emit(RV_LEAVE,source,task);current_task=nullptr;}
inline void Packet(const void* source,const void* stream,const uint32_t* p,size_t remaining,unsigned route){
 if(!On()||!remaining)return;const auto first=*p;const unsigned type=first>>30;
 const size_t wanted=type==2?1:type==3?((first>>16)&0x3fff)+2:1;
 const size_t n=wanted<remaining?wanted:remaining;
 Emit(RV_PACKET,source,nullptr,stream,0,p,n,0,route,first,p,n*4);
 // Observes invalid header before existing CP validation/abort; never changes CP bytes.
 if((type!=2&&type!=3)||(route==1&&type!=3))Fail(6);else if(wanted>remaining&&route!=2)Fail(7);
}
// By-value arguments are the exact scalar arguments passed to the existing API.
// Buffer contents remain live; no substitution/snapshot is used by the game.
template<class F,class... Args>
inline void GpuCall(const void* source,const void* stream,unsigned route,unsigned op,F&& function,Args... args) {
 function(args...);
 if(On()){const uint64_t values[]={static_cast<uint64_t>(args)...};
  Emit(RV_GPU_RECORD,source,nullptr,stream,0,nullptr,sizeof...(args),0,route,op,values,sizeof values);}
}
inline void Arm(){if(lift_r0v3_arm)lift_r0v3_arm();}
inline void Stop(){if(lift_r0v3_stop)lift_r0v3_stop();}
}
