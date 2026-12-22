/* SPDX-License-Identifier: MIT */
#ifndef LIFT_AFFINITY_POLICY_H
#define LIFT_AFFINITY_POLICY_H
#include <stdint.h>
static inline uint64_t lift_affinity_nth(uint64_t mask,unsigned ordinal) {
 while(ordinal-- && mask)mask &= mask-1;
 return mask & (0-mask);
}
/* Match native owner masks (32 bits). Six effective rights are mandatory;
 * extra rights do not expand the partition or create new guest threads. */
static inline int lift_affinity_six_available(uint64_t mask) {
 return mask<=UINT32_MAX && lift_affinity_nth(mask,5)!=0;
}
static inline uint32_t lift_affinity_guest_four(uint64_t mask) {
 if(!lift_affinity_six_available(mask))return 0;
 uint32_t out=0;for(unsigned i=0;i<4;i++)out|=(uint32_t)lift_affinity_nth(mask,i);
 return out;
}
/* Service roles keep the granted process mask under T73; small profiles pin strictly. */
static inline uint64_t lift_affinity_requested(uint64_t process,uint64_t preferred) {
#ifdef LIFT_T73_SIX_CORE
 (void)preferred;return process;
#else
 (void)process;return preferred;
#endif
}
/* Guest threads under T73 use the 4-core guest partition (leaving cores 4-5 for
 * CP/PendingOps/audio) while keeping preferred as ideal core. */
static inline uint64_t lift_affinity_guest_mask(uint64_t process,uint64_t preferred) {
#ifdef LIFT_T73_SIX_CORE
 (void)preferred;
 uint64_t g4=lift_affinity_guest_four(process);
 return g4?g4:process;
#else
 (void)process;return preferred;
#endif
}
/* Map a PS4 thread affinity bitmask to an ideal core within the 4-core guest
 * partition without ever pinning the thread to a single core. */
static inline int lift_affinity_ps4_to_ideal(uint32_t guest_mask,uint64_t ps4_mask,int fallback_core) {
 if(!guest_mask)return fallback_core;
 int cores[32];unsigned n=0;
 for(unsigned c=0;c<32;c++)if(guest_mask&(1u<<c))cores[n++]=(int)c;
 if(!n)return fallback_core;
 if(ps4_mask && ps4_mask!=UINT64_MAX) {
  unsigned bit=(unsigned)__builtin_ctzll(ps4_mask);
  return cores[bit % n];
 }
 if(fallback_core>=0 && fallback_core<32 && (guest_mask&(1u<<fallback_core)))return fallback_core;
 return cores[0];
}
/* Fixed-cores 6-core scheduling pattern inspired by cpypwn/bloodborne-ounce
 * (bb_switch_sched.c, GPL-2.0-or-later). */
static inline int lift_affinity_binding_valid(uint64_t process,uint64_t preferred,
 uint64_t applied,int ideal,int observed) {
 if(!preferred || observed<0 || observed>=64)return 0;
#if defined(LIFT_T73_SIX_CORE) || (defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES)
#if defined(LIFT_EXPERIMENT_FIXED_CORES) && LIFT_EXPERIMENT_FIXED_CORES
 int mask_ok=(applied!=0) && ((applied & ~process)==0);
#else
 uint64_t guest4=lift_affinity_guest_four(process);
 int mask_ok=(applied==process) || (guest4 && applied==guest4);
#endif
 return mask_ok && (preferred&applied)==preferred &&
        ideal==__builtin_ctzll(preferred) && (applied&(UINT64_C(1)<<observed))!=0;
#else
 (void)process;(void)ideal;
 return applied==preferred && observed==__builtin_ctzll(preferred);
#endif
}
#endif
