/* Feed a captured Liverpool register file and guest memory to the shadPS4 GCN
 * recompiler C API.  This is an adapter, not a second shader translator. */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gcn_recompiler.h"

#define REG_WORDS 0xd000u
#define MAX_RANGES 8u

typedef struct {
    uint64_t guest, size, file_offset;
} range_t;
typedef struct {
    const uint8_t *data;
    size_t size;
    range_t ranges[MAX_RANGES];
    uint32_t range_count;
} cap_t;

static uint32_t rd32(const uint8_t *p) {
    uint32_t v; memcpy(&v, p, sizeof(v)); return v;
}
static uint64_t rd64(const uint8_t *p) {
    uint64_t v; memcpy(&v, p, sizeof(v)); return v;
}

static bool cap_read(void *ctx, uint64_t addr, void *dst, uint64_t size) {
    const cap_t *cap = (const cap_t *)ctx;
    for (uint32_t i = 0; i < cap->range_count; ++i) {
        const range_t *r = &cap->ranges[i];
        if (addr >= r->guest && size <= r->size && addr - r->guest <= r->size - size) {
            memcpy(dst, cap->data + r->file_offset + (size_t)(addr - r->guest), (size_t)size);
            return true;
        }
    }
    return false;
}

static int load_capture(const char *path, uint8_t **owned, cap_t *cap,
                        uint64_t *dcb_addr, uint64_t *dcb_bytes) {
    FILE *f = fopen(path, "rb");
    long n;
    uint32_t nsub, nranges;
    size_t off;
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return 1; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 24) { fclose(f); fprintf(stderr, "capture too short\n"); return 1; }
    *owned = (uint8_t *)malloc((size_t)n);
    if (!*owned || fread(*owned, 1, (size_t)n, f) != (size_t)n) {
        fclose(f); free(*owned); *owned = NULL; fprintf(stderr, "capture read failed\n"); return 1;
    }
    fclose(f);
    cap->data = *owned; cap->size = (size_t)n;
    if (rd32(cap->data) != 0x4631454d || rd32(cap->data + 4) != 0x454d4152 ||
        rd32(cap->data + 8) != 1) {
        fprintf(stderr, "not an ME1FRAME v1 capture\n"); return 1;
    }
    nsub = rd32(cap->data + 12); nranges = rd32(cap->data + 16);
    if (nsub == 0 || nranges > MAX_RANGES || 24ull + 32ull * nsub > (uint64_t)n) {
        fprintf(stderr, "invalid capture tables\n"); return 1;
    }
    *dcb_addr = rd64(cap->data + 24);
    *dcb_bytes = rd64(cap->data + 32);
    off = 24u + (size_t)nsub * 32u;
    cap->range_count = nranges;
    for (uint32_t i = 0; i < nranges; ++i) {
        if (off + 16 > (size_t)n) { fprintf(stderr, "truncated range table\n"); return 1; }
        cap->ranges[i].guest = rd64(cap->data + off);
        cap->ranges[i].size = rd64(cap->data + off + 8);
        off += 16;
        if (cap->ranges[i].size > (uint64_t)n - off) {
            fprintf(stderr, "truncated range %u\n", i); return 1;
        }
        cap->ranges[i].file_offset = off;
        off += (size_t)cap->ranges[i].size;
    }
    if (off != (size_t)n) { fprintf(stderr, "trailing capture data\n"); return 1; }
    return 0;
}

static int apply_dcb(const cap_t *cap, uint64_t addr, uint64_t bytes, uint32_t *regs,
                     uint32_t *draw_regs[2], uint32_t *draw_count) {
    uint8_t *raw = (uint8_t *)malloc((size_t)bytes);
    size_t i = 0;
    if (!raw || (bytes & 3) || !cap_read((void *)cap, addr, raw, bytes)) {
        free(raw); fprintf(stderr, "cannot read DCB 0x%llx+0x%llx\n",
                           (unsigned long long)addr, (unsigned long long)bytes); return 1;
    }
    while (i < (size_t)bytes / 4) {
        uint32_t h = rd32(raw + i * 4), type = h >> 30;
        uint32_t op, count, base = 0;
        if (type == 2) { ++i; continue; }
        if (type != 3) { fprintf(stderr, "invalid PM4 type %u at dword %zu\n", type, i); free(raw); return 1; }
        op = (h >> 8) & 0xff; count = ((h >> 16) & 0x3fff) + 1;
        if (count > (size_t)bytes / 4 - i - 1) { fprintf(stderr, "truncated PM4 at %zu\n", i); free(raw); return 1; }
        if (op == 0x68) base = 0x2000;       /* SET_CONFIG_REG */
        else if (op == 0x69) base = 0xa000;  /* SET_CONTEXT_REG */
        else if (op == 0x76) base = 0x2c00;  /* SET_SH_REG */
        else if (op == 0x79) base = 0xc000;  /* SET_UCONFIG_REG */
        if (base && count >= 2) {
            uint32_t reg = rd32(raw + (i + 1) * 4) & 0xffff;
            for (uint32_t j = 1; j < count; ++j) {
                uint32_t index = base + reg + j - 1;
                if (index < REG_WORDS) regs[index] = rd32(raw + (i + 1 + j) * 4);
            }
        }
        if ((op == 0x2d || op == 0x27) && *draw_count < 2) {
            memcpy(draw_regs[*draw_count], regs, REG_WORDS * sizeof(uint32_t));
            ++*draw_count;
        }
        i += (size_t)count + 1;
    }
    free(raw);
    return 0;
}

