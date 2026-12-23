/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_SAVEDATA_PSF_H
#define LIFT_SAVEDATA_PSF_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Buffers returned by new/set are malloc-owned; caller frees. -1 malformed,
 * -2 allocation failure. No storage I/O: caller commits only successful results. */
int sd_psf_new(const char *slot,uint64_t blocks,uint8_t **out,size_t *size);
int sd_psf_validate(const uint8_t *data,size_t size);
int sd_psf_get(const uint8_t *data,size_t size,uint32_t type,void *out,size_t capacity,size_t *got,int64_t mtime);
int sd_psf_set(const uint8_t *data,size_t size,uint32_t type,const void *in,size_t capacity,uint8_t **out,size_t *length);
int sd_psf_search(const uint8_t*,size_t,uint64_t*,uint32_t*);
#ifdef __cplusplus
}
#endif
#endif
