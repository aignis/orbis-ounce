/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <gcov.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "lift_session.h"
#include "o2o_config.h"

extern const struct gcov_info *const __gcov_info_start[];
extern const struct gcov_info *const __gcov_info_end[];

__attribute__((weak)) extern void lift_session_log_line(const char *line);

/* Override libgcov's indirect-call profiler: devkitA64 libgcov.a is built with
 * -mtp=el0 (mrs tpidr_el0), which violates Horizon OS -mtp=soft ABI and fails
 * check_nro sysregs. Compiling this TLS stub with -mtp=soft keeps TLS safe. */
struct gcov_indirect_call_info {
    void *callee;
    void *counters;
};
__thread struct gcov_indirect_call_info __gcov_indirect_call;

void __gcov_indirect_call_profiler_v4(long long value, void *cur_func) {
    (void)value;
    (void)cur_func;
    __gcov_indirect_call.callee = NULL;
}

void __gcov_indirect_call_profiler_v4_atomic(long long value, void *cur_func) {
    (void)value;
    (void)cur_func;
    __gcov_indirect_call.callee = NULL;
}

#define PGO_BUF_SIZE (64u * 1024u)

typedef struct {
    int fd;
    int err;
    size_t pos;
    unsigned long long total_bytes;
    unsigned char buf[PGO_BUF_SIZE];
} PgoStreamCtx;

static PgoStreamCtx g_pgo_ctx;
static unsigned g_pgo_dumped;

static void pgo_flush(PgoStreamCtx *ctx) {
    if (ctx->err || ctx->fd < 0 || ctx->pos == 0) {
        ctx->pos = 0;
        return;
    }
    size_t off = 0;
    while (off < ctx->pos) {
        ssize_t w = write(ctx->fd, ctx->buf + off, ctx->pos - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            ctx->err = errno ? errno : EIO;
            break;
        }
        if (w == 0) {
            ctx->err = EIO;
            break;
        }
        off += (size_t)w;
        ctx->total_bytes += (unsigned long long)w;
    }
    ctx->pos = 0;
}

static void pgo_dump_fn(const void *data, unsigned length, void *arg) {
    PgoStreamCtx *ctx = (PgoStreamCtx *)arg;
    if (ctx->err || !data || length == 0) return;
    const unsigned char *p = (const unsigned char *)data;
    unsigned rem = length;
    while (rem > 0 && !ctx->err) {
        size_t space = PGO_BUF_SIZE - ctx->pos;
        if (space == 0) {
            pgo_flush(ctx);
            space = PGO_BUF_SIZE;
        }
        size_t chunk = rem < space ? rem : space;
        memcpy(ctx->buf + ctx->pos, p, chunk);
        ctx->pos += chunk;
        p += chunk;
        rem -= (unsigned)chunk;
    }
}

static void pgo_filename_fn(const char *filename, void *arg) {
    __gcov_filename_to_gcfn(filename, pgo_dump_fn, arg);
}

static void *pgo_allocate_fn(unsigned length, void *arg) {
    (void)arg;
    return malloc(length);
}

void lift_pgo_dump(void) {
    if (__atomic_exchange_n(&g_pgo_dumped, 1u, __ATOMIC_ACQ_REL)) return;

    char final_path[512];
    if (!lift_session_path(final_path, sizeof final_path, "pgo.gcda.stream")) {
        snprintf(final_path, sizeof final_path, O2O_DATA_ROOT "pgo.gcda.stream");
    }
    char tmp_path[520];
    snprintf(tmp_path, sizeof tmp_path, "%s.tmp", final_path);

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int open_err = fd < 0 ? (errno ? errno : EIO) : 0;
    unsigned long info_count = 0;

    memset(&g_pgo_ctx, 0, sizeof g_pgo_ctx);
    g_pgo_ctx.fd = fd;
    g_pgo_ctx.err = open_err;

    if (fd >= 0) {
        for (const struct gcov_info *const *info = __gcov_info_start;
             info < __gcov_info_end; ++info) {
            if (!*info) continue;
            __gcov_info_to_gcda(*info, pgo_filename_fn, pgo_dump_fn, pgo_allocate_fn, &g_pgo_ctx);
            ++info_count;
            if (g_pgo_ctx.err) break;
        }
        pgo_flush(&g_pgo_ctx);
        if (!g_pgo_ctx.err && fsync(fd) != 0) {
            g_pgo_ctx.err = errno ? errno : EIO;
        }
        if (close(fd) != 0 && !g_pgo_ctx.err) {
            g_pgo_ctx.err = errno ? errno : EIO;
        }
        if (!g_pgo_ctx.err) {
            (void)unlink(final_path);
            if (rename(tmp_path, final_path) != 0) {
                g_pgo_ctx.err = errno ? errno : EIO;
            }
        }
    }

    if (lift_session_log_line) {
        char line[768];
        snprintf(line, sizeof line,
                 "PGO_DUMP path=%s infos=%lu bytes=%llu rc=%d errno=%d",
                 final_path, info_count, g_pgo_ctx.total_bytes,
                 g_pgo_ctx.err ? -1 : 0, g_pgo_ctx.err);
        lift_session_log_line(line);
    }
}
