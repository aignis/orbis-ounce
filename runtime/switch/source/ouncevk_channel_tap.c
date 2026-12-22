// Copied from Jorsall1/LostOdysseyRecomp (branch switch2-ouncevk), LostOdysseyRecomp/os/switch/ouncevk_channel_tap.{c,h}.
// Original author: Jorsall1. License: GPL-3.0 (LostOdysseyRecomp). Used in me1-sw2 to log the GPU channel error type
// (info32) when OunceVK loses the device. T661: passive CPU snapshot reader,
// bounded fatal writer, imported-arena map; no stdio or fatal driver queries.
// os/switch/ouncevk_channel_tap.c: see ouncevk_channel_tap.h.
// A pass-through around libounce's nvIoctl. Only the channel error
// notification query is looked at; every request goes to the real nvIoctl
// unchanged, and one extra request (the channel's error info) is sent on the
// same nv session, once, after the first reported error.
#if defined(__SWITCH__)
#include "ouncevk_channel_tap.h"
#include <stdatomic.h>
#include "lift_session.h"
#include <string.h>

typedef uint32_t Result;
Result __real_nvIoctl(uint32_t fd, uint32_t request, void* argp);
Result __real_nvIoctl2(uint32_t fd, uint32_t request, void* argp, const void* in, size_t size);

enum {
    kGetErrorNotification = 0xc0104817u, // NvNotification, 16 bytes, read/write
    kGetErrorInfo = 0x80804816u,         // NvError, 128 bytes, read
};

typedef struct {
    uint64_t timestamp;
    uint32_t info32;
    uint16_t info16;
    uint16_t status;
} Notification;


static atomic_int g_claimed;
static atomic_int g_published;
static LoChannelError g_error;
static uint32_t g_trigger_source, g_trigger_rc;

const char* lo_ouncevk_channel_error_name(uint32_t info32)
{
    switch (info32) {
        case 8: return "FIFO idle timeout";
        case 13: return "GR exception / SW notify";
        case 24: return "GR semaphore timeout";
        case 25: return "GR illegal notify";
        case 31: return "MMU fault";
        case 32: return "PBDMA error";
        case 43: return "reset channel verify error";
        case 80: return "PBDMA pushbuffer CRC mismatch";
        default: return "unknown";
    }
}

static void Publish(uint32_t fd, Result rc, const Notification* n, uint32_t source, uint32_t trigger_rc)
{
    g_trigger_source=source; g_trigger_rc=trigger_rc;
    LoChannelError e;
    memset(&e, 0, sizeof(e));
    e.recorded = 1;
    e.fd = fd;
    e.notificationRc = rc;
    if (n) {
        e.timestamp = n->timestamp;
        e.info32 = n->info32;
        e.info16 = n->info16;
        e.status = n->status;
    }
    /* A failed health query does not establish that the channel is consultable. */
    e.errorInfoRc = n ? __real_nvIoctl(fd, kGetErrorInfo, e.errorInfo) : UINT32_MAX;
    g_error = e;
    atomic_store(&g_published, 1);
    /* Persist before returning to OunceVK; the fatal reader is CPU-only. */
    lo_ouncevk_channel_dump();

}

Result __wrap_nvIoctl(uint32_t fd, uint32_t request, void* argp)
{
    const Result rc = __real_nvIoctl(fd, request, argp);
    if (request == kGetErrorNotification && argp) {

        const Notification* n = (const Notification*)argp;
        // The driver treats a failed query or a non-zero status as an error.
        if ((rc != 0 || n->status != 0) && !atomic_exchange(&g_claimed,1))
            Publish(fd, rc, rc == 0 ? n : NULL, 1, rc);
    }
    return rc;
}

/* OunceVK 20261117.1 submit returns before completion health on Ioctl2 failure.
 * Query that exact still-open channel once at this boundary, before returning
 * to the driver. Direct __real calls bypass our interceptors. */
Result __wrap_nvIoctl2(uint32_t fd, uint32_t request, void* argp, const void* in, size_t size)
{
    const Result rc=__real_nvIoctl2(fd,request,argp,in,size);
    if(request==0xc018481bu && rc && !atomic_exchange(&g_claimed,1)) {
        Notification n={0};
        Result health_rc=__real_nvIoctl(fd,kGetErrorNotification,&n);
        Publish(fd,health_rc,health_rc==0?&n:NULL,2,rc);
    }
    return rc;
}

