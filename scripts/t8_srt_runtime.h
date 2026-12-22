// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "common/assert.h"
#include "shader_recompiler/ir/passes/srt.h"
#ifdef __SWITCH__
#include "t8_guest_memory.h"
#else
#include "core/memory.h"
#endif
namespace Shader {
template<class T> inline T SrtSafeRead(u64 addr) {
    T value{};
    if (!addr) return value;
#ifdef __SWITCH__
    if (T8::Mapped(addr,sizeof(T))) memcpy(&value,T8::GuestToHost(addr,sizeof(T)),sizeof(T));
#else
    if (Core::Memory::Instance()->IsValidMapping(addr,sizeof(T))) memcpy(&value,reinterpret_cast<void*>(addr),sizeof(T));
#endif
    return value;
}
inline std::atomic<u64> srt_calls{}, srt_mismatches{}, srt_max_depth{};
inline void RunSrtProgram(const std::vector<u32>& program,const u32* ud,u32* dst,u32 size) {
    std::array<u64,64> stack{}; u32 sp=0; u64 cur=0; size_t pc=0;
    auto next=[&](){ASSERT(pc<program.size());return program[pc++];};
    while(pc<program.size()) {
        switch(SrtOp(next())) {
        case SrtOp::End: ASSERT(sp==0);return;
        case SrtOp::PushPtrUd: {
            auto reg=next();ASSERT(reg+1<16 && sp<64);stack[sp++]=cur;
            memcpy(&cur,ud+reg,8);cur &= 0xFFFFFFFFFFFFULL;break;
        }
        case SrtOp::PushPtrImm: {
            auto off=next();ASSERT(sp<64);stack[sp++]=cur;
            cur=SrtSafeRead<u64>(cur+u64(off)*4)&0xFFFFFFFFFFFFULL;break;
        }
        case SrtOp::CopyImm: {
            auto src=next(), out=next();ASSERT(out<size);
            dst[out]=SrtSafeRead<u32>(cur+u64(src)*4);break;
        }
        case SrtOp::PopPtr: ASSERT(sp>0);cur=stack[--sp];break;
        default: UNREACHABLE();
        }
        auto depth=srt_max_depth.load();while(depth<sp && !srt_max_depth.compare_exchange_weak(depth,sp)){}
    }
    UNREACHABLE();
}
inline void RefreshSrt(const PersistentSrtInfo& info,const u32* ud,u32* dst) {
    if(info.program.empty()) { if(info.walker_func)info.walker_func(ud,dst);return; }
    RunSrtProgram(info.program,ud,dst,info.flattened_bufsize_dw);
    ++srt_calls;
#ifndef __SWITCH__
    if(info.walker_func && !std::getenv("T8_SRT_PORTABLE_ONLY")) {
        std::vector<u32> native(dst,dst+info.flattened_bufsize_dw);
        info.walker_func(ud,native.data());
        if(memcmp(dst,native.data(),native.size()*4)) {++srt_mismatches; std::fprintf(stderr,"SRT_PARITY_MISMATCH\n");std::abort();}
        // Default diagnostic output consumes the byte-checked native walker result.
        std::memcpy(dst,native.data(),native.size()*sizeof(u32));
    }
    std::fprintf(stderr,"SRT_PARITY calls=%llu differences=%llu depth=%llu\n",(unsigned long long)srt_calls.load(),(unsigned long long)srt_mismatches.load(),(unsigned long long)srt_max_depth.load());
#endif
}
}
