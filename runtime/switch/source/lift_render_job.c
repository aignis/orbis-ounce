/* SPDX-License-Identifier: MIT -- see lift_render_job.h. Valid C and C++. */
#include "lift_render_job.h"
#include "lift_diag.h"
#include "lift_sync.h"
#include <stdio.h>
#if defined(ME1_HOST_BENCH) && defined(ME1_JOBDUMP)
#include <stdlib.h>
#include <string.h>
#endif

#define LIFT_RENDER_MAX_SPANS 256u   /* streams per frame; generous (a UE3 frame submits a handful) */

static LiftMutex g_render_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_RENDER);
static LiftRenderSpan g_spans[LIFT_RENDER_MAX_SPANS];
static uint32_t g_span_count;
static uint64_t g_dropped, g_flips;
static LiftRenderSink g_sink;
static void *g_sink_user;
static const uint8_t *g_guest;
static uint64_t g_guest_size;

#if defined(ME1_HOST_BENCH) && defined(ME1_JOBDUMP)
#define JOBDUMP_MAX_RANGES 1024u
#define JOBDUMP_SHADER_BYTES (1u << 20)
#define JOBDUMP_POINTER_BYTES (1u << 16)
typedef struct JobDumpRange { uint64_t addr, size; } JobDumpRange;
extern uint64_t me1_heap_top(void) __attribute__((weak));

/* ME1_JOBDUMP_FLIPS="2500,4000,4800" overrides the default selection (flips 1, 2, 3, 50, 300). */
extern unsigned me1_pad_edge_count __attribute__((weak));
/* ME1_JOBDUMP_PADEDGE=N: dump the flip N flips after each scripted-pad event (first read, every press/release). */
static int jobdump_pad_edge(uint64_t flip) {
    const char *n = getenv("ME1_JOBDUMP_PADEDGE");
    static unsigned seen; static uint64_t due;
    if (!n || !*n || !&me1_pad_edge_count) return 0;
    unsigned e = me1_pad_edge_count;
    if (e != seen) { seen = e; due = flip + strtoull(n, NULL, 10); }
    if (due && flip >= due) { due = 0; return 1; }
    return 0;
}

static int jobdump_selected(uint64_t flip) {
    if (jobdump_pad_edge(flip)) return 1;
    const char *list = getenv("ME1_JOBDUMP_FLIPS");
    if (list && *list) {
        for (const char *p = list; *p;) {
            char *end;
            unsigned long long v = strtoull(p, &end, 10);
            if (end == p) break;
            if (v == flip) return 1;
            p = (*end == ',' || *end == '+' || *end == ':') ? end + 1 : end;   /* ',' splits qemu -E: use '+' there */
        }
        return 0;
    }
    return flip == 1 || flip == 2 || flip == 3 || flip == 50 || flip == 300;
}

static int jobdump_add_range(JobDumpRange *ranges, uint32_t *count,
                             uint64_t addr, uint64_t size) {
    if (!size || addr >= g_guest_size || size > g_guest_size - addr) return 1;
    if (*count >= JOBDUMP_MAX_RANGES) return 0;
    ranges[(*count)++] = (JobDumpRange){addr, size};
    return 1;
}

