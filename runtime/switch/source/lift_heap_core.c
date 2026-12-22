/* SPDX-License-Identifier: MIT -- see lift_heap_core.h. */
#include "lift_heap_core.h"
#include <string.h>

#define HDR 16u
#define MIN_BLOCK 32u
#define F_INUSE 1ull
#define F_PREV 2ull           /* previous block (below) is in use */
#define SZ(x) ((x) & ~15ull)

typedef struct { uint64_t size, prev_size; } Hdr;
typedef struct { uint32_t next, prev; } Links;    /* in the payload of free blocks */

static Hdr *H(const LiftHeap *h, uint64_t blk) { return (Hdr *)(void *)(h->mem + blk); }
static Links *L(const LiftHeap *h, uint64_t blk) { return (Links *)(void *)(h->mem + blk + HDR); }
static uint32_t enc(const LiftHeap *h, uint64_t blk) { return (uint32_t)(((blk - h->base) >> 4) + 1u); }
static uint64_t dec(const LiftHeap *h, uint32_t v) { return h->base + ((uint64_t)(v - 1u) << 4); }

static unsigned floor_log2(uint64_t v) { unsigned r = 0; while (v >>= 1) r++; return r; }
static unsigned bin_of(uint64_t size) {            /* size: multiple of 16, >= 32 */
    if (size < 1024) return (unsigned)(size >> 4);                 /* 2..63: exact sizes */
    unsigned l = floor_log2(size);                                 /* >= 10 */
    unsigned b = 64u + (l - 10u) * 2u + (unsigned)((size >> (l - 1u)) & 1u);
    return b >= LIFT_HEAP_BINS ? LIFT_HEAP_BINS - 1u : b;
}

void lift_heap_init(LiftHeap *h, uint8_t *mem, uint64_t base, uint64_t end) {
    memset(h, 0, sizeof *h);
    h->mem = mem;
    h->base = (base + 15u) & ~15ull;
    h->end = end & ~15ull;
    h->top = h->base;
    h->peak_top = h->top;
}

static void bin_insert(LiftHeap *h, uint64_t blk, uint64_t size) {
    unsigned b = bin_of(size);
    Links *l = L(h, blk);
    l->prev = 0;
    l->next = h->bins[b];
    if (h->bins[b]) L(h, dec(h, h->bins[b]))->prev = enc(h, blk);
    h->bins[b] = enc(h, blk);
    h->free_bytes += size;
    h->free_blocks++;
}
static void bin_remove(LiftHeap *h, uint64_t blk, uint64_t size) {
    unsigned b = bin_of(size);
    Links *l = L(h, blk);
    if (l->prev) L(h, dec(h, l->prev))->next = l->next; else h->bins[b] = l->next;
    if (l->next) L(h, dec(h, l->next))->prev = l->prev;
    h->free_bytes -= size;
    h->free_blocks--;
}

/* Tell the block above `blk` whether `blk` (size `size`) is in use. Blocks at/after top have no neighbour. */
static void set_next_prev(LiftHeap *h, uint64_t blk, uint64_t size, int inuse) {
    uint64_t nb = blk + size;
    if (nb >= h->top) return;
    Hdr *n = H(h, nb);
    if (inuse) n->size |= F_PREV;
    else { n->size &= ~F_PREV; n->prev_size = size; }
}

/* `blk` is a block (header written, F_INUSE set, flags valid) that stops being used: merge with free neighbours
 * and put it in a bin, or give it back to top. Does not touch live_* counters. */
static void release_block(LiftHeap *h, uint64_t blk) {
    Hdr *hd = H(h, blk);
    uint64_t size = SZ(hd->size);
    uint64_t flags_prev = hd->size & F_PREV;
    if (!flags_prev) {                                   /* previous block is free: absorb it */
        uint64_t pv = blk - hd->prev_size;
        uint64_t psz = SZ(H(h, pv)->size);
        bin_remove(h, pv, psz);
        blk = pv; size += psz; flags_prev = F_PREV;      /* a free block never follows another free one */
    }
    uint64_t nb = blk + size;
    if (nb == h->top) { h->top = blk; return; }          /* back to the wilderness */
    Hdr *n = H(h, nb);
    if (!(n->size & F_INUSE)) {                          /* next block is free: absorb it */
        uint64_t nsz = SZ(n->size);
        bin_remove(h, nb, nsz);
        size += nsz;
        nb = blk + size;
        if (nb == h->top) { h->top = blk; return; }
    }
    Hdr *nh = H(h, nb);
    nh->size &= ~F_PREV;
    nh->prev_size = size;
    H(h, blk)->size = size | flags_prev;                 /* free: F_INUSE clear */
    bin_insert(h, blk, size);
}

