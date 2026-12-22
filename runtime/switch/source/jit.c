#include <switch.h>
#include <switch/arm/cache.h>
#include <switch/kernel/jit.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ARENA_SIZE (32u * 1024u * 1024u)
#define RECYCLE_SIZE (8u * 1024u * 1024u)
#define THREAD_STACK_SIZE (64u * 1024u)

typedef int (*StubFn)(void);
typedef struct { StubFn fn; volatile int value; } ThreadCall;
static FILE *g_log;

static void report(const char *format, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, format);
    vsnprintf(line, sizeof line, format, ap);
    va_end(ap);
    printf("%s\n", line);
    if (g_log) { fputs(line, g_log); fputc('\n', g_log); fflush(g_log); }
    consoleUpdate(NULL);
}

static void thread_entry(void *arg)
{
    ThreadCall *call = (ThreadCall *)arg;
    call->value = call->fn();
    svcExitThread();
}

static void wait_exit(PadState *pad)
{
    unsigned i;
    report("pulsa + para salir");
    for (i = 0; i < 60 * 60; ++i) {
        padUpdate(pad);
        if (padGetButtonsDown(pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
        svcSleepThread(1000000000ll / 60);
    }
}

int main(void)
{
    /* mov w0, #42; ret */
    static const uint32_t stub[] = { 0x52800540u, 0xd65f03c0u };
    static uint8_t thread_stack[THREAD_STACK_SIZE] __attribute__((aligned(16)));
    PadState pad;
    Jit arena = {0};
    Jit recycle = {0};
    ThreadCall call = {0};
    Handle thread = INVALID_HANDLE;
    Result rc, create_thread_rc, start_rc, wait_rc, close_rc;

    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    (void)nxlinkStdio();

    rc = fsdevMountSdmc();
    if (R_FAILED(rc)) {
        printf("ARENA_FAIL fsdevMountSdmc 0x%08x\n", (unsigned)rc);
        consoleUpdate(NULL);
        wait_exit(&pad);
        consoleExit(NULL);
        return 0;
    }
    g_log = fopen("sdmc:/jit.log", "wb");

    rc = jitCreate(&arena, ARENA_SIZE);
    if (R_FAILED(rc)) {
        report("ARENA_FAIL jitCreate 0x%08x object=NULL", (unsigned)rc);
        wait_exit(&pad);
        goto done;
    }
    report("ARENA_OK object=%p size=%u rw=%p rx=%p", (void *)&arena, ARENA_SIZE,
           jitGetRwAddr(&arena), jitGetRxAddr(&arena));

    rc = jitTransitionToWritable(&arena);
    if (R_FAILED(rc)) {
        report("THREAD_FAIL jitTransitionToWritable 0x%08x", (unsigned)rc);
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }
    memcpy(jitGetRwAddr(&arena), stub, sizeof stub);
    armDCacheFlush(jitGetRwAddr(&arena), ARENA_SIZE);
    rc = jitTransitionToExecutable(&arena);
    if (R_FAILED(rc)) {
        report("THREAD_FAIL jitTransitionToExecutable 0x%08x", (unsigned)rc);
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }

    call.fn = (StubFn)jitGetRxAddr(&arena);
    call.value = -1;
    rc = svcCreateThread(&thread, thread_entry, &call,
                         thread_stack + THREAD_STACK_SIZE, 0x2c, -2);
    create_thread_rc = rc;
    if (R_FAILED(rc)) {
        report("THREAD_FAIL svcCreateThread 0x%08x", (unsigned)rc);
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }
    start_rc = svcStartThread(thread);
    if (R_FAILED(start_rc)) {
        report("THREAD_FAIL svcStartThread 0x%08x", (unsigned)start_rc);
        (void)svcCloseHandle(thread); thread = INVALID_HANDLE;
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }
    wait_rc = svcWaitSynchronizationSingle(thread, 10000000000ull);
    close_rc = svcCloseHandle(thread); thread = INVALID_HANDLE;
    if (R_FAILED(wait_rc)) {
        report("THREAD_FAIL svcWaitSynchronization 0x%08x", (unsigned)wait_rc);
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }
    if (R_FAILED(close_rc)) {
        report("THREAD_FAIL svcCloseHandle 0x%08x", (unsigned)close_rc);
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }
    if (call.value != 42) {
        report("THREAD_FAIL return_value 0x%08x", (unsigned)call.value);
        (void)jitClose(&arena); wait_exit(&pad); goto done;
    }
    report("THREAD_OK value=%d create=0x%08x start=0x%08x wait=0x%08x close=0x%08x",
           call.value, (unsigned)create_thread_rc, (unsigned)start_rc, (unsigned)wait_rc,
           (unsigned)close_rc);

    close_rc = jitClose(&arena);
    if (R_FAILED(close_rc)) {
        report("RECYCLE_FAIL jitClose 0x%08x", (unsigned)close_rc);
        wait_exit(&pad); goto done;
    }
    rc = jitCreate(&recycle, RECYCLE_SIZE);
    if (R_FAILED(rc)) {
        report("RECYCLE_FAIL jitCreate 0x%08x", (unsigned)rc);
        wait_exit(&pad); goto done;
    }
    close_rc = jitClose(&recycle);
    if (R_FAILED(close_rc)) {
        report("RECYCLE_FAIL jitClose2 0x%08x", (unsigned)close_rc);
        wait_exit(&pad); goto done;
    }
    report("RECYCLE_OK object=%p size=%u rw=%p rx=%p", (void *)&recycle,
           RECYCLE_SIZE, jitGetRwAddr(&recycle), jitGetRxAddr(&recycle));
    wait_exit(&pad);

done:
    if (thread != INVALID_HANDLE) (void)svcCloseHandle(thread);
    if (g_log) { fclose(g_log); g_log = NULL; }
    consoleExit(NULL);
    return 0;
}
