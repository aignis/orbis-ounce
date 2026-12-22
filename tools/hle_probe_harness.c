/* Host harness for tools/audit_imports.py: calls hle_dispatch(argv[1]) with zeroed registers and prints
 * "PROBE <name> unimpl=<0|1> ret=0x..". unimpl=1 means no handler claimed the name (it reached
 * unimpl_import() in runtime/bare/libc_shims.c). One process per name: some handlers dereference
 * host pointers when given zeroed guest memory. */
#include <stdint.h>
#include <stdio.h>

uint8_t guest[96u * 1024u * 1024u];
uint64_t shim_fret_bits, shim_fret_set;
void me1_memcpy_note(uint64_t n) { (void)n; }
extern uint64_t hle_dispatch(const char *, const uint64_t *);
extern unsigned me1_unimpl_count;

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    uint64_t a[40] = {0};
    unsigned before = me1_unimpl_count;
    uint64_t r = hle_dispatch(argv[1], a);
    printf("PROBE %s unimpl=%d ret=0x%llx\n", argv[1], me1_unimpl_count != before, (unsigned long long)r);
    return 0;
}
