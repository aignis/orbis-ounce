// Copied from Jorsall1/LostOdysseyRecomp (branch switch2-ouncevk), LostOdysseyRecomp/os/switch/ouncevk_channel_tap.{c,h}.
// Original author: Jorsall1. License: GPL-3.0 (LostOdysseyRecomp). Used in me1-sw2 to log the GPU channel error type
// (info32) when OunceVK loses the device. Local change: the __SWITCH2__ guard is dropped (only __SWITCH__ is required).
// os/switch/ouncevk_channel_tap.h
// Switch 2 only. Records the GPU channel's error notification the first time
// OunceVK's channel health check (nvIoctl 0xc0104817) reports an error, plus
// the channel's error info (nvIoctl 0x80804816). The driver keeps only the
// notification's status word and drops the error type (info32: 8 idle
// timeout, 13 GR exception, 31 MMU fault, 32 PBDMA error, ...); this keeps it.
// Wired in with -Wl,--wrap=nvIoctl (LostOdysseyRecomp/CMakeLists.txt).
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct LoChannelError {
    int32_t recorded;           // 0: no error seen yet
    uint32_t fd;                // channel fd the driver queried
    uint32_t notificationRc;    // nvIoctl result of the health query
    uint64_t timestamp;         // notification timestamp (GPU time)
    uint32_t info32;            // error type (NvNotificationType)
    uint16_t info16;
    uint16_t status;            // 0xffff after an error
    uint32_t errorInfoRc;       // nvIoctl result of the error info query
    uint32_t errorInfo[32];     // NvError: type + 31 words
} LoChannelError;
// Copies only already captured CPU data; never calls the driver.
int lo_ouncevk_channel_error(LoChannelError* out);
void lo_ouncevk_channel_dump(void);
void lo_ouncevk_channel_range(uint64_t host, uint64_t size, uint64_t buffer, int live);
// Readable name of info32.
const char* lo_ouncevk_channel_error_name(uint32_t info32);
#ifdef __cplusplus
}
#endif
