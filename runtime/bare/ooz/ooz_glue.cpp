// HLE replacement for the game's OodleLZ_Decompress (P-D37), built on ooz (GPL-3.0).
// The lifted guest decoder (_fn_0x43e70) fails on valid data (Core.xxx block 0 decodes
// with ooz on the host), so the runtime routes that function here instead.
//
// Single translation unit: kraken.cpp is included so its helpers stay internal.
#include "kraken.cpp"

// LZNA and Bitknit are not used by the Legendary Edition packages; fail cleanly.
int LZNA_DecodeQuantum(byte *, byte *, byte *, const byte *, const byte *, struct LznaState *) { return -1; }
void LZNA_InitLookup(LznaState *) {}
void BitknitState_Init(BitknitState *) {}
size_t Bitknit_Decode(const byte *, const byte *, byte *, byte *, byte *, BitknitState *) { return (size_t)-1; }

#if defined(__aarch64__) && !defined(OOZ_HOST)
// Fixed pool: one decoder (~0x6C000 B scratch) per concurrent caller.
#define OOZ_SLOTS 8
#define OOZ_SLOT_BYTES 0x70000
static unsigned char ooz_pool[OOZ_SLOTS][OOZ_SLOT_BYTES] __attribute__((aligned(64)));
static volatile unsigned char ooz_used[OOZ_SLOTS];
extern "C" void *ooz_malloc(size_t n) {
    if (n > OOZ_SLOT_BYTES) return 0;
    for (int i = 0; i < OOZ_SLOTS; i++)
        if (!__atomic_test_and_set((void *)&ooz_used[i], __ATOMIC_ACQUIRE)) return ooz_pool[i];
    return 0;
}
extern "C" void ooz_free(void *p) {
    for (int i = 0; i < OOZ_SLOTS; i++)
        if (p == ooz_pool[i]) { __atomic_clear((void *)&ooz_used[i], __ATOMIC_RELEASE); return; }
}
#endif

// Returns the number of bytes written (== dst_len) or 0 on failure (OODLELZ_FAILED).
// Unlike Kraken_Decompress it tolerates trailing source bytes, like OodleLZ_Decompress.
// ooz may write up to SAFE_SPACE (64) bytes past dst_end: those are saved and restored.
extern "C" long long me1_ooz_decompress(const unsigned char *src, size_t src_len,
                                        unsigned char *dst, size_t dst_len) {
    if (!src || !dst || dst_len == 0) return 0;
    KrakenDecoder *dec = Kraken_Create();
    if (!dec) return 0;
    unsigned char tail[64];
    memcpy(tail, dst + dst_len, sizeof tail);
    size_t offset = 0, left = dst_len;
    long long ret = 0;
    while (left != 0) {
        if (!Kraken_DecodeStep(dec, dst, (int)offset, left, src, src_len)) goto done;
        if (dec->src_used == 0) goto done;
        src += dec->src_used;
        src_len -= dec->src_used;
        left -= dec->dst_used;
        offset += dec->dst_used;
    }
    ret = (long long)offset;
done:
    memcpy(dst + dst_len, tail, sizeof tail);
    Kraken_Destroy(dec);
    return ret;
}