int lo_ouncevk_channel_error(LoChannelError* out)
{
    if (!atomic_load(&g_published)) {
        if (out) memset(out, 0, sizeof(*out));
        return 0;
    }
    if (out) *out = g_error;
    return 1;
}
/* T661: only CPU data below. Never query a channel from the fatal consumer. */
typedef struct { uint64_t host, size, buffer; } Range;
static Range ranges[8];
static atomic_flag map_busy = ATOMIC_FLAG_INIT;
static atomic_uint map_losses;
static atomic_int dumped;
void lo_ouncevk_channel_range(uint64_t host, uint64_t size, uint64_t buffer, int live) {
    if (atomic_flag_test_and_set_explicit(&map_busy, memory_order_acquire)) {
        atomic_fetch_add(&map_losses, 1); return;
    }
    unsigned i;
    for (i=0;i<8;i++) if (ranges[i].buffer==buffer) break;
    if(i==8 && live) for(i=0;i<8;i++) if(!ranges[i].buffer) break;
    if (i<8) ranges[i]=(Range){live?host:0,live?size:0,live?buffer:0};
    else atomic_fetch_add(&map_losses,1);
    atomic_flag_clear_explicit(&map_busy,memory_order_release);
}
void lo_ouncevk_channel_dump(void) {
    /* Reentrant/in-flight capture must not consume the one-shot persistence. */
    if(atomic_load(&g_claimed) && !atomic_load(&g_published)) return;
    if (atomic_exchange(&dumped,1)) return;
    char text[4096]; unsigned n=0;
    /* No stdio/heap, fixed bounds, decimal integers, sanitized identity. */
#define S(x) do { const char *q=(x); while (*q && n<sizeof(text)) text[n++]=*q++; } while(0)
#define U(x) do { uint64_t v=(uint64_t)(x); char b[20]; unsigned k=0; do {b[k++]=(char)('0'+v%10);v/=10;}while(v); while(k && n<sizeof(text))text[n++]=b[--k]; } while(0)
    S("T661_CHANNEL schema=1 source=channel_boundary_capture build=");
    const char *id=lift_session_build(); if(id) {for(unsigned i=0;i<32 && id[i];i++){char c=id[i];text[n++]=(c>='0'&&c<='9')||(c>='a'&&c<='f')?c:'_';}} else S("unavailable");
    S(" run="); id=lift_session_run(); if(id) {for(unsigned i=0;i<32 && id[i];i++){char c=id[i];text[n++]=(c>='0'&&c<='9')||(c>='a'&&c<='f')?c:'_';}} else S("unavailable");
    LoChannelError e; int seen=lo_ouncevk_channel_error(&e);
    S(" captured=");U(seen);S(" class_available=");U(seen && e.notificationRc==0 && e.status!=0);
    S(" address_available=0 address_reason=raw_layout_unverified raw_schema=1 raw_bytes=128 raw_source=nvIoctl_0x80804816 raw_driver_version=unknown");
    if(seen) {
        S(" trigger_source=");U(g_trigger_source);S(" trigger_rc=");U(g_trigger_rc);
        S(" fd=");U(e.fd);S(" notification_rc=");U(e.notificationRc);
        if(!e.notificationRc){S(" info32=");U(e.info32);S(" class=");S(e.status?lo_ouncevk_channel_error_name(e.info32):"unavailable_healthy_notification");S(" info16=");U(e.info16);S(" status=");U(e.status);S(" timestamp=");U(e.timestamp);}
        S(" raw_rc=");U(e.errorInfoRc);S(" raw_valid=");U(e.errorInfoRc==0);
        if(!e.errorInfoRc){S(" raw_words_u32=");for(unsigned i=0;i<32;i++){if(i)S(",");U(e.errorInfo[i]);}}
    } else S(" reason=no_completed_driver_error_query");
    S("\nT661_MAP scope=T351_imported_arena_only address_space=host_cpu gpu_va_available=0 provenance=T351_Create_success map_losses=");U(atomic_load(&map_losses));
    if(!atomic_flag_test_and_set_explicit(&map_busy,memory_order_acquire)) {
        S(" snapshot=1\n");
        for(unsigned i=0;i<8;i++)if(ranges[i].buffer){S("T661_RANGE host_begin=");U(ranges[i].host);S(" bytes=");U(ranges[i].size);S(" vk_buffer=");U(ranges[i].buffer);S("\n");}
        atomic_flag_clear_explicit(&map_busy,memory_order_release);
    } else S(" snapshot=0 reason=producer_busy\n");
    (void)lift_session_fatal_write(text,n);
#undef S
#undef U
}

#endif

/* build marker: changes the ELF build-id (check_nro flags a random build-id word as an MRS/MSR). */
const char lo_ouncevk_tap_build[] = "me1-sw2 T661 passive tap 1";
