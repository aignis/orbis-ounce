/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_SAVEDATA_H
#define LIFT_SAVEDATA_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Called before legacy shim dispatch. a[5]=RDI, a[4]=RSI, a[3]=RDX,
 * a[2]=RCX, a[10]=R8, a[11]=R9. Returns 1 if handled, 0 to retain 122.
 * Guest pointers are offsets into guest, never host pointers. */
int lift_savedata_hle(const char *name,const uint64_t *a,uint8_t *guest,uint64_t size,uint64_t *result);
/* PC only: set storage root while unmounted, before Initialize; NULL invalid.
 * Switch default sdmc:/me1/savedata; PC requires explicit temporary directory.
 * Serialized with dispatch; -1 on invalid argument or live mount/handles. */
int lift_savedata_set_root(const char *root);
/* PC asset root for /app0; Switch defaults to sdmc:/me1/ME1. Configure before init. */
int lift_savedata_set_app_root(const char *root);
/* Explicit headless/UI response. Returns -1 if invalid state/selection; a dialog
 * result acknowledges selection, never promises that guest save I/O succeeded.
 * LIST validates an existing slot for LOAD/DELETE; SAVE may choose a new slot
 * only when Open supplied newItem. Without a response, status stays RUNNING.
 * button 1 = OK/YES, 2 = NO; canceled != 0 returns USER_CANCELED. */
int lift_savedata_dialog_respond(uint32_t button,const char *slot,int canceled);
void lift_savedata_activity(uint64_t *search_seq,uint64_t *mount_seq,uint64_t *read_seq);
#ifdef __cplusplus
}
#endif
#endif
