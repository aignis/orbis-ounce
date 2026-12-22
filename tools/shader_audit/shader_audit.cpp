// Compile-only audit of extracted GCN shaders (see tools/shader_audit/extract.py) with the vendored shadPS4 recompiler.
//   shader_audit <shaders.bin> <results.jsonl> [start_index [spirv_dump_dir]]
// One JSON line per shader: {"i","type","len","hash","stage","ok","err","missing":[opcode names]}.
// The runtime state is the Liverpool register file at its defaults (all zero), so register-dependent paths (PS input
// interpolants, VS fetch shaders, tessellation) are NOT exercised: "ok" means the instruction stream translates.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "gcn_recompiler.h"

static std::vector<std::string>* g_missing;
static std::string* g_errors;

static void log_cb(void*, int level, const char* msg) {
    if (level < 4 && level != 3) {}  // levels vary by build; filter on the text below
    const char* p = std::strstr(msg, "Unknown opcode ");
    if (p && g_missing) {
        p += 15;
        const char* e = p;
        while (*e && *e != ' ') ++e;
        g_missing->emplace_back(p, e - p);
    } else if (g_errors && std::strstr(msg, "ailed") == nullptr && g_errors->size() < 400) {
        *g_errors += msg;
        *g_errors += " | ";
    }
}

// Synthetic guest memory: zeros everywhere (so pointer-loaded V#/T# resolve to empty sharps) except a fetch shader at
// kFetchAddr with 8 attributes: s_load_dwordx4 s[4+4k:7+4k], s[2:3], 4k ; buffer_load_format_xyzw v[4+4k:7+4k], v0, idxen.
static constexpr uint64_t kFetchAddr = 0x10000;
static std::vector<uint32_t> make_fetch_shader() {
    std::vector<uint32_t> c;
    for (uint32_t k = 0; k < 8; ++k)
        c.push_back(0xC0000000u | (2u << 22) | ((4u + 4u * k) << 15) | (1u << 9) | (1u << 8) | (4u * k));
    c.push_back(0xBF8C007Fu);
    for (uint32_t k = 0; k < 8; ++k) {
        c.push_back(0xE0000000u | (3u << 18) | (1u << 13));
        c.push_back(0x80000000u | ((1u + k) << 16) | ((4u + 4u * k) << 8));
    }
    c.push_back(0xBF8C0000u);
    c.push_back(0xBE800000u | (32u << 8) | 0u);   // s_setpc_b64 s[0:1]
    return c;
}
static const std::vector<uint32_t> g_fetch = make_fetch_shader();
static bool no_guest(void*, uint64_t addr, void* dst, uint64_t size) {
    std::memset(dst, 0, size);
    const uint64_t fb = g_fetch.size() * 4;
    if (addr >= kFetchAddr && addr < kFetchAddr + fb) {
        const uint64_t n = std::min<uint64_t>(size, kFetchAddr + fb - addr);
        std::memcpy(dst, reinterpret_cast<const uint8_t*>(g_fetch.data()) + (addr - kFetchAddr), n);
    }
    return true;
}