/* Shrink the in-use block `blk` (current size `size`) to `need`, releasing the tail when it is worth a block. */
static void trim_block(LiftHeap *h, uint64_t blk, uint64_t size, uint64_t need) {
    if (size - need < MIN_BLOCK) return;
    Hdr *hd = H(h, blk);
    hd->size = need | (hd->size & (F_INUSE | F_PREV));
    uint64_t tail = blk + need;
    H(h, tail)->size = (size - need) | F_INUSE | F_PREV;
    release_block(h, tail);
}

static uint64_t take_free(LiftHeap *h, uint64_t blk, uint64_t need) {
    Hdr *hd = H(h, blk);
    uint64_t size = SZ(hd->size);
    bin_remove(h, blk, size);
    hd->size = size | F_INUSE | (hd->size & F_PREV);
    set_next_prev(h, blk, size, 1);
    trim_block(h, blk, size, need);
    return blk;
}

static uint64_t alloc_block(LiftHeap *h, uint64_t need) {
    for (unsigned b = bin_of(need); b < LIFT_HEAP_BINS; b++) {
        uint32_t v = h->bins[b];
        if (!v) continue;
        if (b < 64u) return take_free(h, dec(h, v), need);          /* exact bins: every block fits */
        uint64_t best = 0, bsz = ~0ull;
        for (unsigned k = 0; v && k < 64u; k++, v = L(h, dec(h, v))->next) {
            uint64_t bl = dec(h, v), sz = SZ(H(h, bl)->size);
            if (sz >= need && sz < bsz) { best = bl; bsz = sz; if (sz == need) break; }
        }
        if (best) return take_free(h, best, need);
    }
    if (need > h->end - h->top) return 0;                              /* no fit and no room: out of heap */
    uint64_t blk = h->top;
    Hdr *hd = H(h, blk);
    hd->size = need | F_INUSE | F_PREV;                                /* the block below top is always in use */
    hd->prev_size = 0;
    h->top += need;
    if (h->top > h->peak_top) h->peak_top = h->top;
    return blk;
}

static int need_of(const LiftHeap *h, uint64_t n, uint64_t *need) {
    if (n > h->end - h->base) return 0;
    uint64_t v = (n + HDR + 15u) & ~15ull;
    *need = v < MIN_BLOCK ? MIN_BLOCK : v;
    return 1;
}

uint64_t lift_heap_malloc(LiftHeap *h, uint64_t n) {
    uint64_t need;
    if (n == 0) n = 1;
    if (!need_of(h, n, &need)) { h->n_fail++; return 0; }
    uint64_t blk = alloc_block(h, need);
    if (!blk) { h->n_fail++; return 0; }
    h->live_bytes += SZ(H(h, blk)->size) - HDR;
    h->live_blocks++;
    h->n_alloc++;
    return blk + HDR;
}

uint64_t lift_heap_calloc(LiftHeap *h, uint64_t count, uint64_t size) {
    if (count && size > (h->end - h->base) / count) { h->n_fail++; return 0; }
    uint64_t total = count * size;
    uint64_t p = lift_heap_malloc(h, total);
    if (p) memset(h->mem + p, 0, total ? total : 1);
    return p;
}

static int valid_block(const LiftHeap *h, uint64_t p) {
    if (p < h->base + HDR || p >= h->top || (p & 15u)) return 0;
    return (H(h, p - HDR)->size & F_INUSE) != 0;
}

int lift_heap_free(LiftHeap *h, uint64_t p) {
    if (!valid_block(h, p)) { h->n_bad_free++; return 0; }
    uint64_t blk = p - HDR;
    uint64_t size = SZ(H(h, blk)->size);
    h->live_bytes -= size - HDR;
    h->live_blocks--;
    h->n_free++;
    /* Keep the size and predecessor flag intact here: release_block() needs both
     * to find and coalesce neighbours.  It writes the resulting free header. */
    H(h, blk)->size &= ~F_INUSE;
    release_block(h, blk);
    return 1;
}

uint64_t lift_heap_usable_size(const LiftHeap *h, uint64_t p) {
    return valid_block(h, p) ? SZ(H(h, p - HDR)->size) - HDR : 0;
}

