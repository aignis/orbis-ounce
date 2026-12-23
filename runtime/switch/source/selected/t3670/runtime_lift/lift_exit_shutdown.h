/* SPDX-License-Identifier: MIT */
#ifndef LIFT_EXIT_SHUTDOWN_H
#define LIFT_EXIT_SHUTDOWN_H

#include <stdint.h>

typedef struct LiftExitShutdownOps {
    void (*diag_main_cpu_snapshot)(void);
    void (*pc_sampler_stop)(void);
    void (*sampler_stop)(void);
    int (*threads_leave_game)(uint32_t drain_ms, uint32_t force_ms);
    int (*wait_main_thread)(void);
    void (*terminal_values)(const char *event, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
    void (*dump_all_threads)(const char *tag);
    void (*dump_vc_and_pgo)(void);
    void (*tanda_log_alive)(int total_alive, int left_workers, int main_alive);
    void (*audio_cleanup)(void);
    void (*rumble_shutdown)(void);
    void (*terminal_stop_heartbeat)(void);
    void (*trace_capture_shutdown)(void);
    void (*capture_exit_finalize)(void);
    void (*vc_bridge_stop)(void);
    void (*close_logs_and_session)(void);
    void (*tanda_finish_exit)(int join_watchdog);
    void (*svc_exit_process)(void);
} LiftExitShutdownOps;

/* Shared shutdown path for both g_tanda_auto and manual (+ / -) exit.
 * Returns 0 on clean manual exit (caller returns to hbmenu).
 * Never returns on tanda exit (_exit(0)) or when guest threads remain alive (svcExitProcess). */
static inline int lift_exit_shutdown(int is_tanda_auto, const LiftExitShutdownOps *ops) {
#ifdef LIFT_PROFILE_ME2
    {
        extern void me2_rlog_line(const char *s) __attribute__((weak));
        if (me2_rlog_line) {
            char ebuf[128];
            snprintf(ebuf, sizeof ebuf, "[ME2_ATEXIT_TRIGGER] lift_exit_shutdown enter tanda=%d", is_tanda_auto);
            me2_rlog_line(ebuf);
        }
    }
#endif
    if (ops->diag_main_cpu_snapshot) ops->diag_main_cpu_snapshot();
    if (ops->pc_sampler_stop) ops->pc_sampler_stop();
    if (ops->sampler_stop) ops->sampler_stop();

    int left_workers = ops->threads_leave_game ? ops->threads_leave_game(5000u, 3000u) : 0;
    int main_alive = ops->wait_main_thread ? ops->wait_main_thread() : 0;
    int total_alive = left_workers + main_alive;
#ifdef LIFT_PROFILE_ME2
    fprintf(stderr, "ME2_EXIT_SHUTDOWN workers=%d main=%d total=%d tanda=%d\n",
            left_workers, main_alive, total_alive, is_tanda_auto);
    fflush(stderr);
#endif

    if (ops->terminal_values) {
        ops->terminal_values("exit_alive_threads",
                             (uint64_t)total_alive,
                             (uint64_t)left_workers,
                             (uint64_t)main_alive,
                             (uint64_t)(is_tanda_auto ? 1 : 0));
    }

    if (total_alive > 0) {
        if (ops->dump_all_threads) ops->dump_all_threads("alive_guest_threads");
        if (ops->dump_vc_and_pgo) ops->dump_vc_and_pgo();
        if (is_tanda_auto) {
            if (ops->tanda_log_alive) ops->tanda_log_alive(total_alive, left_workers, main_alive);
            if (ops->tanda_finish_exit) ops->tanda_finish_exit(0);
            return 0;
        }
        if (ops->terminal_stop_heartbeat) ops->terminal_stop_heartbeat();
        if (ops->trace_capture_shutdown) ops->trace_capture_shutdown();
        if (ops->close_logs_and_session) ops->close_logs_and_session();
        if (ops->svc_exit_process) ops->svc_exit_process();
        return 1;
    }

    if (ops->audio_cleanup) ops->audio_cleanup();
    if (ops->rumble_shutdown) ops->rumble_shutdown();
    if (ops->terminal_stop_heartbeat) ops->terminal_stop_heartbeat();
    if (ops->trace_capture_shutdown) ops->trace_capture_shutdown();
    if (ops->capture_exit_finalize) ops->capture_exit_finalize();
    if (ops->vc_bridge_stop) ops->vc_bridge_stop();

    if (is_tanda_auto) {
        if (ops->tanda_finish_exit) ops->tanda_finish_exit(1);
        return 0;
    }

    if (ops->close_logs_and_session) ops->close_logs_and_session();
    return 0;
}

#endif
