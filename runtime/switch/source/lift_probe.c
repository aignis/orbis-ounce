#include <switch.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "lift_table_meta.h"
#include "lift_table.c"

extern int _fn_0xb3ded0(void);
extern int lift_call(void *state, uintptr_t stack_offset, void *entry);

#define STATE_SIZE (64u * 1024u * 1024u)
#define GUEST_ADDR 0xb3ded0u
#define STATE_STACK_OFFSET 0x1000u

static uint8_t state[STATE_SIZE] __attribute__((aligned(16)));

static void log_line(FILE *log, const char *line)
{
    printf("%s\n", line);
    if (log) {
        fputs(line, log);
        fputc('\n', log);
        fflush(log);
    }
    consoleUpdate(NULL);
}

int main(void)
{
    PadState pad;
    FILE *log;
    char line[160];
    int result;
    unsigned i, table_index = 0;
    int table_found = 0;
    uintptr_t entry = (uintptr_t)&_fn_0xb3ded0;

    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    (void)nxlinkStdio();
    if (R_FAILED(fsdevMountSdmc())) {
        printf("TABLE_FAIL fsdevMountSdmc\n");
        goto wait_exit;
    }
    log = fopen("sdmc:/lift.log", "wb");
    for (i = 0; i < lift_table_n; ++i) {
        if (lift_table[i].guest_addr == GUEST_ADDR) {
            table_index = i;
            table_found = 1;
            break;
        }
    }
    snprintf(line, sizeof line, "TABLE_SRC %u %.8s", (unsigned)lift_table_n, TABLE_SRC_SHA256);
    log_line(log, line);
    snprintf(line, sizeof line, "TABLE_OK %u", (unsigned)lift_table_n);
    log_line(log, line);

    if (!table_found || lift_table[table_index].guest_addr != GUEST_ADDR) {
        snprintf(line, sizeof line, "BLOCK_FAIL %x table_address", GUEST_ADDR);
        log_line(log, line);
        goto finish;
    }
    memset(state, 0, sizeof state);
    result = lift_call(state, STATE_STACK_OFFSET, (void *)entry);
    snprintf(line, sizeof line, "BLOCK_OK %x %d", GUEST_ADDR, result);
    log_line(log, line);

finish:
    if (log) fclose(log);
wait_exit:
    for (i = 0; i < 60 * 60; ++i) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
        svcSleepThread(1000000000ll / 60);
    }
    consoleExit(NULL);
    return 0;
}
