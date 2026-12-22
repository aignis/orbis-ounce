#ifndef LIFT_TERMINAL_RECORD_H
#define LIFT_TERMINAL_RECORD_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Permanent CPU-side terminal journal, independent of diagnostic logging.
 * event is a NUL-terminated stable identifier; payload is exactly length bytes
 * (may be NULL only when length == 0). Inputs are borrowed for the call only.
 * Implementations must bound/copy payloads and tolerate reentry/concurrency.
 * No allocation, guest access or GPU wait is permitted on the terminal path.
 * Failure must not call abort/exit or recursively log. No success is implied.
 */
void lift_terminal_record(const char *event, const void *payload, size_t length);
/* Monotonic nanoseconds shared by all terminal records; no wall-clock time. */
uint64_t lift_terminal_clock_ns(void);
/* Provider: bounded CPU-cached GPU state; never read GPU memory or wait.
 * Returns bytes written, excluding NUL, <= capacity; no NUL guaranteed.
 * NULL buffer is permitted only with capacity == 0; returns 0 when unavailable.
 * Single strong provider or a weak unavailable fallback, decided at link time.
 */
size_t lift_terminal_gpu_snapshot(char *buffer, size_t capacity);
#ifdef __cplusplus
}
#endif
#endif
