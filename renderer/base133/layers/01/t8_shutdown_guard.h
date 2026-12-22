// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include <exception>
#include "lift_vc_profile.h"
namespace T8 {
// No allocation in error capture; NEVER let apply failure skip the independent drain.
template<class Apply,class Drain> LiftVcShutdownStatus PrepareShutdown(Apply&& apply,Drain&& drain){
 LiftVcShutdownStatus s{};s.apply_attempted=1;
 try{apply();}catch(const std::exception& e){s.apply_failed=1;std::snprintf(s.apply_error,sizeof(s.apply_error),"%s",e.what());}
 catch(...){s.apply_failed=1;std::snprintf(s.apply_error,sizeof(s.apply_error),"unknown exception");}
 s.drain_attempted=1;
 try{drain();s.drain_completed=1;}catch(const std::exception& e){s.drain_failed=1;std::snprintf(s.drain_error,sizeof(s.drain_error),"%s",e.what());}
 catch(...){s.drain_failed=1;std::snprintf(s.drain_error,sizeof(s.drain_error),"unknown exception");}
 return s;
}
}
