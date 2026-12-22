// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Strong mandatory hook. Captures abnormal-exit rings and returns; never aborts.
// Called once by lift_abort_finish after runtime registers and journal persist.
void lift_abnormal_exit_capture(void);
#ifdef __cplusplus
}
#endif