static int jobdump_walk_pm4(JobDumpRange *ranges, uint32_t *count,
                            uint64_t addr, uint64_t dwords, unsigned depth) {
    if (depth > 4 || !dwords || addr >= g_guest_size ||
        dwords > (g_guest_size - addr) / 4) return 1;
    if (!jobdump_add_range(ranges, count, addr, dwords * 4)) return 0;
    const uint32_t *p = (const uint32_t *)(const void *)(g_guest + addr);
    const uint32_t *end = p + dwords;
    while (p < end) {
        const uint32_t h = *p++;
        const uint32_t type = h >> 30;
        if (type == 2) continue;
        if (type != 3) break;
        const uint32_t op = (h >> 8) & 0xff;
        const uint32_t n = ((h >> 16) & 0x3fff) + 1;
        if ((uint64_t)(end - p) < n) break;
        if (op == 0x76 && n >= 2) {
            const uint32_t reg = p[0] & 0xffff;
            const uint32_t data_count = n - 1;
            const uint32_t shader_regs[3] = {0x08, 0x48, 0x20c}; /* PS, VS, CS PGM_LO */
            for (unsigned s = 0; s < 3; ++s) {
                if (shader_regs[s] < reg || shader_regs[s] - reg >= data_count) continue;
                const uint64_t code = (uint64_t)p[1 + shader_regs[s] - reg] << 8;
                if (code < g_guest_size) {
                    const uint64_t bytes = g_guest_size - code < JOBDUMP_SHADER_BYTES
                        ? g_guest_size - code : JOBDUMP_SHADER_BYTES;
                    if (!jobdump_add_range(ranges, count, code, bytes)) return 0;
                }
            }
            for (uint32_t i = 1; i + 1 < n; ++i) {
                const uint64_t pointer = p[i] | ((uint64_t)p[i + 1] << 32);
                if (pointer < 0x40000000ull || pointer >= g_guest_size) continue;
                const uint64_t bytes = g_guest_size - pointer < JOBDUMP_POINTER_BYTES
                    ? g_guest_size - pointer : JOBDUMP_POINTER_BYTES;
                if (!jobdump_add_range(ranges, count, pointer, bytes)) return 0;
            }
        }
        if (op == 0x3f && n >= 3) {
            const uint64_t ib_addr = p[0] | ((uint64_t)(p[1] & 0xffff) << 32);
            const uint64_t ib_dw = p[2] & 0xfffff;
            if (!jobdump_walk_pm4(ranges, count, ib_addr, ib_dw, depth + 1)) return 0;
        }
        p += n;
    }
    return 1;
}

static int jobdump_range_cmp(const void *a, const void *b) {
    const JobDumpRange *ra = (const JobDumpRange *)a;
    const JobDumpRange *rb = (const JobDumpRange *)b;
    return ra->addr < rb->addr ? -1 : ra->addr > rb->addr ? 1 : 0;
}

static void jobdump_write(uint64_t flip, const LiftRenderSpan *spans, uint32_t span_count) {
    const char *dir = getenv("ME1_JOBDUMP_DIR");
    const char *enabled = getenv("ME1_JOBDUMP");
    if (!dir || !*dir || !enabled || !*enabled || *enabled == '0') return;

    JobDumpRange ranges[JOBDUMP_MAX_RANGES];
    uint32_t nranges = 0;
    uint64_t heap_end = 0x10000000ull;
    if (me1_heap_top) {
        const uint64_t top = me1_heap_top();
        if (top > heap_end && top <= g_guest_size) heap_end = top;
    }
    if (!jobdump_add_range(ranges, &nranges, 0, heap_end)) return;
    /* Early loading jobs keep PS texture data and small resource buffers in the
     * GPU-visible arena. Capture that range so PC replay has both. */
    if (0x4f000000ull < g_guest_size) {
        const uint64_t bytes = g_guest_size - 0x4f000000ull < 0x0c000000ull
            ? g_guest_size - 0x4f000000ull : 0x0c000000ull;
        if (!jobdump_add_range(ranges, &nranges, 0x4f000000ull, bytes)) return;
    }
    /* UI frames sample textures that live higher in the direct-memory arena (PS T# bases seen at 0x6c86c400,
     * 0x6cc70400, 0x6ee3c000): capture 0x6a000000..0x86000000 as one more header range. */
    if (0x6a000000ull < g_guest_size) {
        const uint64_t bytes = g_guest_size - 0x6a000000ull < 0x1c000000ull
            ? g_guest_size - 0x6a000000ull : 0x1c000000ull;
        if (!jobdump_add_range(ranges, &nranges, 0x6a000000ull, bytes)) return;
    }
    for (uint32_t i = 0; i < span_count; ++i)
        if (!jobdump_walk_pm4(ranges, &nranges, spans[i].addr, spans[i].dwords, 0)) return;

    qsort(ranges, nranges, sizeof(ranges[0]), jobdump_range_cmp);
    uint32_t merged = 0;
    for (uint32_t i = 0; i < nranges; ++i) {
        const uint64_t end = ranges[i].addr + ranges[i].size;
        if (merged && ranges[i].addr <= ranges[merged - 1].addr + ranges[merged - 1].size) {
            const uint64_t prev_end = ranges[merged - 1].addr + ranges[merged - 1].size;
            if (end > prev_end) ranges[merged - 1].size = end - ranges[merged - 1].addr;
        } else ranges[merged++] = ranges[i];
    }
    nranges = merged;

    char path[1024];
    const int path_len = snprintf(path, sizeof(path), "%s/flip_%03llu.me1cap", dir,
                                  (unsigned long long)flip);
    if (path_len < 0 || (size_t)path_len >= sizeof(path)) {
        printf("JOBDUMP flip=%llu error=path_too_long\n", (unsigned long long)flip);
        return;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        printf("JOBDUMP flip=%llu error=open_failed\n", (unsigned long long)flip);
        return;
    }
    const uint32_t header[6] = {0x4631454d, 0x454d4152, 1, span_count, nranges, 0};
    int ok = fwrite(header, sizeof(header), 1, f) == 1;
    for (uint32_t i = 0; ok && i < span_count; ++i) {
        const uint64_t submit[4] = {spans[i].addr, (uint64_t)spans[i].dwords * 4, 0, 0};
        ok = fwrite(submit, sizeof(submit), 1, f) == 1;
    }
    uint64_t bytes = 0;
    for (uint32_t i = 0; ok && i < nranges; ++i) {
        const uint64_t range[2] = {ranges[i].addr, ranges[i].size};
        ok = fwrite(range, sizeof(range), 1, f) == 1 &&
             fwrite(g_guest + ranges[i].addr, 1, (size_t)ranges[i].size, f) == ranges[i].size;
        bytes += ranges[i].size;
    }
    if (fclose(f) != 0) ok = 0;
    printf("JOBDUMP flip=%llu %s ranges=%u bytes=%llu path=%s\n",
           (unsigned long long)flip, ok ? "OK" : "WRITE_FAILED", nranges,
           (unsigned long long)bytes, path);
}
#endif

