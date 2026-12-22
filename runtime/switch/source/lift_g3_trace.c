/* Included by lift_session.c. The trace starts at the benchmark mark. */
#include "lift_g3_trace.h"

typedef struct {
    uint64_t ns, tid;
    const char *event;
    uint64_t a, b, c, d, e;
} G3Event;
_Static_assert(sizeof(G3Event) == 64, "G3 event size");

static G3Event g3_events[65536];
static uint64_t g3_deadline, g3_count, g3_lost;
static unsigned char g3_lock;
static int g3_closed;
_Thread_local uint64_t lift_g3_copy, lift_g3_ticket, lift_g3_cp_ticket;
static _Thread_local uint64_t g3_tid;

static uint64_t g3_now(void) {
    return armTicksToNs(armGetSystemTick());
}

static void g3_start(void) {
    __atomic_store_n(&g3_deadline, g3_now() + 10000000000ull, __ATOMIC_RELEASE);
}

uint64_t lift_g3_event(const char *event, uint64_t a, uint64_t b, uint64_t c,
                       uint64_t d, uint64_t e) {
    const uint64_t deadline = __atomic_load_n(&g3_deadline, __ATOMIC_ACQUIRE);
    if (!deadline || g3_now() >= deadline) return 0;
    if (!g3_tid) svcGetThreadId(&g3_tid, CUR_THREAD_HANDLE);
    while (__atomic_test_and_set(&g3_lock, __ATOMIC_ACQUIRE)) {}
    uint64_t id = 0;
    const uint64_t ns = g3_now();
    if (!g3_closed && ns < deadline) {
        if (g3_count < sizeof g3_events / sizeof *g3_events) {
            g3_events[g3_count++] = (G3Event){ns, g3_tid, event, a, b, c, d, e};
            id = g3_count;
        } else {
            ++g3_lost;
        }
    }
    __atomic_clear(&g3_lock, __ATOMIC_RELEASE);
    return id;
}

static void g3_dump(void) {
    while (__atomic_test_and_set(&g3_lock, __ATOMIC_ACQUIRE)) {}
    g3_closed = 1;
    __atomic_clear(&g3_lock, __ATOMIC_RELEASE);
    char path[512];
    if (!lift_session_path(path, sizeof path, "g3-trace.tsv")) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "ns\ttid\tevent\ta\tb\tc\td\te\n");
    for (uint64_t i = 0; i < g3_count; ++i) {
        const G3Event *r = &g3_events[i];
        fprintf(f, "%llu\t%llu\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\n",
                (unsigned long long)r->ns, (unsigned long long)r->tid, r->event,
                (unsigned long long)r->a, (unsigned long long)r->b, (unsigned long long)r->c,
                (unsigned long long)r->d, (unsigned long long)r->e);
    }
    fprintf(f, "# end\t%llu\t%llu\n", (unsigned long long)g3_count, (unsigned long long)g3_lost);
    if (fclose(f)) lift_session_log_line("G3_TRACE write failed");
}
