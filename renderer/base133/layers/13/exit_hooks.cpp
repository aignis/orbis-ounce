// SPDX-License-Identifier: GPL-2.0-or-later
#include "blackbox116.h"
#include "lift_abnormal_exit.h"
// Link with --wrap for each symbol below. No signal handlers or GPU operations.
extern "C" {
[[noreturn]] void __real_abort();
void __real__Z16assert_fail_implv();
[[noreturn]] void __real__Z16unreachable_implv();
[[noreturn]] void __real___assert_func(const char*,int,const char*,const char*);
__attribute__((weak)) void lift_tanda_note_crash_reason(const char*);
static void format_assert_reason(char *out, size_t cap, const char *file, int line) {
 const char *prefix = "assert_func ";
 size_t pos = 0;
 while (prefix[pos] && pos + 1 < cap) { out[pos] = prefix[pos]; pos++; }
 const char *base = file ? file : "?";
 for (const char *p = base; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
 while (*base && pos + 1 < cap) out[pos++] = *base++;
 if (pos + 1 < cap) out[pos++] = ':';
 if (line < 0) line = 0;
 char digits[16]; int nd = 0;
 unsigned u = (unsigned)line;
 do { digits[nd++] = (char)('0' + (u % 10u)); u /= 10u; } while (u && nd < 16);
 while (nd > 0 && pos + 1 < cap) out[pos++] = digits[--nd];
 out[pos] = '\0';
}
void lift_abnormal_exit_capture() {
 Blackbox116::Dump("abort");
}
void __wrap__Z16assert_fail_implv() {
 if (lift_tanda_note_crash_reason) lift_tanda_note_crash_reason("assert_fail");
 Blackbox116::Dump("assertion"); __real__Z16assert_fail_implv();
}
[[noreturn]] void __wrap__Z16unreachable_implv() {
 if (lift_tanda_note_crash_reason) lift_tanda_note_crash_reason("unreachable");
 Blackbox116::Dump("unreachable"); __real__Z16unreachable_implv();
}
[[noreturn]] void __wrap___assert_func(const char* file,int line,const char* fn,const char* expr) {
 if (lift_tanda_note_crash_reason) {
  char reason[96];
  format_assert_reason(reason, sizeof(reason), file, line);
  lift_tanda_note_crash_reason(reason);
 }
 Blackbox116::Dump("assertion_libc"); __real___assert_func(file,line,fn,expr);
}
}
