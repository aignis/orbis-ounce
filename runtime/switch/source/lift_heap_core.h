/* SPDX-License-Identifier: MIT
 *
 * Guest heap allocator with reuse (boundary tags, split + coalesce, segregated free lists), independent of the
 * platform: it only needs a flat byte window `mem` where guest address A is mem[A]. Used by lift_heap.c to serve
 * the malloc family of the lifted guest in front of runtime/bare's bump+first-fit allocator (which never splits
 * or coalesces, see PROGRESS.md "Heap del guest"). Callers serialize each instance; lift_heap.c owns its LiftMutex.
 *
 * Layout: blocks are 16-byte aligned with a 16-byte header {size|flags, prev_size}; the user pointer is
 * block + 16. Blocks tile [base, top) with no gaps; [top, end) is untouched. Invariant: no free block is
 * adjacent to top (freeing it lowers top) and no two free blocks are adjacent.
 */
#ifndef LIFT_HEAP_CORE_H
#define LIFT_HEAP_CORE_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LIFT_HEAP_BINS 112

typedef struct {
    uint8_t *mem;
    uint64_t base, end, top;
    uint32_t bins[LIFT_HEAP_BINS];       /* heads: ((block - base) >> 4) + 1, 0 = empty */
    uint64_t live_bytes, live_blocks;    /* user-visible (block sizes minus headers) */
    uint64_t free_bytes, free_blocks;    /* in the free lists */
    uint64_t peak_top, n_alloc, n_free, n_bad_free, n_fail;
} LiftHeap;

void lift_heap_init(LiftHeap *h, uint8_t *mem, uint64_t base, uint64_t end);
/* All return a guest address (0 = failure / not a block of this heap). */
uint64_t lift_heap_malloc(LiftHeap *h, uint64_t n);
uint64_t lift_heap_calloc(LiftHeap *h, uint64_t count, uint64_t size);
uint64_t lift_heap_memalign(LiftHeap *h, uint64_t align, uint64_t n);
uint64_t lift_heap_realloc(LiftHeap *h, uint64_t p, uint64_t n);   /* p == 0: malloc; fails leave p alone */
int lift_heap_free(LiftHeap *h, uint64_t p);                       /* 1 = freed, 0 = ignored (not ours / double) */
uint64_t lift_heap_usable_size(const LiftHeap *h, uint64_t p);     /* 0 if not a live block */
/* Consistency walk for tests: returns 0 if every invariant holds, else a non-zero code. */
int lift_heap_check(const LiftHeap *h);

#ifdef __cplusplus
}
#endif
#endif
