// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define ME1_CPU_ABI_ID "ME1CPU2:NZCV_OF:PF_AF_DF_HOST:X87_F64:MMX_SEPARATE:MXCSR_RC_FTZ:CTX832"
#ifdef __ASSEMBLER__
.pushsection .me1.cpuabi,"",%progbits
.asciz ME1_CPU_ABI_ID
.popsection
#else
static const char me1_cpu_abi_note[] __attribute__((used,section(".me1.cpuabi"))) = ME1_CPU_ABI_ID;
#endif
