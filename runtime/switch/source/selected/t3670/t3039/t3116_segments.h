// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
extern "C" {
void r0seg_begin(const char*,unsigned) noexcept;
void r0seg_end() noexcept;
void r0seg_switch(uint64_t,uint64_t,unsigned) noexcept;
void r0seg_frame() noexcept;
}
