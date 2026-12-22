#pragma once
#include <stdint.h>

enum LiftIncidentEvent {
    LIFT_IME_CLOSE_BEGIN, LIFT_IME_CLOSE_END, LIFT_IME_FINISH, LIFT_IME_TERM,
    LIFT_IME_PAD, LIFT_IME_FLIP, LIFT_IME_SINK
};
enum LiftIncidentSink {
    LIFT_SINK_NONE, LIFT_SINK_STOPPED, LIFT_SINK_BACKOFF, LIFT_SINK_THREAD_ERROR,
    LIFT_SINK_DROPPED, LIFT_SINK_FAILED, LIFT_SINK_OK
};

enum LiftPm4Path { LIFT_PM4_CLASSIFY, LIFT_PM4_PRIMARY, LIFT_PM4_FALLBACK };
enum LiftPm4Operation {
    LIFT_PM4_DCB_BYTES, LIFT_PM4_DCB_DWORDS, LIFT_PM4_BODY, LIFT_PM4_OPCODES,
    LIFT_PM4_COLOR_TARGETS, LIFT_PM4_VS, LIFT_PM4_PS, LIFT_PM4_CS,
    LIFT_PM4_DRAW_GROW, LIFT_PM4_DISPATCH_GROW, LIFT_PM4_DRAW_SNAPSHOT, LIFT_PM4_DISPATCH_SNAPSHOT,
    LIFT_PM4_DRAW_REG_PAGES, LIFT_PM4_DISPATCH_REG_PAGES
};
typedef struct {
    uint64_t wall_ns, free_bytes;
    uint32_t total_rc, used_rc;
    int sampled;
} LiftPm4Memory;
typedef struct {
    uint64_t flip, dcb, offset_dw, bytes, size, capacity;
    uint32_t opcode;
    enum LiftPm4Path path;
    enum LiftPm4Operation operation;
    LiftPm4Memory memory;
} LiftPm4Fault;

enum LiftMovieReason {
    LIFT_MOVIE_GPU, LIFT_MOVIE_NO_COMPUTE, LIFT_MOVIE_CAPABILITY, LIFT_MOVIE_DISABLED,
    LIFT_MOVIE_DRAW, LIFT_MOVIE_PS_HASH, LIFT_MOVIE_PS_RESOURCES, LIFT_MOVIE_BINDINGS,
    LIFT_MOVIE_IMAGE, LIFT_MOVIE_CS_MISSING, LIFT_MOVIE_FLATBUF, LIFT_MOVIE_SHARP,
    LIFT_MOVIE_OUTPUT, LIFT_MOVIE_INIT, LIFT_MOVIE_REASON_COUNT
};

enum LiftWorkerMark {
    LIFT_WORKER_BEGIN, LIFT_ACQUIRE_BEGIN, LIFT_ACQUIRE_END, LIFT_WORKER_END
};

#if defined(__SWITCH__) && defined(LIFT_GFX)
#ifdef __cplusplus
extern "C" {
#endif
int lift_diag_enabled(void);
void lift_diag_toggle(void);
void lift_incident_note(enum LiftIncidentEvent event, uint32_t dialog, uint64_t a,
                        uint64_t b, uint64_t c);
void lift_incident_backoff(uint64_t flip, const char *phase, const char *cause);
void lift_incident_dump(void);
void lift_incident_pm4_record(const LiftPm4Fault *fault);
void lift_incident_pm4_rearm(void);
void lift_perf_pm4_sample(LiftPm4Fault *allocation);
void lift_perf_worker_mark(uint64_t flip, enum LiftWorkerMark mark, int32_t result);
void lift_perf_movie_route(uint64_t flip, int gpu);
void lift_perf_movie_reason(uint64_t flip, enum LiftMovieReason reason, uint64_t detail, int32_t result);
void lift_perf_dump(void);
#ifdef __cplusplus
}
#endif
#else
static inline int lift_diag_enabled(void) { return 1; }
static inline void lift_incident_note(enum LiftIncidentEvent event, uint32_t dialog,
                                      uint64_t a, uint64_t b, uint64_t c) {
    (void)event; (void)dialog; (void)a; (void)b; (void)c;
}
#endif

/* Gate the call site so formatting arguments are evaluated only when enabled. */
#define LIFT_DIAG_PRINTF(...) (lift_diag_enabled() ? printf(__VA_ARGS__) : 0)
#define LIFT_DIAG_PUTS(s) (lift_diag_enabled() ? puts(s) : 0)
