// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
namespace T488 {
struct PresentSlots {
 std::array<uint64_t,2> ticks{};
 uint64_t sequence{};
 size_t Slot() const { return sequence & 1; }
 template<class Wait> void Acquire(Wait wait) { auto& tick=ticks[Slot()]; if(tick) wait(tick); tick=0; }
 void Submitted(uint64_t tick) { ticks[Slot()]=tick; }
 void Drained() { ticks.fill(0); }
 void Presented() { ++sequence; }
};
inline bool RequiresFinish(unsigned images, bool eop_finish) { return images<2 || eop_finish; }
}
