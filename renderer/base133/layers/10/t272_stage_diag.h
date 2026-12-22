// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
extern "C" void t272_init();
extern "C" int t272_mark(const char* stage,const char* reason,uintptr_t scheduler,int32_t result,uint64_t tick,uintptr_t caller);
namespace T272 {
inline thread_local bool active=false;
inline thread_local const char* caller_context="unscoped";
struct Active {bool previous=active;Active(){active=true;}~Active(){active=previous;}};
struct Caller {const char* previous=caller_context;Caller(const char* c){caller_context=c;}~Caller(){caller_context=previous;}};
inline void Stage(const char* stage,const char* reason,uintptr_t scheduler,int32_t result,uint64_t tick=0){(void)t272_mark(stage,reason,scheduler,result,tick,0);}
inline void RefreshResult(int32_t result,uint64_t tick,uintptr_t caller){
 if(result!=0 || active)(void)t272_mark("refresh_result",caller_context,0,result,tick,caller);
}
}