uint64_t lift_heap_memalign(LiftHeap *h, uint64_t align, uint64_t n) {
    if (align <= 16 || (align & (align - 1))) return lift_heap_malloc(h, n);   /* bare: bad alignment -> 16 */
    if (n == 0) n = 1;
    if (n > h->end - h->base || align > h->end - h->base) { h->n_fail++; return 0; }
    uint64_t raw = lift_heap_malloc(h, n + align + MIN_BLOCK);
    if (!raw) return 0;
    uint64_t blk = raw - HDR, size = SZ(H(h, blk)->size);
    if (raw % align) {
        uint64_t aligned = (raw + MIN_BLOCK + align - 1) & ~(align - 1);       /* gap >= 32: a block of its own */
        uint64_t gap = aligned - raw;
        uint64_t ablk = aligned - HDR;
        Hdr *gh = H(h, blk);
        uint64_t prevflag = gh->size & F_PREV;
        gh->size = gap | F_INUSE | prevflag;
        H(h, ablk)->size = (size - gap) | F_INUSE | F_PREV;
        h->live_bytes -= size - HDR;                                           /* re-count below */
        release_block(h, blk);
        blk = ablk; size -= gap;
        h->live_bytes += size - HDR;
    }
    uint64_t need;
    need_of(h, n, &need);
    if (size > need) {
        uint64_t before = SZ(H(h, blk)->size);
        trim_block(h, blk, size, need);
        h->live_bytes -= before - SZ(H(h, blk)->size);
    }
    return blk + HDR;
}

uint64_t lift_heap_realloc(LiftHeap *h, uint64_t p, uint64_t n) {
    if (!p) return lift_heap_malloc(h, n);
    if (!valid_block(h, p)) { h->n_bad_free++; return 0; }
    uint64_t blk = p - HDR, size = SZ(H(h, blk)->size), need;
    if (n == 0) return p;                                  /* bare: shrink to nothing keeps the block */
    if (!need_of(h, n, &need)) { h->n_fail++; return 0; }
    if (need <= size) {                                    /* fits: give back a worthwhile tail */
        trim_block(h, blk, size, need);
        h->live_bytes -= size - SZ(H(h, blk)->size);
        return p;
    }
    uint64_t nb = blk + size;
    if (nb == h->top && need - size <= h->end - h->top) {  /* grow into the wilderness */
        H(h, blk)->size = need | (H(h, blk)->size & (F_INUSE | F_PREV));
        h->top = blk + need;
        if (h->top > h->peak_top) h->peak_top = h->top;
        h->live_bytes += need - size;
        return p;
    }
    if (nb < h->top && !(H(h, nb)->size & F_INUSE) && size + SZ(H(h, nb)->size) >= need) {
        uint64_t nsz = SZ(H(h, nb)->size);                 /* absorb the free block above, then trim */
        bin_remove(h, nb, nsz);
        H(h, blk)->size = (size + nsz) | (H(h, blk)->size & (F_INUSE | F_PREV));
        set_next_prev(h, blk, size + nsz, 1);
        h->live_bytes += nsz;
        uint64_t total = size + nsz;
        trim_block(h, blk, total, need);
        h->live_bytes -= total - SZ(H(h, blk)->size);
        return p;
    }
    uint64_t np = lift_heap_malloc(h, n);
    if (!np) return 0;
    memcpy(h->mem + np, h->mem + p, size - HDR < n ? size - HDR : n);
    lift_heap_free(h, p);
    return np;
}

int lift_heap_check(const LiftHeap *h) {
    uint64_t b = h->base, prev_inuse = 1, prev_size = 0, free_bytes = 0, free_blocks = 0, live = 0, live_blocks = 0;
    int prev_free = 0;
    while (b < h->top) {
        const Hdr *hd = H(h, b);
        uint64_t sz = SZ(hd->size);
        if (sz < MIN_BLOCK || b + sz > h->top) return 1;
        if (((hd->size & F_PREV) != 0) != (prev_inuse != 0)) return 2;
        int inuse = (hd->size & F_INUSE) != 0;
        if (!prev_inuse && hd->prev_size != prev_size) return 3;
        if (!inuse) {
            if (prev_free) return 4;                                    /* two adjacent free blocks */
            if (b + sz == h->top) return 5;                             /* free block touching top */
            free_bytes += sz; free_blocks++;
        } else { live += sz - HDR; live_blocks++; }
        prev_free = !inuse; prev_inuse = inuse; prev_size = sz;
        b += sz;
    }
    if (b != h->top) return 6;
    if (free_bytes != h->free_bytes || free_blocks != h->free_blocks) return 7;
    if (live != h->live_bytes || live_blocks != h->live_blocks) return 8;
    uint64_t listed = 0;
    for (unsigned i = 0; i < LIFT_HEAP_BINS; i++) {
        uint32_t v = h->bins[i], pv = 0;
        while (v) {
            uint64_t bl = dec(h, v);
            if (bl < h->base || bl >= h->top || (H(h, bl)->size & F_INUSE)) return 9;
            if (bin_of(SZ(H(h, bl)->size)) != i) return 10;
            if (L(h, bl)->prev != pv) return 11;
            listed++; pv = v; v = L(h, bl)->next;
        }
    }
    if (listed != free_blocks) return 12;
    return 0;
}
