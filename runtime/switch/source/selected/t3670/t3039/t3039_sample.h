// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
struct R0CpuSample {
 uint64_t scope{},generation{},ticket{},ticks{},start{},frequency{};
 uint32_t key{},frame{},handle{},flags{};
};
extern "C" {
void r0s_begin_capture(const char*,unsigned) noexcept;
void r0s_end_capture() noexcept;
void r0s_frame() noexcept;
void r0s_start(R0CpuSample*,unsigned,unsigned,uint64_t) noexcept;
void r0s_pause(R0CpuSample*) noexcept;
void r0s_resume(R0CpuSample*) noexcept;
void r0s_stop(R0CpuSample*) noexcept;
void r0s_configure(unsigned,uint64_t) noexcept;
}
