// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
extern "C" {
void lift_r0v3_admit(uint64_t,unsigned) noexcept;
int lift_r0v3_ticket_capture() noexcept;
int lift_r0v3_ticket_allowed(uint64_t) noexcept;
int r0p_closed_ok() noexcept;
int r0s_closed_ok() noexcept;
void r0seg_abort() noexcept;
int r0seg_ticket_ok(uint64_t) noexcept;
int r0seg_closed_ok() noexcept;
}