static std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == 0x5c) { o += static_cast<char>(0x5c); o += c; }
        else if (c == '\n' || c == '\r' || c == '\t') o += ' ';
        else if ((unsigned char)c >= 0x20) o += c;
    }
    return o;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    FILE* in = std::fopen(argv[1], "rb");
    FILE* out = std::fopen(argv[2], argc > 3 ? "ab" : "wb");
    const char* dump_dir = argc > 4 ? argv[4] : nullptr;
    const uint32_t start = argc > 3 ? (uint32_t)std::strtoul(argv[3], nullptr, 10) : 0;
    if (!in || !out) return 2;
    gcn_set_log_callback(log_cb, nullptr);
    std::vector<uint32_t> regs(0xD000 + 0x400, 0);
    uint8_t hdr[32];
    std::vector<uint8_t> code;
    while (std::fread(hdr, 1, 32, in) == 32) {
        uint32_t idx, fid, type, len; uint64_t foot, hash;
        std::memcpy(&idx, hdr, 4); std::memcpy(&fid, hdr + 4, 4); std::memcpy(&foot, hdr + 8, 8);
        std::memcpy(&type, hdr + 16, 4); std::memcpy(&len, hdr + 20, 4); std::memcpy(&hash, hdr + 24, 8);
        code.resize(len);
        if (std::fread(code.data(), 1, len, in) != len) break;
        if (idx < start) continue;
        gcn_hw_stage hw; gcn_sw_stage sw; const char* name;
        if (type == 0) { hw = GCN_HW_PS; sw = GCN_SW_FRAGMENT; name = "PS"; }
        else if (type == 1) { hw = GCN_HW_VS; sw = GCN_SW_VERTEX; name = "VS"; }
        else if (type == 4) { hw = GCN_HW_CS; sw = GCN_SW_COMPUTE; name = "CS"; }
        else {
            std::fprintf(out, "{\"i\":%u,\"type\":%u,\"len\":%u,\"hash\":\"%llx\",\"stage\":\"?\",\"ok\":false,\"err\":\"unsupported type\",\"missing\":[]}\n",
                         idx, type, len, (unsigned long long)hash);
            continue;
        }
        // crash marker: the driver restarts after the last index written here
        std::fprintf(out, "{\"i\":%u,\"begin\":true}\n", idx); std::fflush(out);
        gcn_profile profile{}; gcn_runtime_info rt{};
        gcn_profile_default_metal(&profile);
        profile.supports_fragment_shader_barycentric = true;
        bool ok = false; std::string err; std::vector<std::string> missing;
        g_missing = &missing; std::string errors; g_errors = &errors;
        const std::vector<uint32_t> ps_en = {0x2, 0x4, 0x1, 0x20, 0x8, 0x10, 0x40};
        const std::vector<uint32_t> ps_extra = {0, 0xF00, 0x1000, 0x1F00};
        const std::vector<uint32_t> exp_fmt = {4, 9, 1, 2, 3};
        const size_t attempts = hw == GCN_HW_PS ? ps_en.size() * ps_extra.size() * exp_fmt.size() : 1;
        for (size_t at = 0; at < attempts && !ok; ++at) {
            missing.clear(); errors.clear(); err.clear();
            if (!gcn_runtime_info_from_regs(regs.data(), regs.size(), hw, sw, &profile, &rt)) { err = "runtime info"; break; }
            rt.num_user_data = 16;
            uint32_t ud[16]{};
            if (hw == GCN_HW_PS) {
                const size_t base_at = at / exp_fmt.size();
                rt.fs.en_flags = rt.fs.addr_flags = ps_en[base_at / ps_extra.size()] | ps_extra[base_at % ps_extra.size()];
                for (auto& cb : rt.fs.color_buffers) cb.export_format = (uint8_t)exp_fmt[at % exp_fmt.size()];
                rt.fs.num_inputs = 32;
                for (uint32_t k = 0; k < 32; ++k) rt.fs.inputs[k].param_index = (uint8_t)k;
            }
            if (hw == GCN_HW_VS) for (int k = 0; k < 16; k += 2) { ud[k] = (uint32_t)kFetchAddr; ud[k + 1] = 0; }
            gcn_compile_desc d{};
            d.hw_stage = hw; d.sw_stage = sw; d.code = reinterpret_cast<const uint32_t*>(code.data());
            d.code_size = len; d.hash = hash ? hash : 1; d.runtime = &rt; d.profile = &profile;
            d.read_guest = no_guest; d.flags = GCN_COMPILE_ALLOW_NO_FOOTER;
            std::memcpy(d.user_data, ud, sizeof(ud));
            gcn_shader* sh = nullptr; char e[2048]{};
            const gcn_status st = gcn_compile(&d, &sh, e, sizeof(e));
            ok = st == GCN_OK || st == GCN_ERR_MSL;
            if (!ok) err = e;
            if (ok && sh && dump_dir && idx % 40 == 0) {   // every 40th translated shader: SPIR-V for spirv-val
                size_t nw = 0; const uint32_t* w = gcn_shader_spirv(sh, &nw);
                char path[512]; std::snprintf(path, sizeof path, "%s/%u.spv", dump_dir, idx);
                if (FILE* f = w ? std::fopen(path, "wb") : nullptr) { std::fwrite(w, 4, nw, f); std::fclose(f); }
            }
            if (sh) gcn_shader_destroy(sh);
            if (ok && attempts > 1) { char t[32]; std::snprintf(t, sizeof t, "en=%x exp=%u", rt.fs.en_flags, exp_fmt[at % exp_fmt.size()]); errors = t; }
            if (!ok && err.find("barycentric") == std::string::npos && err.find("export format") == std::string::npos) break;   // only the PS input/export state is retried
        }
        std::string miss;
        for (size_t k = 0; k < missing.size(); ++k) {
            bool dup = false;
            for (size_t j = 0; j < k; ++j) dup |= missing[j] == missing[k];
            if (!dup) miss += std::string(miss.empty() ? "" : ",") + "\"" + esc(missing[k]) + "\"";
        }
        std::fprintf(out, "{\"i\":%u,\"type\":%u,\"len\":%u,\"hash\":\"%llx\",\"stage\":\"%s\",\"ok\":%s,\"err\":\"%s\",\"log\":\"%s\",\"missing\":[%s]}\n",
                     idx, type, len, (unsigned long long)hash, name, ok ? "true" : "false", esc(err).c_str(),
                     esc(errors).c_str(), miss.c_str());
        std::fflush(out);
    }
    return 0;
}
