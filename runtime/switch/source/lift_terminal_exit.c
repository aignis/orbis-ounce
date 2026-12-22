#include "partial-mode.h"
#include "lift_terminal_runtime.h"
#include <stdint.h>
#include <errno.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
extern void __real_exit(int) __attribute__((noreturn));
extern void __real__exit(int) __attribute__((noreturn));
__attribute__((noreturn,noinline)) void __wrap_exit(int status){
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 lift_partial_park();
#endif
 int saved=errno;lift_terminal_values("exit",(uint64_t)(int64_t)status,(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)),0,0);errno=saved;__real_exit(status);}
__attribute__((noreturn,noinline)) void __wrap__exit(int status){
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 lift_partial_park();
#endif
 int saved=errno;lift_terminal_values("_exit",(uint64_t)(int64_t)status,(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)),0,0);errno=saved;__real__exit(status);}
#ifdef __SWITCH__
extern Result __real_svcBreak(u32,uintptr_t,uintptr_t);
Result __wrap_svcBreak(u32 reason,uintptr_t address,uintptr_t size){
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 lift_partial_park();
#endif
 int saved=errno;lift_terminal_values("svcBreak",reason,address,size,(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)));errno=saved;return __real_svcBreak(reason,address,size);}
#endif