static int compile_stage(const cap_t *cap, const uint32_t *regs, gcn_hw_stage hw,
                         gcn_sw_stage sw, const char *name, const char *out_path) {
    gcn_profile profile;
    gcn_runtime_info runtime;
    uint32_t user_data[16];
    uint64_t code_addr;
    gcn_compile_desc desc;
    gcn_shader *shader = NULL;
    char err[1024] = {0};
    size_t words = 0;
    const uint32_t *spv;
    FILE *f;
    memset(&profile, 0, sizeof(profile));
    gcn_profile_default_metal(&profile);
    /* The host target is Vulkan, and the capture provides real PS barycentrics. */
    profile.supports_fragment_shader_barycentric = true;
    if (!gcn_runtime_info_from_regs(regs, REG_WORDS, hw, sw, &profile, &runtime) ||
        !gcn_stage_from_regs(regs, REG_WORDS, hw, &code_addr, user_data)) {
        fprintf(stderr, "%s: could not derive runtime/register state\n", name); return 1;
    }
    memset(&desc, 0, sizeof(desc));
    desc.hw_stage = hw; desc.sw_stage = sw;
    desc.code = NULL; desc.code_size = 0; desc.code_addr = code_addr;
    memcpy(desc.user_data, user_data, sizeof(user_data));
    desc.runtime = &runtime;
    desc.read_guest = cap_read; desc.read_ctx = (void *)cap;
    desc.flags = GCN_COMPILE_ALLOW_NO_FOOTER;
    printf("%s: code=0x%llx user_sgpr0=0x%x vgprs=%u inputs=%u\n", name,
           (unsigned long long)code_addr, user_data[0], runtime.num_allocated_vgprs,
           runtime.num_input_vgprs);
    if (gcn_compile(&desc, &shader, err, sizeof(err)) != GCN_OK) {
        fprintf(stderr, "%s: compile failed: %s\n", name, err); return 1;
    }
    spv = gcn_shader_spirv(shader, &words);
    f = fopen(out_path, "wb");
    if (!f || fwrite(spv, sizeof(uint32_t), words, f) != words) {
        if (f) fclose(f); gcn_shader_destroy(shader); fprintf(stderr, "%s: SPIR-V write failed\n", name); return 1;
    }
    fclose(f); printf("%s: SPIR-V %zu words -> %s\n", name, words, out_path);
    gcn_shader_destroy(shader);
    return 0;
}

int main(int argc, char **argv) {
    uint8_t *owned = NULL;
    cap_t cap;
    uint32_t *regs;
    uint32_t *draw_regs[2] = {NULL, NULL};
    uint32_t draw_count = 0;
    uint64_t dcb, dcb_bytes;
    int rc;
    if (argc != 2) { fprintf(stderr, "usage: framecap_gcn_probe frame.me1cap\n"); return 2; }
    memset(&cap, 0, sizeof(cap));
    if (load_capture(argv[1], &owned, &cap, &dcb, &dcb_bytes)) return 1;
    regs = (uint32_t *)calloc(REG_WORDS, sizeof(uint32_t));
    if (!regs) { free(owned); fprintf(stderr, "register file allocation failed\n"); return 1; }
    draw_regs[0] = (uint32_t *)calloc(REG_WORDS, sizeof(uint32_t));
    draw_regs[1] = (uint32_t *)calloc(REG_WORDS, sizeof(uint32_t));
    if (!draw_regs[0] || !draw_regs[1]) {
        free(draw_regs[0]); free(draw_regs[1]); free(regs); free(owned);
        fprintf(stderr, "draw register snapshot allocation failed\n"); return 1;
    }
    rc = apply_dcb(&cap, dcb, dcb_bytes, regs, draw_regs, &draw_count);
    if (!rc) {
        printf("capture DCB=0x%llx+0x%llx; compiling final pipeline state\n",
               (unsigned long long)dcb, (unsigned long long)dcb_bytes);
        rc = compile_stage(&cap, draw_count ? draw_regs[0] : regs, GCN_HW_VS, GCN_SW_VERTEX, "VS0", "out/gnm/frame20-shaders/captured_vs0.spv");
        if (!rc) rc = compile_stage(&cap, draw_count ? draw_regs[0] : regs, GCN_HW_PS, GCN_SW_FRAGMENT, "PS0", "out/gnm/frame20-shaders/captured_ps0.spv");
        if (!rc && draw_count > 1) rc = compile_stage(&cap, draw_regs[1], GCN_HW_VS, GCN_SW_VERTEX, "VS1", "out/gnm/frame20-shaders/captured_vs1.spv");
        if (!rc && draw_count > 1) rc = compile_stage(&cap, draw_regs[1], GCN_HW_PS, GCN_SW_FRAGMENT, "PS1", "out/gnm/frame20-shaders/captured_ps1.spv");
    }
    free(draw_regs[0]); free(draw_regs[1]); free(regs); free(owned); return rc;
}
