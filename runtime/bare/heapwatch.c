/* P-D38 debugging aid: watch the guest list table at 0x263cf00 (read by _fn_0x6bc220: entries
 * are node pointers, a node's next pointer is the unaligned qword at node+4). r89 crashed with a
 * node "pointer" 0xffa4a4a4ff707070 (pixel-like data): something overwrote a node.
 * me1_heapwatch_tick() validates every bucket; a bucket that was valid and becomes invalid is
 * reported once, together with the last memcpy destinations that overlapped the bad node. */
#include <stdint.h>

#ifdef LIFT_PROFILE_ME2
extern uint8_t *guest;
#else
extern uint8_t guest[];
#endif
void me1_log(const char *s, uint64_t v);

#define TABLE 0x263cf00ull
#define BUCKETS 256
#define LIMIT 0xE0000000ull /* = GUEST_SIZE */
static uint8_t state[BUCKETS];   /* 0 unknown, 1 valid, 2 reported */
static uint64_t ticks;

static struct { uint64_t dst, len, site; } mc_ring[64];
static unsigned mc_pos;
void me1_heapwatch_memcpy(uint64_t dst, uint64_t len, uint64_t site) {
    mc_ring[mc_pos & 63].dst = dst; mc_ring[mc_pos & 63].len = len; mc_ring[mc_pos & 63].site = site;
    mc_pos++;
}

static int ok(uint64_t p) { return p == 0 || (p >= 0x10000 && p + 16 < LIMIT); }

void me1_heapwatch_tick(uint64_t hits) {
    if (++ticks % 20000) return;
    for (int b = 0; b < BUCKETS; b++) {
        if (state[b] == 2) continue;
        uint64_t prev = 0, node = *(uint64_t *)(void *)(guest + TABLE + 8 * b);
        int depth = 0, good = 1;
        while (node && depth < 100000) {
            if (!ok(node)) { good = 0; break; }
            prev = node;
            uint64_t nx; __builtin_memcpy(&nx, guest + node + 4, 8);
            node = nx; depth++;
        }
        if (!ok(node)) good = 0;
        if (good) { state[b] = 1; continue; }
        if (state[b] == 1) {
            state[b] = 2;
            me1_log("[hw] CORRUPT bucket=", (uint64_t)b);
            me1_log("     hits=", hits);
            me1_log("     depth=", (uint64_t)depth);
            me1_log("     node=", prev);
            me1_log("     bad=", node);
            for (unsigned i = 0; i < 64; i++) {
                unsigned k = (mc_pos - 1 - i) & 63;
                uint64_t d = mc_ring[k].dst, l = mc_ring[k].len;
                if (prev && d <= prev + 12 && prev + 4 < d + l) {
                    me1_log("     memcpy hit dst=", d); me1_log("       len=", l); me1_log("       site=", mc_ring[k].site);
                }
            }
        }
    }
}
