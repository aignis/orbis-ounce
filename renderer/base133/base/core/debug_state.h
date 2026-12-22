// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef __SWITCH__
#include <atomic>
#include "t8_guest_memory.h"
struct T8DebugState {
 std::atomic<unsigned> draws{},dispatches{},flips{};
 void IncDrawCall(){++draws;}void IncDispatch(){++dispatches;}void IncFlipFrameNum(){++flips;}
 bool DumpingCurrentReg()const{return false;}
 template<class... T>void PushRegsDump(T&&...){static bool once=(T8::Note("register dump hook inactive"),true);(void)once;}
 template<class... T>void PushRegsDumpCompute(T&&...){static bool once=(T8::Note("compute register dump hook inactive"),true);(void)once;}
 template<class... T>void CollectShader(T&&...){static bool once=(T8::Note("shader collection inactive"),true);(void)once;}
};
inline T8DebugState DebugState;
#else
#include_next "core/debug_state.h"
#endif
