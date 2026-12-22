/* gcn_probe - minimal C harness for the GCN shader recompiler.
 *
 * Validates that a GCN (PS4 Liverpool) shader turns into SPIR-V on this toolchain, which is
 * the piece needed for a Vulkan backend (OunceVK on Switch 2). Compiles a tiny compute
 * shader first; with -f <file> it instead reads a raw shader blob dumped from the game.
 *
 * Build (from the gcn-recompiler source tree):
 *   clang -O2 -I include tools/gcn_probe.c build-me1/gcn_recompiler.lib -o gcn_probe.exe
 *
 * Usage:
 *   gcn_probe                 # built-in compute shader, writes out.spv
 *   gcn_probe -f blob.bin [-stage cs|ps|vs] [-addr 0x1000]
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gcn_recompiler.h"

static const uint8_t *g_mem;  static size_t g_mem_size;  static uint64_t g_mem_base;
static bool mem_read(void *ctx, uint64_t addr, void *dst, uint64_t size) {
    (void)ctx;
    if (addr < g_mem_base) return false;
    uint64_t off = addr - g_mem_base;
    if (off + size > g_mem_size) return false;
    memcpy(dst, g_mem + off, (size_t)size);
    return true;
}


/* v_lshlrev_b32 v1, 2, v0 ; buffer_store_dword v0, v1, s[0:3], 0 offen ; s_endpgm */
static const uint32_t k_cs[] = {
    0x34020082u,
    0xE0701000u, 0x80000001u,
    0xBF810000u,
};

static int write_spirv(const char *path, const uint32_t *words, size_t count) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        printf("cannot open %s for writing\n", path);
        return 1;
    }
    size_t n = fwrite(words, sizeof(uint32_t), count, f);
    fclose(f);
    printf("wrote %s (%zu words, %zu bytes)\n", path, n, n * sizeof(uint32_t));
    return n == count ? 0 : 1;
}

int main(int argc, char **argv) {
    const uint32_t *code = k_cs;
    size_t code_words = sizeof(k_cs) / sizeof(k_cs[0]);
    uint32_t *owned = NULL;
    const char *out_path = "out.spv";
    const char *blob_path = NULL;
    gcn_hw_stage hw = GCN_HW_CS;
    gcn_sw_stage sw = GCN_SW_COMPUTE;
    uint64_t code_addr = 0x1000;
    int ps_flags = 0;
    int mem_mode = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") && i + 1 < argc) {
            blob_path = argv[++i];
        } else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            out_path = argv[++i];
        } else if (!strcmp(argv[i], "-addr") && i + 1 < argc) {
            code_addr = strtoull(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "-mem")) {
            mem_mode = 1;
        } else if (!strcmp(argv[i], "-psflags")) {
            ps_flags = 1;
        } else if (!strcmp(argv[i], "-stage") && i + 1 < argc) {
            const char *s = argv[++i];
            if (!strcmp(s, "ps")) { hw = GCN_HW_PS; sw = GCN_SW_FRAGMENT; }
            else if (!strcmp(s, "vs")) { hw = GCN_HW_VS; sw = GCN_SW_VERTEX; }
            else { hw = GCN_HW_CS; sw = GCN_SW_COMPUTE; }
        }
    }

    if (blob_path) {
        FILE *f = fopen(blob_path, "rb");
        if (!f) {
            printf("cannot open %s\n", blob_path);
            return 2;
        }
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size <= 0 || size % 4) {
            printf("bad blob size %ld (must be a multiple of 4)\n", size);
            fclose(f);
            return 2;
        }
        owned = malloc((size_t)size);
        if (!owned || fread(owned, 1, (size_t)size, f) != (size_t)size) {
            printf("cannot read %s\n", blob_path);
            fclose(f);
            return 2;
        }
        fclose(f);
        code = owned;
        code_words = (size_t)size / 4;
    }

    gcn_runtime_info rt;
    gcn_compile_desc d;
    gcn_shader *sh = NULL;
    char err[512];
    memset(&rt, 0, sizeof(rt));
    memset(&d, 0, sizeof(d));
    rt.hw_stage = hw;
    rt.sw_stage = sw;
    rt.num_allocated_vgprs = hw == GCN_HW_CS ? 4 : 8;
    rt.num_user_data = 4;
    if (hw == GCN_HW_CS) {
        rt.cs.workgroup_size[0] = 64;
        rt.cs.workgroup_size[1] = rt.cs.workgroup_size[2] = 1;
    }
    d.hw_stage = hw;
    d.sw_stage = sw;
    d.code = code;
    d.code_size = code_words * 4;
    d.code_addr = code_addr;
    d.user_data[0] = 0x600000;
    d.user_data[2] = 4096;
    d.user_data[3] = 4 | (5 << 3) | (6 << 6) | (7 << 9) | (4 << 12) | (4 << 15);
    d.runtime = &rt;
    if (mem_mode) {
        g_mem = (const uint8_t *)code;
        g_mem_size = code_words * 4;
        g_mem_base = code_addr;
        d.code = NULL;                 /* let the library find the OrbShdr footer */
        d.code_size = 0;
        d.read_guest = mem_read;
        d.read_ctx = NULL;
        d.hash = 0;
    }
    d.flags = GCN_COMPILE_ALLOW_NO_FOOTER;

    printf("%s\n", gcn_version());
    printf("compiling %zu GCN words (%zu bytes) at 0x%llx ...\n", code_words, code_words * 4,
           (unsigned long long)code_addr);
    gcn_status st = gcn_compile(&d, &sh, err, sizeof(err));
    if (st != GCN_OK) {
        printf("compile failed: status=%d %s\n", (int)st, err);
        free(owned);
        return 1;
    }

    size_t words = 0;
    const uint32_t *spv = gcn_shader_spirv(sh, &words);
    printf("SPIR-V: %zu words, magic=0x%08x\n", words, words ? spv[0] : 0);
    int rc = write_spirv(out_path, spv, words);
    gcn_shader_destroy(sh);
    free(owned);
    return rc;
}