/* Diagnostic: lift_render_enable_stats(1) prints one RENDER_FLIP line per flip with the number of draw and
 * dispatch packets in the PM4 streams of the job (type-3 headers, INDIRECT_BUFFER followed up to depth 4). */
static int g_stats;
void lift_render_enable_stats(int on) { lift_mutex_lock(&g_render_lock); g_stats=on; lift_mutex_unlock(&g_render_lock); }
static void count_pm4(const uint8_t *guest, uint64_t size, uint64_t addr, uint64_t dwords, int depth,
                      uint32_t *pkts, uint32_t *draws, uint32_t *disp) {
    if (depth > 4 || addr + dwords * 4 > size) return;
    const uint32_t *c = (const uint32_t *)(const void *)(guest + addr), *end = c + dwords;
    while (c < end) {
        uint32_t h = *c, type = h >> 30;
        if (type == 2) { c++; continue; }
        if (type != 3) return;
        uint32_t op = (h >> 8) & 0xff, n = ((h >> 16) & 0x3fff) + 1;
        if (c + 1 + n > end) return;
        ++*pkts;
        if (op == 0x27 || op == 0x2D || op == 0x35 || op == 0x24 || op == 0x25) ++*draws;
        else if (op == 0x15 || op == 0x16) ++*disp;
        else if (op == 0x3F && n >= 3)
            count_pm4(guest, size, c[1] | ((uint64_t)(c[2] & 0xffff) << 32), c[3] & 0xfffff, depth + 1, pkts, draws, disp);
        c += 1 + n;
    }
}

void lift_render_set_sink(LiftRenderSink sink, void *user) { lift_mutex_lock(&g_render_lock); g_sink=sink; g_sink_user=user; lift_mutex_unlock(&g_render_lock); }
void lift_render_set_guest(const uint8_t *guest, uint64_t guest_size) { lift_mutex_lock(&g_render_lock); g_guest=guest; g_guest_size=guest_size; lift_mutex_unlock(&g_render_lock); }
uint64_t lift_render_flips(void) { return __atomic_load_n(&g_flips,__ATOMIC_RELAXED); }
uint64_t lift_render_dropped_spans(void) { return __atomic_load_n(&g_dropped,__ATOMIC_RELAXED); }

