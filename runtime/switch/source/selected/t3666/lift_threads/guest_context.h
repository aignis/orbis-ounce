// SPDX-License-Identifier: GPL-2.0-or-later
// Prefix reused from PS4Recomp 90b3df8 pkg/runtime/core/recomp_context.h.
// OS memory/threading members are excluded; this prefix is host-owned, never FS data.
#pragma once
#include "guest_context_abi.h"
#include <stdint.h>
#include <stddef.h>
// 128-bit vector union for XMM registers
typedef union {
  uint8_t u8[16];
  uint16_t u16[8];
  uint32_t u32[4];
  uint64_t u64[2];
  int8_t s8[16];
  int16_t s16[8];
  int32_t s32[4];
  int64_t s64[2];
  __uint128_t u128;
  float f32[4];
  double f64[2];
} xmm_reg_t;

// Guest CPU context
typedef struct LiftGuestContext {
  uint64_t rax;
  uint64_t rcx;
  uint64_t rdx;
  uint64_t rbx;
  uint64_t rsp;
  uint64_t rbp;
  uint64_t rsi;
  uint64_t rdi;
  uint64_t r8;
  uint64_t r9;
  uint64_t r10;
  uint64_t r11;
  uint64_t r12;
  uint64_t r13;
  uint64_t r14;
  uint64_t r15;
  uint64_t rip;
  uint64_t fs_base;
  uint64_t gs_base;

  // CPU Flags
  uint8_t cf;
  uint8_t zf;
  uint8_t sf;
  uint8_t of;
  uint8_t pf;
  uint8_t af;
  uint8_t df;

  // SIMD Registers
  xmm_reg_t xmm[16];
  xmm_reg_t ymmh[16];

  // x87 FPU state
  double fpu_stack[8];
  int fpu_top;
  uint16_t fpu_cw;
  uint16_t fpu_sw;
  uint32_t mxcsr;
  uint64_t mmx[8];

  /* ARM backend boundary representation, C = !CF. */
  uint64_t arm_nzcv;
} LiftGuestContext;

_Static_assert(offsetof(LiftGuestContext, cf)==0x98, "GuestContext cf ABI");
_Static_assert(offsetof(LiftGuestContext, of)==0x9b, "GuestContext of ABI");
_Static_assert(offsetof(LiftGuestContext, pf)==0x9c, "GuestContext pf ABI");
_Static_assert(offsetof(LiftGuestContext, af)==0x9d, "GuestContext af ABI");
_Static_assert(offsetof(LiftGuestContext, df)==0x9e, "GuestContext df ABI");
_Static_assert(offsetof(LiftGuestContext, mmx)==0x2f0, "GuestContext mmx ABI");
_Static_assert(offsetof(LiftGuestContext, arm_nzcv)==0x330, "ARM boundary ABI");
_Static_assert(sizeof(LiftGuestContext)==0x340, "host context ABI");
LiftGuestContext *lift_guest_context_current(void);
void lift_guest_context_activate(LiftGuestContext *context);
void lift_guest_context_reset(LiftGuestContext *context);

_Static_assert(offsetof(LiftGuestContext, fpu_stack)==0x2a0, "x87 stack ABI");
_Static_assert(offsetof(LiftGuestContext, fpu_top)==0x2e0, "x87 top ABI");
_Static_assert(offsetof(LiftGuestContext, fpu_cw)==0x2e4, "x87 control ABI");
_Static_assert(offsetof(LiftGuestContext, fpu_sw)==0x2e6, "x87 status ABI");
_Static_assert(offsetof(LiftGuestContext, mxcsr)==0x2e8, "MXCSR ABI");
