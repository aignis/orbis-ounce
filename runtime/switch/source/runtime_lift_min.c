/* Bisect build of runtime-lift.nro: SAME link (corpus + HLE + platform objects), but main only
 * writes LIFT_MAIN to sdmc:/runtime-lift-min.log and returns; the game is never started.
 * If this boots and the full NRO does not, the failure is in what the full main adds; if it also
 * crashes, it is the image size / format / pre-main code of the 119 MB link. */
#include <switch.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

extern int lift_arena_map(void) __attribute__((weak));
extern uint8_t *guest;
extern void lift_log_open_sd(const char *path);
extern int lift_log_attach_nxlink(void);
extern void lift_log_flush(void);
static volatile int g_appinit;

void userAppInit(void) { g_appinit = 1; }

int main(void) {
    /* sdmc: is already mounted by libounce: open first, mount only if that fails (see min3). */
    FILE *f = fopen("sdmc:/runtime-lift-min.log", "wb");
    if (!f) { (void)fsdevMountSdmc(); f = fopen("sdmc:/runtime-lift-min.log", "wb"); }
    if (!f) return 1;
    fprintf(f, "LIFT_MAIN\nLIFT_APPINIT %s\n", g_appinit ? "OK" : "NOT_RUN");
    fprintf(f, "LIFT_HEAP_OVERRIDE addr=%p size=0x%llx\n", envGetHeapOverrideAddr(),
            (unsigned long long)envGetHeapOverrideSize());
    void *p = malloc(1u << 20);
    fprintf(f, "LIFT_MALLOC_1MB %s\n", p ? "OK" : "FAIL");
    /* lift_arena_map logs through stdout: send it to sdmc:/runtime-lift-min.heap.log (+ nxlink if attached). */
    lift_log_open_sd("sdmc:/runtime-lift-min.heap.log");
    (void)lift_log_attach_nxlink();
    if (lift_arena_map) {
        int rc2 = lift_arena_map();
        fprintf(f, "LIFT_ARENA rc=%d base=%p (aligned_alloc on loader heap)\n", rc2, (void *)guest);
    } else fprintf(f, "LIFT_ARENA not linked (stock __libnx_initheap)\n");
    fprintf(f, "LIFT_MIN_DONE\n");
    fflush(stdout);
    lift_log_flush();
    fclose(f);
    return 0;
}