void lift_render_note_pm4(uint64_t addr, uint32_t dwords) {
    if (!addr || !dwords) return;
    lift_mutex_lock(&g_render_lock);
    if (g_span_count >= LIFT_RENDER_MAX_SPANS) { __atomic_fetch_add(&g_dropped,1,__ATOMIC_RELAXED); lift_mutex_unlock(&g_render_lock); return; }
    g_spans[g_span_count].addr = addr;
    g_spans[g_span_count].dwords = dwords;
    g_span_count++;
    lift_mutex_unlock(&g_render_lock);
}

static uint64_t g_flip_addr;
extern uint32_t me1_ime_note_flip(uint64_t flip) __attribute__((weak));
extern int lift_tanda_hang_test_active(void) __attribute__((weak));
extern int lift_tanda_stop_requested(void) __attribute__((weak));
extern void lift_tanda_hang_park(void) __attribute__((weak));
void lift_render_set_flip_addr(uint64_t addr) { lift_mutex_lock(&g_render_lock); g_flip_addr=addr; lift_mutex_unlock(&g_render_lock); }

static void render_flip(int32_t buffer_index,int64_t flip_arg,uint64_t addr,int explicit_addr,uint64_t wait_generation) {
    if (lift_tanda_hang_test_active && lift_tanda_hang_park && lift_tanda_hang_test_active()) {
        lift_tanda_hang_park();
        if (lift_tanda_stop_requested && lift_tanda_stop_requested()) return;
    }
    LiftRenderSpan spans[LIFT_RENDER_MAX_SPANS];
    lift_mutex_lock(&g_render_lock);
#if defined(ME1_HOST_BENCH) && defined(ME1_JOBDUMP)
    if (g_guest && jobdump_selected(g_flips + 1)) jobdump_write(g_flips + 1, g_spans, g_span_count);
#endif
    if (g_stats && g_guest) {
        uint32_t pkts = 0, draws = 0, disp = 0;
        for (uint32_t i = 0; i < g_span_count; i++)
            count_pm4(g_guest, g_guest_size, g_spans[i].addr, g_spans[i].dwords, 0, &pkts, &draws, &disp);
        printf("RENDER_FLIP id=%llu buf=%d spans=%u pkts=%u draws=%u dispatches=%u\n", (unsigned long long)(g_flips + 1),
               (int)buffer_index, g_span_count, pkts, draws, disp);
    }
    LiftRenderJob job;
    job.flip_id = __atomic_add_fetch(&g_flips,1,__ATOMIC_RELAXED);
    job.incident_dialog = 0;
    job.buffer_index = buffer_index;
    job.flip_arg = flip_arg;
    job.buffer_addr = explicit_addr ? addr : g_flip_addr;
    g_flip_addr = 0;
    job.span_count = g_span_count;
    for(uint32_t i=0;i<g_span_count;i++) spans[i]=g_spans[i];
    job.spans = spans;
    job.guest = g_guest;
    job.guest_size = g_guest_size;
    job.wait_generation = wait_generation;   /* T4098: per-request, fixed at admission */
    LiftRenderSink sink=g_sink; void *user=g_sink_user;
    g_span_count=0; /* new submissions belong to the next activation */
    lift_mutex_unlock(&g_render_lock);
    lift_sync_assert_unlocked();
    job.incident_dialog = me1_ime_note_flip ? me1_ime_note_flip(job.flip_id) : 0;
    if (sink && job.guest) sink(&job,user);
    else if (job.incident_dialog)
        lift_incident_note(LIFT_IME_SINK, job.incident_dialog, job.flip_id, LIFT_SINK_NONE, 0);

}

void lift_render_flip(int32_t index,int64_t arg) { render_flip(index,arg,0,0,UINT64_MAX); }
void lift_render_flip_at(int32_t index,int64_t arg,uint64_t addr) { render_flip(index,arg,addr,1,UINT64_MAX); }
void lift_render_flip_at_gen(int32_t index,int64_t arg,uint64_t addr,uint64_t wait_generation) {
    render_flip(index,arg,addr,1,wait_generation);
}
