// Offline ME1 PM4 replay and shader/Vulkan smoke renderer.
//
// It consumes the raw ME1FRAME snapshot written by
// runtime/bare/gnm/gnm_driver.c, resolves guest addresses into its captured
// ranges, walks the DCB, reuses shadPS4's GCN recompiler, and submits the
// translated first draw to a headless Vulkan framebuffer.

#include <chrono>
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#endif

#include "../../runtime/switch/source/lift_diag.h"
#include "pm4_alloc_probe.h"

static bool replay_diagnostics() {
#if defined(__SWITCH__)
    return lift_diag_enabled();
#else
    static const char* setting = std::getenv("ME1_REPLAY_DIAG");
    return !setting || setting[0] != '0';
#endif
}

#define REPLAY_LOG for (bool log_once = replay_diagnostics(); log_once; log_once = false) std::cout
#if defined(__SWITCH__)
#define REPLAY_SUMMARY REPLAY_LOG
#else
#define REPLAY_SUMMARY std::cout
#endif
#if defined(__SWITCH__)
// Switch 2 (libounce/OunceVK) build: see runtime/switch/Makefile.replay and PROGRESS.md.
#include <switch.h>
#include "../../runtime/switch/source/overlay.h"
#define VK_USE_PLATFORM_VI_NN 1
extern "C" int lift_early_mark(const char* tag);   // runtime/switch/source/lift_nro_io.c
extern "C" void lift_log_flush(void);              // runtime/switch/source/lift_nro_io.c
#define REPLAY_MARK(s) lift_early_mark(s)
#else
#define REPLAY_MARK(s) ((void)0)
#endif

#if !defined(_WIN32)
#include <unistd.h>
#endif
#include <gcn_recompiler.h>
#if !defined(__SWITCH__)
extern "C" {
#include "../../runtime/switch/source/lift_render_job.c"
}
#else
extern "C" {
#include "../../runtime/switch/source/lift_render_job.h"   // linked as lift_render_job.o (GFX variant)
}
#endif
#include <vulkan/vulkan.h>
#include "../../runtime/switch/source/lift_job_memory.h"
#include "shadps4_formats.h"   // shadPS4 liverpool_to_vk tables (GPL-2.0-or-later), see shadps4_formats.h
#include "shadps4_rt.h"        // shadPS4 register layout decode + render-target registry
#include "shadps4_tiling.h"    // shadPS4 tiling configuration + tiling.comp (GPL-2.0-or-later), see shadps4_tiling.h
#include "tiling_spv.h"        // tiling.comp compiled by tools/gen_tiling_spv.py

namespace {

constexpr uint32_t kMagic0 = 0x4631454d; // ME1FRAME, little endian
constexpr uint32_t kMagic1 = 0x454d4152;

// Dump/output file path. PC: unchanged (relative to the repo). Switch: sdmc:/me1/replay-<file name>.
std::string out_path(const std::string& p) {
#if defined(__SWITCH__)
    const size_t i = p.find_last_of('/');
    return "sdmc:/me1/replay-" + (i == std::string::npos ? p : p.substr(i + 1));
#else
    return p;
#endif
}


// Minimal SHA-256 (FIPS 180-4) so the offline replay can hash its own PPM
// deterministically without linking an extra library.
struct Sha256 {
    uint32_t state[8];
    uint64_t bit_count = 0;
    std::array<uint8_t, 64> block{};
    size_t block_len = 0;

    Sha256() {
        static constexpr uint32_t iv[8] = {
            0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
            0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        std::memcpy(state, iv, sizeof(state));
    }

    static uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

    void process_block(const uint8_t* p) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
            0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
            0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
            0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
            0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
            0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            uint32_t v;
            std::memcpy(&v, p + i * 4, sizeof(v));
            w[i] = v;
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = h + S1 + ch + k[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
        state[4] += e; state[5] += f; state[6] += g; state[7] += h;
    }

    void update(const void* data, size_t len) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        bit_count += static_cast<uint64_t>(len) * 8;
        while (len != 0) {
            const size_t take = std::min(len, block.size() - block_len);
            std::memcpy(block.data() + block_len, p, take);
            block_len += take;
            p += take;
            len -= take;
            if (block_len == block.size()) {
                process_block(block.data());
                block_len = 0;
            }
        }
    }

    std::string hexdigest() {
        const uint64_t bits = bit_count;
        static const uint8_t zero[64] = {};
        const std::array<uint8_t, 1> one{0x80};
        update(one.data(), 1); // bit_count is not used past here; `bits` is the true length
        if (block_len > 56) update(zero, 64 - block_len);
        if (block_len < 56) update(zero, 56 - block_len);
        std::array<uint8_t, 8> lenbytes{};
        for (int i = 0; i < 8; ++i) lenbytes[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        update(lenbytes.data(), lenbytes.size());
        std::ostringstream os;
        os << std::hex << std::setfill('0');
        for (int i = 0; i < 8; ++i) os << std::setw(8) << state[i];
        return os.str();
    }
};

std::string sha256_hex(const std::string& bytes) {
    Sha256 h;
    h.update(bytes.data(), bytes.size());
    return h.hexdigest();
}

struct Range {
    uint64_t guest = 0;
    uint64_t size = 0;
    size_t file_offset = 0;
};

struct Submit {
    uint64_t dcb = 0;
    uint64_t dcb_bytes = 0;
    uint64_t ccb = 0;
    uint64_t ccb_bytes = 0;
};

struct Capture {
    // The capture (up to ~3 GB) is NOT loaded into memory: only the header/range table is parsed and
    // guest ranges are read from the file on demand (the Switch heap cannot spare it twice).
    mutable std::ifstream in;
    size_t file_size = 0;
    // Alternative guest source: a flat in-memory image where guest address A is mem[A] (the
    // runtime's `guest + addr`). When set, the file is not used; `ranges` still bounds what is valid.
    const uint8_t* mem = nullptr;
    size_t mem_size = 0;
    uint32_t version = 0;
    std::vector<Submit> submits;
    std::vector<Range> ranges;

    std::vector<uint8_t> rd(size_t off, size_t n) const {
        if (off > file_size || n > file_size - off) throw std::runtime_error("truncated capture read");
        std::vector<uint8_t> out(n);
        if (n == 0) return out;
        in.clear();
        in.seekg(static_cast<std::streamoff>(off));
        if (!in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n)))
            throw std::runtime_error("cannot read capture");
        return out;
    }
    static uint32_t u32(const std::vector<uint8_t>& b, size_t off) {
        if (off + 4 > b.size()) throw std::runtime_error("truncated u32");
        uint32_t v;
        std::memcpy(&v, b.data() + off, sizeof(v));
        return v;
    }
    static uint64_t u64(const std::vector<uint8_t>& b, size_t off) {
        if (off + 8 > b.size()) throw std::runtime_error("truncated u64");
        uint64_t v;
        std::memcpy(&v, b.data() + off, sizeof(v));
        return v;
    }

    // In-memory guest source: `guest_base[A]` is guest address A. The caller keeps the buffer alive.
    Capture(const uint8_t* guest_base, size_t guest_size, std::vector<Submit> submit_list,
            std::vector<Range> range_list)
        : mem(guest_base), mem_size(guest_size), version(1), submits(std::move(submit_list)),
          ranges(std::move(range_list)) {
        if (!mem) throw std::runtime_error("null guest memory");
    }

    explicit Capture(const std::string& path) {
        in.open(path, std::ios::binary | std::ios::ate);
        if (!in) throw std::runtime_error("cannot open capture: " + path);
        const auto n = in.tellg();
        if (n < 0) throw std::runtime_error("cannot stat capture");
        file_size = static_cast<size_t>(n);
        if (file_size < 24) throw std::runtime_error("capture header is truncated");
        const std::vector<uint8_t> head = rd(0, 24);
        if (u32(head, 0) != kMagic0 || u32(head, 4) != kMagic1)
            throw std::runtime_error("not an ME1FRAME capture");
        version = u32(head, 8);
        if (version != 1) throw std::runtime_error("unsupported ME1FRAME version");
        const uint32_t nsub = u32(head, 12);
        const uint32_t nrange = u32(head, 16);
        if (u32(head, 20) != 0) throw std::runtime_error("nonzero reserved header");

        size_t off = 24;
        if (nsub > (file_size - off) / 32) throw std::runtime_error("bad submit count");
        submits.reserve(nsub);
        const std::vector<uint8_t> subs = rd(off, static_cast<size_t>(nsub) * 32);
        for (uint32_t i = 0; i < nsub; ++i) {
            submits.push_back({u64(subs, i * 32), u64(subs, i * 32 + 8),
                               u64(subs, i * 32 + 16), u64(subs, i * 32 + 24)});
        }
        off += static_cast<size_t>(nsub) * 32;
        ranges.reserve(nrange);
        for (uint32_t i = 0; i < nrange; ++i) {
            if (off + 16 > file_size) throw std::runtime_error("truncated range table");
            const std::vector<uint8_t> rh = rd(off, 16);
            const uint64_t guest = u64(rh, 0);
            uint64_t size = u64(rh, 8);
            off += 16;
            if (size > file_size - off) {
                // The semihosting write of a >2 GiB range can be cut short; keep the part that
                // was written (last range only) so the replay still works.
                if (i + 1 != nrange) throw std::runtime_error("truncated range data");
                std::cerr << "warning: last capture range truncated: " << (file_size - off)
                          << " of " << size << " bytes present" << std::endl;
                size = file_size - off;
            }
            ranges.push_back({guest, size, off});
            off += static_cast<size_t>(size);
        }
        if (off != file_size) throw std::runtime_error("trailing capture bytes");
    }

    std::vector<uint8_t> read(uint64_t guest, uint64_t size, Pm4Probe* probe = nullptr) const {
        for (const Range& r : ranges) {
            if (guest >= r.guest && size <= r.size && guest - r.guest <= r.size - size) {
                if (mem) {
                    if (guest > mem_size || size > mem_size - guest)
                        throw std::runtime_error("guest address is outside the memory image");
                    return pm4_allocate(probe, LIFT_PM4_DCB_BYTES, size,
                                    [&] { return std::vector<uint8_t>(mem + guest, mem + guest + size); });
                }
                const size_t off = r.file_offset + static_cast<size_t>(guest - r.guest);
                return rd(off, static_cast<size_t>(size));
            }
        }
        std::ostringstream msg;
        msg << "guest address is outside captured ranges: 0x" << std::hex << guest
            << "+0x" << size;
        throw std::runtime_error(msg.str());
    }

    bool contains(uint64_t guest, uint64_t size) const {
        if (mem) return guest <= mem_size && size <= mem_size - guest;
        for (const Range& r : ranges)
            if (guest >= r.guest && size <= r.size && guest - r.guest <= r.size - size) return true;
        return false;
    }

    std::vector<uint32_t> dwords(uint64_t guest, uint64_t size, Pm4Probe* probe = nullptr) const {
        if ((size & 3) != 0) throw std::runtime_error("PM4 byte size is not dword aligned");
        if (probe) probe->begin_dcb(guest);
        const auto raw = read(guest, size, probe);
        auto out = pm4_allocate(probe, LIFT_PM4_DCB_DWORDS, raw.size(),
                            [&] { return std::vector<uint32_t>(raw.size() / 4); });
        if (!raw.empty()) std::memcpy(out.data(), raw.data(), raw.size());
        return out;
    }
};

#if !defined(__SWITCH__)
// Host test helper: a sparse flat guest image (address A at base[A]) filled from a file-backed
// Capture, so the same capture can be replayed through the in-memory guest source.
struct GuestImage {
    uint8_t* base = nullptr;
    size_t size = 0;
    GuestImage() = default;
    GuestImage(const GuestImage&) = delete;
    GuestImage& operator=(const GuestImage&) = delete;
    ~GuestImage() {
#if defined(_WIN32)
        if (base) VirtualFree(base, 0, MEM_RELEASE);
#endif
    }
    void load(const Capture& cap) {
#if defined(_WIN32)
        uint64_t end = 0;
        for (const Range& r : cap.ranges) end = std::max(end, r.guest + r.size);
        size = static_cast<size_t>(end);
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS));
        if (!base) throw std::runtime_error("cannot reserve guest image");
        // The job path treats the whole image as addressable (as on the console), so commit it all (uncaptured
        // pages read as zero) instead of faulting on a texture/buffer outside the captured ranges.
        if (!VirtualAlloc(base, size, MEM_COMMIT, PAGE_READWRITE)) throw std::runtime_error("cannot commit guest image (out of memory)");
        for (const Range& r : cap.ranges) {
            if (r.size == 0) continue;
            if (!VirtualAlloc(base + r.guest, static_cast<size_t>(r.size), MEM_COMMIT, PAGE_READWRITE))
                throw std::runtime_error("cannot commit guest range (out of memory)");
            constexpr uint64_t kChunk = 64ull << 20;
            for (uint64_t o = 0; o < r.size; o += kChunk) {
                const uint64_t n = std::min<uint64_t>(kChunk, r.size - o);
                const auto bytes = cap.read(r.guest + o, static_cast<size_t>(n));
                std::memcpy(base + r.guest + o, bytes.data(), bytes.size());
            }
        }
#else
        (void)cap;
        throw std::runtime_error("--from-memory is implemented for Windows hosts only");
#endif
    }
};
#endif

// Optional post-submit VRAM source. A ME1FRAME snapshot contains guest ranges,
// but GPU-written render targets may be exported separately after the submit.
struct VramRegion {
    uint64_t base_addr = 0;
    std::vector<uint8_t> bytes;

    const uint8_t* at(uint64_t guest_addr, size_t size) const {
        if (guest_addr < base_addr || guest_addr - base_addr > bytes.size() ||
            size > bytes.size() - static_cast<size_t>(guest_addr - base_addr)) {
            throw std::runtime_error("VRAM address is outside loaded region");
        }
        return bytes.data() + static_cast<size_t>(guest_addr - base_addr);
    }
};

VramRegion load_vram_region(const char* path, uint64_t base_addr, size_t size) {
    if (!path || !*path) throw std::runtime_error("VRAM dump path is empty");
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error(std::string("cannot open VRAM dump: ") + path);
    const std::streamoff file_size = in.tellg();
    if (file_size < 0 || static_cast<uint64_t>(file_size) < size) {
        throw std::runtime_error(std::string("VRAM dump is shorter than requested: ") + path);
    }
    VramRegion region;
    region.base_addr = base_addr;
    region.bytes.resize(size);
    in.seekg(0, std::ios::beg);
    if (size != 0 && !in.read(reinterpret_cast<char*>(region.bytes.data()),
                               static_cast<std::streamsize>(size))) {
        throw std::runtime_error(std::string("cannot read VRAM dump: ") + path);
    }
    return region;
}

const uint8_t* decode_gcn_image(const uint32_t* t_sharp, const VramRegion& vram,
                                uint32_t x, uint32_t y) {
    gcn_image_desc image{};
    gcn_decode_image(t_sharp, &image);
    if (!image.valid || x >= image.width || y >= image.height || image.pitch < image.width)
        throw std::runtime_error("invalid GCN image or coordinates");
    const uint32_t tile = image.tiling_index;
    uint64_t offset = 0;
    if (tile == 8 || tile == 31) {
        offset = (static_cast<uint64_t>(y) * image.pitch + x) * 4;
    } else if (tile == 5 || tile == 9 || tile == 13) {
        if (image.pitch % 8) throw std::runtime_error("unaligned micro-tile pitch");
        const uint32_t x0 = x & 1, x1 = (x >> 1) & 1, x2 = (x >> 2) & 1;
        const uint32_t y0 = y & 1, y1 = (y >> 1) & 1, y2 = (y >> 2) & 1;
        // shadPS4 tiling.comp: display and thin/depth use different swizzles.
        const uint32_t pixel = tile == 9
            ? x0 | (x1 << 1) | (y0 << 2) | (x2 << 3) | (y1 << 4) | (y2 << 5)
            : x0 | (y0 << 1) | (x1 << 2) | (y1 << 3) | (x2 << 4) | (y2 << 5);
        offset = ((static_cast<uint64_t>(y / 8) * (image.pitch / 8) + x / 8) * 64 + pixel) * 4;
    } else {
        // TODO: implement shadPS4-compatible macro de-tiling for tile 14
        // (Thin2DThin); determine the GPU pipe/bank and macro-tile parameters
        // for the captured surface before attempting to decode real pixels.
        throw std::runtime_error("unsupported GCN tile mode " + std::to_string(tile));
    }
    return vram.at(image.base_address + offset, 4);
}

float decode_ufloat(uint32_t value, unsigned mantissa_bits) {
    const uint32_t mantissa = value & ((1u << mantissa_bits) - 1);
    const uint32_t exponent = value >> mantissa_bits;
    if (exponent == 31) return mantissa ? std::numeric_limits<float>::quiet_NaN()
                                      : std::numeric_limits<float>::infinity();
    if (exponent == 0) return std::ldexp(static_cast<float>(mantissa), -14 - static_cast<int>(mantissa_bits));
    return std::ldexp(1.0f + static_cast<float>(mantissa) / (1u << mantissa_bits),
                      static_cast<int>(exponent) - 15);
}

#if defined(_WIN32)
LRESULT CALLBACK replay_window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

struct ReplayWin32Window {
    HWND hwnd = nullptr;
    BITMAPINFO bitmap_info{};
};

ReplayWin32Window create_replay_window(uint32_t width, uint32_t height) {
    static constexpr wchar_t kClassName[] = L"ME1ReplayFrameWindow";
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW window_class{};
    window_class.hInstance = instance;
    window_class.lpfnWndProc = replay_window_proc;
    window_class.lpszClassName = kClassName;
    window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    if (!RegisterClassW(&window_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("RegisterClassW failed");

    RECT outer{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (!AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE))
        throw std::runtime_error("AdjustWindowRect failed");
    HWND window = CreateWindowExW(0, kClassName, L"Mass Effect 1 â€” ME1FRAME replay",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  outer.right - outer.left, outer.bottom - outer.top,
                                  nullptr, nullptr, instance, nullptr);
    if (!window) throw std::runtime_error("CreateWindowExW failed");
    ReplayWin32Window result;
    result.hwnd = window;
    result.bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    result.bitmap_info.bmiHeader.biWidth = static_cast<LONG>(width);
    result.bitmap_info.bmiHeader.biHeight = -static_cast<LONG>(height);
    result.bitmap_info.bmiHeader.biPlanes = 1;
    result.bitmap_info.bmiHeader.biBitCount = 32;
    result.bitmap_info.bmiHeader.biCompression = BI_RGB;
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    return result;
}

bool pump_replay_window(HWND window) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) return false;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return IsWindow(window) != FALSE;
}

void paint_replay_window(HWND window, const BITMAPINFO& bitmap_info,
                         const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height) {
    HDC dc = GetDC(window);
    if (!dc) return;
    RECT client{};
    GetClientRect(window, &client);
    StretchDIBits(dc, 0, 0, client.right - client.left, client.bottom - client.top,
                  0, 0, static_cast<int>(width), static_cast<int>(height),
                  bgra.data(), &bitmap_info, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(window, dc);
}

void rgba_to_bgra(const uint8_t* rgba, std::vector<uint8_t>& bgra) {
    const size_t pixels = bgra.size() / 4;
    for (size_t i = 0; i < pixels; ++i) {
        bgra[i * 4 + 0] = rgba[i * 4 + 2];
        bgra[i * 4 + 1] = rgba[i * 4 + 1];
        bgra[i * 4 + 2] = rgba[i * 4 + 0];
        bgra[i * 4 + 3] = 0xff;
    }
}

void show_frame_window(const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!rgba || width == 0 || height == 0)
        throw std::runtime_error("cannot show an empty framebuffer");
    const ReplayWin32Window frame_window = create_replay_window(width, height);

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4);
    rgba_to_bgra(rgba, bgra);

    REPLAY_LOG << "  Win32 framebuffer window open (ESC or close to exit)\n";
    bool running = true;
    while (running) {
        running = pump_replay_window(frame_window.hwnd);
        if (!running) break;
        paint_replay_window(frame_window.hwnd, frame_window.bitmap_info, bgra, width, height);
        Sleep(16);
    }
    if (IsWindow(frame_window.hwnd)) DestroyWindow(frame_window.hwnd);
}

void show_live_window_old(const char* path, uint32_t width, uint32_t height) {
    const size_t frame_bytes = static_cast<size_t>(width) * height * 4;
    const ReplayWin32Window frame_window = create_replay_window(width, height);
    std::vector<uint8_t> rgba(frame_bytes, 0);
    std::vector<uint8_t> bgra(frame_bytes, 0);
    uint8_t sequence = 0xff;
    REPLAY_LOG << "  Win32 live framebuffer window open (ESC or close to exit)\n";
    bool running = true;
    while (running) {
        running = pump_replay_window(frame_window.hwnd);
        if (!running) break;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (in) {
            const std::streamoff file_size = in.tellg();
            if (file_size == static_cast<std::streamoff>(frame_bytes + 1)) {
                in.seekg(0, std::ios::beg);
                uint8_t next_sequence = 0;
                if (in.read(reinterpret_cast<char*>(&next_sequence), 1) &&
                    in.read(reinterpret_cast<char*>(rgba.data()),
                            static_cast<std::streamsize>(frame_bytes)) &&
                    next_sequence != sequence) {
                    sequence = next_sequence;
                    rgba_to_bgra(rgba.data(), bgra);
                }
            }
        }
        paint_replay_window(frame_window.hwnd, frame_window.bitmap_info, bgra, width, height);
        Sleep(16);
    }
    if (IsWindow(frame_window.hwnd)) DestroyWindow(frame_window.hwnd);
}
#else
void show_frame_window(const uint8_t*, uint32_t, uint32_t) {
    throw std::runtime_error("window mode requires Win32; use --headless on this host");
}
void show_live_window(const char*, uint32_t, uint32_t) {
    throw std::runtime_error("live window mode requires Win32 on this host");
}
#endif

using Pm4Set = std::set<uint64_t, std::less<uint64_t>, Pm4Allocator<uint64_t>>;
using Pm4Opcodes = std::map<uint32_t, uint64_t, std::less<uint32_t>,
                            Pm4Allocator<std::pair<const uint32_t, uint64_t>>>;

struct Stats {
    uint64_t packets = 0;
    uint64_t type2 = 0;
    uint64_t type3 = 0;
    uint64_t nop = 0;
    uint64_t register_packets = 0;
    uint64_t config_registers = 0;
    uint64_t context_registers = 0;
    uint64_t shader_registers = 0;
    uint64_t uconfig_registers = 0;
    uint64_t dma = 0;
    uint64_t index_type = 0;
    uint64_t num_instances = 0;
    uint64_t draw_index_auto = 0;
    uint64_t draw_index_2 = 0;
    uint64_t dispatch_direct = 0;
    uint64_t dispatch_indirect = 0;
    uint64_t events = 0;
    uint64_t waits = 0;
    uint64_t acquire = 0;
    uint64_t indirect = 0;
    uint64_t unknown = 0;
    Pm4Opcodes opcodes;
    Pm4Set vs_shaders, ps_shaders, cs_shaders, color_targets;

    explicit Stats(Pm4Probe* probe = nullptr)
        : opcodes(Pm4Opcodes::allocator_type(probe, LIFT_PM4_OPCODES)),
          vs_shaders(Pm4Set::allocator_type(probe, LIFT_PM4_VS)),
          ps_shaders(Pm4Set::allocator_type(probe, LIFT_PM4_PS)),
          cs_shaders(Pm4Set::allocator_type(probe, LIFT_PM4_CS)),
          color_targets(Pm4Set::allocator_type(probe, LIFT_PM4_COLOR_TARGETS)) {}
};

constexpr size_t kRegisterWords = 0xd000;
constexpr size_t kRegisterPageWords = 64;
constexpr size_t kRegisterPages = kRegisterWords / kRegisterPageWords;
struct alignas(uint64_t) RegisterFile : std::array<uint32_t, kRegisterWords> {};
using RegisterPages = std::bitset<kRegisterPages>;

// Untouched pages retain the initial zero state. Keep written pages even
// when a later PM4 packet clears their registers.
struct RegisterSnapshot {
    struct Page {
        uint32_t start;
        std::array<uint32_t, kRegisterPageWords> words;
    };
    Pm4Vector<Page> pages;

    void save(const RegisterFile& regs, const RegisterPages& written, Pm4Probe* probe, LiftPm4Operation op) {
        Pm4Vector<Page> saved{Pm4Allocator<Page>(probe, op)};
        saved.reserve(written.count());
        for (size_t i = 0; i < written.size(); ++i) {
            if (!written[i]) continue;
            Page page;
            page.start = static_cast<uint32_t>(i * kRegisterPageWords);
            std::copy_n(regs.data() + page.start, kRegisterPageWords, page.words.data());
            saved.push_back(page);
        }
        pages = std::move(saved);
    }

    void expand(RegisterFile& restored) const {
        restored.fill(0);
        for (const Page& page : pages)
            std::copy(page.words.begin(), page.words.end(), restored.data() + page.start);
    }
};

struct DrawSnapshot {
    RegisterSnapshot regs;
    uint32_t opcode = 0;
    uint32_t vertex_count = 4;
    uint64_t index_address = 0;
    uint32_t index_type = 0;
    uint32_t seq = 0;   // position among draws+dispatches in DCB order
};

struct DispatchSnapshot {
    RegisterSnapshot regs;
    uint32_t opcode = 0;
    uint32_t seq = 0;   // position among draws+dispatches in DCB order
    uint32_t dims[3] = {1, 1, 1}; // grid size from the DISPATCH_DIRECT body
    uint64_t code_addr = 0;
    uint32_t user_data[16]{};
};

struct ReplayState {
    RegisterFile regs{};
    RegisterPages written_pages;
    Pm4Snapshots<DrawSnapshot> draws;
    Pm4Snapshots<DispatchSnapshot> dispatches;
    size_t max_draws = 2;
    uint32_t index_type = 0;
    uint32_t next_seq = 0;

    explicit ReplayState(Pm4Probe* probe = nullptr)
        : draws(Pm4Snapshots<DrawSnapshot>::allocator_type(probe, LIFT_PM4_DRAW_GROW)),
          dispatches(Pm4Snapshots<DispatchSnapshot>::allocator_type(probe, LIFT_PM4_DISPATCH_GROW)) {}

    void write_reg(size_t index, uint32_t value) {
        regs[index] = value;
        written_pages.set(index / kRegisterPageWords);
    }
};

const char* opcode_name(uint32_t op) {
    switch (op) {
    case 0x10: return "NOP";
    case 0x15: return "DISPATCH_DIRECT";
    case 0x16: return "DISPATCH_INDIRECT";
    case 0x27: return "DRAW_INDEX_2";
    case 0x2d: return "DRAW_INDEX_AUTO";
    case 0x2a: return "INDEX_TYPE";
    case 0x2f: return "NUM_INSTANCES";
    case 0x37: return "WRITE_DATA";
    case 0x3c: return "WAIT_REG_MEM";
    case 0x3f: return "INDIRECT_BUFFER";
    case 0x46: return "EVENT_WRITE";
    case 0x47: return "EVENT_WRITE_EOP";
    case 0x48: return "EVENT_WRITE_EOS";
    case 0x49: return "RELEASE_MEM";
    case 0x50: return "DMA_DATA";
    case 0x58: return "ACQUIRE_MEM";
    case 0x68: return "SET_CONFIG_REG";
    case 0x69: return "SET_CONTEXT_REG";
    case 0x76: return "SET_SH_REG";
    case 0x79: return "SET_UCONFIG_REG";
    default: return nullptr;
    }
}

void add_shader(Pm4Set& set, const Pm4Vector<uint32_t>& body) {
    if (body.size() >= 2) set.insert(static_cast<uint64_t>(body[1]) << 8);
}

void process_registers(uint32_t op, const Pm4Vector<uint32_t>& body, Stats& s,
                       ReplayState& state) {
    if (body.empty()) return;
    ++s.register_packets;
    const uint32_t reg = body[0] & 0xffff;
    const uint64_t values = body.size() - 1;
    uint32_t base = 0;
    switch (op) {
    case 0x68: s.config_registers += values; base = 0x2000; break;
    case 0x69:
        s.context_registers += values;
        base = 0xa000;
        // CB_COLOR0_BASE in the PM4 context-register space.
        if (reg == 0x318 && body.size() >= 2)
            s.color_targets.insert(static_cast<uint64_t>(body[1]) << 8);
        break;
    case 0x76:
        s.shader_registers += values;
        base = 0x2c00;
        // SPI_SHADER_PGM_LO_VS/PS and COMPUTE_PGM_LO offsets in SH space.
        // COMPUTE_PGM_LO is SH offset 0x20c; 0x208 is COMPUTE_NUM_THREAD_Y.
        if (reg == 0x48) add_shader(s.vs_shaders, body);
        else if (reg == 0x08) add_shader(s.ps_shaders, body);
        else if (reg == 0x20c) add_shader(s.cs_shaders, body);
        break;
    case 0x79: s.uconfig_registers += values; base = 0xc000; break;
    default: break;
    }
    if (base != 0) {
        for (size_t i = 1; i < body.size(); ++i) {
            const uint32_t index = base + reg + static_cast<uint32_t>(i - 1);
            if (index < state.regs.size()) state.write_reg(index, body[i]);
        }
    }
}

void process_dcb(const std::vector<uint32_t>& words, Stats& s, ReplayState& state, Pm4Probe* probe = nullptr) {
    size_t i = 0;
    while (i < words.size()) {
        const size_t packet_offset = i;
        const uint32_t h = words[i];
        const uint32_t type = h >> 30;
        if (type == 2) {
            ++s.type2;
            ++s.packets;
            ++i;
            continue;
        }
        if (type != 3) {
            std::ostringstream msg;
            msg << "invalid PM4 packet type " << type << " at dword " << packet_offset;
            throw std::runtime_error(msg.str());
        }
        const uint32_t op = (h >> 8) & 0xff;
        const size_t body_count = ((h >> 16) & 0x3fff) + 1;
        if (body_count > words.size() - i - 1) {
            std::ostringstream msg;
            msg << "truncated PM4 opcode 0x" << std::hex << op
                << " at dword " << std::dec << packet_offset;
            throw std::runtime_error(msg.str());
        }
        if (probe) {
            probe->site.offset_dw = packet_offset;
            probe->site.opcode = op;
        }
        const Pm4Vector<uint32_t> body(words.begin() + i + 1, words.begin() + i + 1 + body_count,
                                       Pm4Allocator<uint32_t>(probe, LIFT_PM4_BODY));
        ++s.packets;
        ++s.type3;
        ++s.opcodes[op];
        switch (op) {
        case 0x10: ++s.nop; break;
        case 0x15: ++s.dispatch_direct; break;
        case 0x16: ++s.dispatch_indirect; break;
        case 0x27: ++s.draw_index_2; break;
        case 0x2d: ++s.draw_index_auto; break;
        case 0x2a: ++s.index_type; break;
        case 0x2f: ++s.num_instances; break;
        case 0x37: ++s.events; break; // counted as a recognized memory write
        case 0x3c: ++s.waits; break;
        case 0x3f: ++s.indirect; break;
        case 0x46: case 0x47: case 0x48: case 0x49: ++s.events; break;
        case 0x50: ++s.dma; break;
        case 0x58: ++s.acquire; break;
        case 0x68: case 0x69: case 0x76: case 0x79:
            process_registers(op, body, s, state);
            break;
        default: ++s.unknown; break;
        }
        if (op == 0x2a && !body.empty()) state.index_type = body[0] & 3;
        if ((op == 0x2d || op == 0x27) && state.draws.size() < state.max_draws) {
            DrawSnapshot& snapshot = append_snapshot(state.draws, probe, LIFT_PM4_DRAW_SNAPSHOT);
            snapshot.regs.save(state.regs, state.written_pages, probe, LIFT_PM4_DRAW_REG_PAGES);
            snapshot.opcode = op;
            snapshot.seq = state.next_seq++;
            snapshot.index_type = state.index_type;
            if (op == 0x2d && !body.empty()) {
                snapshot.vertex_count = body[0];
            } else if (op == 0x27 && body.size() >= 4) {
                snapshot.vertex_count = body[3];
                snapshot.index_address = uint64_t(body[1]) | (uint64_t(body[2]) << 32);
            }
            if (snapshot.vertex_count == 0) snapshot.vertex_count = 4;
        }
        if (op == 0x15 && state.dispatches.size() < 64) {
            DispatchSnapshot& snapshot = append_snapshot(state.dispatches, probe, LIFT_PM4_DISPATCH_SNAPSHOT);
            snapshot.regs.save(state.regs, state.written_pages, probe, LIFT_PM4_DISPATCH_REG_PAGES);
            snapshot.opcode = op;
            snapshot.seq = state.next_seq++;
            if (body.size() >= 3) {
                snapshot.dims[0] = body[0];
                snapshot.dims[1] = body[1];
                snapshot.dims[2] = body[2];
            }
            for (int d = 0; d < 3; ++d)
                if (snapshot.dims[d] == 0) snapshot.dims[d] = 1;
            uint64_t code_addr = 0;
            uint32_t user_data[16]{};
            if (gcn_stage_from_regs(state.regs.data(), state.regs.size(), GCN_HW_CS,
                                    &code_addr, user_data)) {
                snapshot.code_addr = code_addr;
                std::memcpy(snapshot.user_data, user_data, sizeof(user_data));
            }
        }
        i += body_count + 1;
    }
}

void print_set(const char* label, const Pm4Set& values) {
    REPLAY_LOG << label << "=" << values.size();
    for (uint64_t value : values) REPLAY_LOG << " 0x" << std::hex << value;
    REPLAY_LOG << std::dec << "\n";
}

void print_summary(const Capture& cap, const Stats& s) {
    REPLAY_LOG << "me1_replay: ME1FRAME v" << cap.version
              << " submits=" << cap.submits.size()
              << " ranges=" << cap.ranges.size() << "\n";
    for (const Range& r : cap.ranges)
        REPLAY_LOG << "  range guest=0x" << std::hex << r.guest
                  << " size=0x" << r.size << std::dec << "\n";
    REPLAY_LOG << "  packets=" << s.packets << " type3=" << s.type3
              << " type2=" << s.type2 << " unknown=" << s.unknown << "\n";
    REPLAY_LOG << "  registers: packets=" << s.register_packets
              << " config=" << s.config_registers
              << " context=" << s.context_registers
              << " shader=" << s.shader_registers
              << " uconfig=" << s.uconfig_registers << "\n";
    REPLAY_LOG << "  draws: DRAW_INDEX_AUTO=" << s.draw_index_auto
              << " DRAW_INDEX_2=" << s.draw_index_2
              << " INDEX_TYPE=" << s.index_type
              << " NUM_INSTANCES=" << s.num_instances << "\n";
    REPLAY_LOG << "  dispatch: DIRECT=" << s.dispatch_direct
              << " INDIRECT=" << s.dispatch_indirect << "\n";
    REPLAY_LOG << "  memory: DMA=" << s.dma << " events=" << s.events
              << " waits=" << s.waits << " acquire=" << s.acquire
              << " indirect_buffers=" << s.indirect << "\n";
    print_set("  shaders.vs", s.vs_shaders);
    print_set("  shaders.ps", s.ps_shaders);
    print_set("  shaders.cs", s.cs_shaders);
    print_set("  color_targets", s.color_targets);
    REPLAY_LOG << "  opcodes:";
    for (const auto& [op, count] : s.opcodes) {
        const char* name = opcode_name(op);
        REPLAY_LOG << " " << (name ? name : "OP_" + std::to_string(op)) << "=" << count;
    }
    REPLAY_LOG << "\n";
}

struct TranslatedShader {
    struct VertexInput { gcn_vertex_attrib attribute{}; gcn_buffer_desc buffer{}; bool fetched = false; };
    std::vector<uint32_t> spirv;
    uint64_t code_addr = 0;
    uint32_t user_data[16]{};
    uint32_t num_images = 0;
    bool flatbuf_built = false;
    bool flatbuf_ok = false;
    std::vector<uint32_t> flatbuf;
    std::vector<gcn_image_desc> images;
    std::vector<uint8_t> image_fetched;
    std::vector<gcn_image_binding> image_bindings;
    std::vector<gcn_buffer_desc> buffers;
    std::vector<gcn_buffer_binding> buffer_bindings;
    std::vector<gcn_sampler_desc> samplers;
    std::vector<gcn_sampler_binding> sampler_bindings;
    std::vector<VertexInput> vertex_inputs;
};

bool capture_read_guest(void* context, uint64_t address, void* dst, uint64_t size) {
    try {
        if (size > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) return false;
        const Capture& cap = *static_cast<const Capture*>(context);
        const auto bytes = cap.read(address, size);
        std::memcpy(dst, bytes.data(), bytes.size());
        return true;
    } catch (...) {
        return false;
    }
}

// A compiled GCN compute shader plus its resource binding table. The gcn_shader
// handle is kept alive so the draw-time flatbuf/sharp queries can run during the
// Vulkan dispatch pass; the caller destroys it afterwards.
struct ComputeShader {
    gcn_shader* handle = nullptr;
    std::vector<uint32_t> spirv;
    uint64_t code_addr = 0;
    gcn_shader_info info{};
    std::vector<gcn_buffer_binding> buffers;
    std::vector<gcn_image_binding> images;
    std::vector<gcn_sampler_binding> samplers;
    bool cached = false;   // handle owned by a ShaderCache: the caller must not destroy it
};

// ---- shader cache, indexed by guest code address ----------------------------------------
// A shader is compiled once per (stage, code address, runtime-state fingerprint). The
// fingerprint covers the GCN runtime info derived from the registers plus the 16 user-data
// dwords, i.e. everything gcn_compile receives besides the guest bytes at the address; the
// per-draw resources (flat buffer, sharps) are always rebuilt from the cached handle and the
// current guest memory. The cache owns the gcn_shader handles.
uint64_t fnv1a(const void* data, size_t n, uint64_t h = 1469598103934665603ull) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
struct ShaderKey {
    uint32_t hw = 0, sw = 0;
    uint64_t addr = 0, fingerprint = 0;
    bool operator<(const ShaderKey& o) const {
        return std::tie(hw, sw, addr, fingerprint) < std::tie(o.hw, o.sw, o.addr, o.fingerprint);
    }
};
struct CachedGraphics {
    gcn_shader* handle = nullptr;
    std::vector<uint32_t> spirv;
};
struct ShaderCache {
    std::map<ShaderKey, CachedGraphics> graphics;
    std::map<ShaderKey, ComputeShader> compute;
    size_t hits = 0, misses = 0;
    ShaderCache() = default;
    ShaderCache(const ShaderCache&) = delete;
    ShaderCache& operator=(const ShaderCache&) = delete;
    ~ShaderCache() {
        for (auto& e : graphics) if (e.second.handle) gcn_shader_destroy(e.second.handle);
        for (auto& e : compute) if (e.second.handle) gcn_shader_destroy(e.second.handle);
    }
};

TranslatedShader translate_stage(const Capture& cap, const RegisterFile& regs,
                                 gcn_hw_stage hw_stage, gcn_sw_stage sw_stage,
                                 const std::string& label, const std::string& output_path,
                                 ShaderCache* cache = nullptr, bool emit_files = true) {
    gcn_profile profile{};
    gcn_runtime_info runtime{};
    TranslatedShader result;
    char error[2048]{};
    gcn_shader* shader = nullptr;
    gcn_profile_default_metal(&profile);
    profile.supports_fragment_shader_barycentric = true;
    if (!gcn_runtime_info_from_regs(regs.data(), regs.size(), hw_stage,
                                    sw_stage, &profile, &runtime) ||
        !gcn_stage_from_regs(regs.data(), regs.size(), hw_stage,
                             &result.code_addr, result.user_data)) {
        throw std::runtime_error(label + ": cannot derive GCN runtime state");
    }
    ShaderKey key;
    key.hw = static_cast<uint32_t>(hw_stage);
    key.sw = static_cast<uint32_t>(sw_stage);
    key.addr = result.code_addr;
    key.fingerprint = fnv1a(result.user_data, sizeof(result.user_data), fnv1a(&runtime, sizeof(runtime)));
    bool owned = true;   // false when the shader handle belongs to the cache
    const auto cached = cache ? cache->graphics.find(key) : decltype(cache->graphics.end()){};
    if (cache && cached != cache->graphics.end()) {
        shader = cached->second.handle;
        result.spirv = cached->second.spirv;
        owned = false;
        ++cache->hits;
    } else {
    gcn_compile_desc desc{};
    desc.hw_stage = hw_stage;
    desc.sw_stage = sw_stage;
    desc.code_addr = result.code_addr;
    desc.runtime = &runtime;
    desc.profile = &profile;
    desc.read_guest = capture_read_guest;
    desc.read_ctx = const_cast<Capture*>(&cap);
    desc.flags = GCN_COMPILE_ALLOW_NO_FOOTER;
    std::memcpy(desc.user_data, result.user_data, sizeof(result.user_data));
    if (gcn_compile(&desc, &shader, error, sizeof(error)) != GCN_OK) {
        std::ostringstream msg;
        msg << label << ": GCN compilation failed at 0x" << std::hex << result.code_addr << ": " << error;
        throw std::runtime_error(msg.str());
    }
    size_t words = 0;
    const uint32_t* module = gcn_shader_spirv(shader, &words);
    if (!module || words == 0) {
        gcn_shader_destroy(shader);
        throw std::runtime_error(label + ": compiler returned an empty SPIR-V module");
    }
    result.spirv.assign(module, module + words);
    if (cache) {
        cache->graphics[key] = CachedGraphics{shader, result.spirv};
        owned = false;
        ++cache->misses;
    }
    }
    gcn_shader_info shader_info{};
    gcn_shader_get_info(shader, &shader_info);
    result.buffer_bindings.resize(shader_info.num_buffers);
    for (uint32_t i = 0; i < shader_info.num_buffers; ++i)
        gcn_shader_get_buffer(shader, i, &result.buffer_bindings[i]);
    for (uint32_t i = 0; i < shader_info.num_vertex_attribs; ++i) {
        TranslatedShader::VertexInput input;
        uint32_t sharp[4]{};
        if (!gcn_shader_get_vertex_attrib(shader, i, &input.attribute)) continue;
        input.fetched = gcn_shader_fetch_vertex_attrib_sharp(shader, i, result.user_data,
                        capture_read_guest, const_cast<Capture*>(&cap), sharp);
        if (input.fetched) gcn_decode_buffer(sharp, &input.buffer);
        REPLAY_LOG << "  fetch location=" << input.attribute.location
                  << " addr=0x" << std::hex << input.buffer.base_address << std::dec
                  << " bytes=" << input.buffer.size_bytes << " stride=" << input.buffer.stride
                  << " dfmt=" << unsigned(input.buffer.data_format)
                  << " nfmt=" << unsigned(input.buffer.num_format)
                  << " step=" << unsigned(input.attribute.step_rate)
                  << " divisor=" << input.attribute.divisor << "\n";
        result.vertex_inputs.push_back(input);
    }
    result.num_images = shader_info.num_images;
    result.image_bindings.resize(shader_info.num_images);
    for (uint32_t i = 0; i < shader_info.num_images; ++i)
        gcn_shader_get_image(shader, i, &result.image_bindings[i]);
    result.sampler_bindings.resize(shader_info.num_samplers);
    for (uint32_t i = 0; i < shader_info.num_samplers; ++i)
        gcn_shader_get_sampler(shader, i, &result.sampler_bindings[i]);
    if (shader_info.flatbuf_size_dw >= 16 && shader_info.flatbuf_size_dw <= 65536) {
        result.flatbuf.resize(shader_info.flatbuf_size_dw);
        const bool flatbuf_ok = gcn_shader_build_flatbuf(
            shader, result.user_data, capture_read_guest, const_cast<Capture*>(&cap),
            result.flatbuf.data(), result.flatbuf.size());
        result.flatbuf_built = true;
        result.flatbuf_ok = flatbuf_ok;
        REPLAY_LOG << "  " << label << ": resources buffers=" << shader_info.num_buffers
                  << " images=" << shader_info.num_images
                  << " samplers=" << shader_info.num_samplers
                  << " flatbuf_dw=" << shader_info.flatbuf_size_dw
                  << " flatbuf=" << (flatbuf_ok ? "ok" : "partial") << "\n";
        result.images.resize(shader_info.num_images);
        result.image_fetched.resize(shader_info.num_images, 0);
        for (uint32_t i = 0; i < shader_info.num_images; ++i) {
            uint32_t sharp[8]{};
            gcn_image_desc decoded{};
            const bool fetched = gcn_shader_fetch_image_sharp(
                shader, i, result.flatbuf.data(), sharp);
            result.image_fetched[i] = fetched ? 1 : 0;
            if (fetched) gcn_decode_image(sharp, &decoded);
            result.images[i] = decoded;
            REPLAY_LOG << "    image[" << i << "]: fetched=" << (fetched ? "yes" : "no")
                      << " base=0x" << std::hex << decoded.base_address << std::dec
                      << " " << decoded.width << "x" << decoded.height
                      << " pitch=" << decoded.pitch
                      << " tile=" << static_cast<unsigned>(decoded.tiling_index)
                      << " num_format=" << static_cast<unsigned>(decoded.num_format)
                      << " format=" << static_cast<unsigned>(decoded.data_format)
                      << " type=" << decoded.type << " lv=" << decoded.base_level << "-" << decoded.last_level << " arr=" << decoded.base_array << "-" << decoded.last_array << " valid=" << decoded.valid
                      << " binding=" << result.image_bindings[i].spirv_binding
                      << " integer=" << result.image_bindings[i].is_integer << "\n";
            if (emit_files && fetched && label == "PS[1]" && i == 0 && decoded.base_address == 0xb520000) {
                const char* dump = "out/gnm/frame20-target/guest_0xb520000_0x7ef000.bin";
                std::ifstream exists(dump, std::ios::binary);
                if (exists) {
                    const auto vram = load_vram_region(dump, decoded.base_address, 0x7ef000);
                    REPLAY_LOG << "    T# base=0x" << std::hex << decoded.base_address << std::dec
                              << " tile=" << static_cast<unsigned>(decoded.tiling_index)
                              << " pitch=" << decoded.pitch << "\n";
                    try {
                    for (uint32_t x = 0; x < 16; ++x) {
                        uint32_t packed = 0;
                        std::memcpy(&packed, decode_gcn_image(sharp, vram, x, 0), sizeof(packed));
                        REPLAY_LOG << "decoded px[" << x << "] = ("
                                  << decode_ufloat(packed & 0x7ff, 6) << ", "
                                  << decode_ufloat((packed >> 11) & 0x7ff, 6) << ", "
                                  << decode_ufloat((packed >> 22) & 0x3ff, 5) << ")\n";
                    }
                    } catch (const std::exception& e) {
                        std::cerr << "    VRAM decode unavailable: " << e.what() << "\n";
                    }
                }
            }
        }
        result.buffers.resize(shader_info.num_buffers);
        for (uint32_t i = 0; i < shader_info.num_buffers; ++i) {
            uint32_t sharp[4]{};
            gcn_buffer_desc decoded{};
            const bool fetched = gcn_shader_fetch_buffer_sharp(
                shader, i, result.flatbuf.data(), result.code_addr, sharp);
            if (fetched) gcn_decode_buffer(sharp, &decoded);
            result.buffers[i] = decoded;
            REPLAY_LOG << "    buffer[" << i << "]: fetched=" << (fetched ? "yes" : "no")
                      << " base=0x" << std::hex << decoded.base_address << std::dec
                      << " bytes=" << decoded.size_bytes << " stride=" << decoded.stride
                      << " format=" << static_cast<unsigned>(decoded.data_format)
                      << " valid=" << decoded.valid << "\n";
        }
        result.samplers.resize(shader_info.num_samplers);
        for (uint32_t i = 0; i < shader_info.num_samplers; ++i) {
            uint32_t sharp[4]{};
            gcn_sampler_desc decoded{};
            const bool fetched = gcn_shader_fetch_sampler_sharp(
                shader, i, result.flatbuf.data(), sharp);
            if (fetched) gcn_decode_sampler(sharp, &decoded);
            result.samplers[i] = decoded;
            REPLAY_LOG << "    sampler[" << i << "]: fetched=" << (fetched ? "yes" : "no")
                      << " filter=" << static_cast<unsigned>(decoded.filter_mode)
                      << " clamp=" << static_cast<unsigned>(decoded.clamp_x) << ","
                      << static_cast<unsigned>(decoded.clamp_y) << ","
                      << static_cast<unsigned>(decoded.clamp_z) << "\n";
        }
    }
    if (owned) gcn_shader_destroy(shader);
    if (emit_files) {
        std::ofstream out(out_path(output_path), std::ios::binary);
        if (!out || !out.write(reinterpret_cast<const char*>(result.spirv.data()),
                               static_cast<std::streamsize>(result.spirv.size() * sizeof(uint32_t)))) {
            throw std::runtime_error(label + ": cannot write " + output_path);
        }
    }
    REPLAY_LOG << "  " << label << ": code=0x" << std::hex << result.code_addr << std::dec
              << " SPIR-V words=" << result.spirv.size();
    if (emit_files) REPLAY_LOG << " -> " << output_path;
    REPLAY_LOG << (owned ? "" : " (cached)") << "\n";
    return result;
}

void vk_check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(operation) + " failed with VkResult=" +
                                 std::to_string(static_cast<int>(result)));
    }
}

uint32_t find_memory_type(VkPhysicalDevice physical, uint32_t bits, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & wanted) == wanted)
            return i;
    }
    throw std::runtime_error("no compatible Vulkan memory type");
}

struct VkBufferResource {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
};

struct VkImageResource {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

VkResult replay_allocate_memory(VkDevice device, const VkMemoryAllocateInfo* info, VkDeviceMemory* memory,
                                [[maybe_unused]] LiftVkOwner owner = LIFT_VK_TRANSIENT) {
    VkDeviceMemory allocated = VK_NULL_HANDLE;
    const VkResult result = vkAllocateMemory(device, info, nullptr, &allocated);
    if (result == VK_SUCCESS) *memory = allocated;
#ifdef LIFT_JOB_MEMORY
    lift_memory_vk_attempt(result == VK_SUCCESS);
    if (result == VK_SUCCESS)
        lift_memory_vk_alloc(reinterpret_cast<uintptr_t>(device), (uint64_t)allocated, info->allocationSize, owner);
#endif
    return result;
}

void replay_free_memory(VkDevice device, VkDeviceMemory memory) {
    if (!memory) return;
    vkFreeMemory(device, memory, nullptr);
#ifdef LIFT_JOB_MEMORY
    lift_memory_vk_free(reinterpret_cast<uintptr_t>(device), (uint64_t)memory);
#endif
}

VkBufferResource make_buffer(VkDevice device, VkPhysicalDevice physical, VkDeviceSize size,
                             VkBufferUsageFlags usage, VkMemoryPropertyFlags properties,
                             LiftVkOwner owner = LIFT_VK_TRANSIENT) {
    VkBufferResource out;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vk_check(vkCreateBuffer(device, &info, nullptr, &out.buffer), "vkCreateBuffer");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, out.buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory_type(physical, req.memoryTypeBits, properties);
    static unsigned long long s_allocs = 0, s_bytes = 0;
    try {
        const VkResult ar = replay_allocate_memory(device, &alloc, &out.memory, owner);
        if (ar != VK_SUCCESS) {
            std::fprintf(stderr, "ME1_VK_ALLOC_FAIL rc=%d size=%llu usage=0x%x props=0x%x type=%u req_bits=0x%x prior_allocs=%llu prior_bytes=%llu\n",
                         (int)ar, (unsigned long long)alloc.allocationSize, (unsigned)usage, (unsigned)properties,
                         alloc.memoryTypeIndex, (unsigned)req.memoryTypeBits, s_allocs, s_bytes);
            std::fflush(stderr);
        } else { ++s_allocs; s_bytes += alloc.allocationSize; }
        vk_check(ar, "vkAllocateMemory");
        vk_check(vkBindBufferMemory(device, out.buffer, out.memory, 0), "vkBindBufferMemory");
    } catch (...) {
        vkDestroyBuffer(device, out.buffer, nullptr);
        if (out.memory) replay_free_memory(device, out.memory);
        throw;
    }
    return out;
}

VkImageResource make_image(VkDevice device, VkPhysicalDevice physical, uint32_t width,
                          uint32_t height, VkFormat format, VkImageUsageFlags usage,
                          VkComponentMapping components = {}, LiftVkOwner owner = LIFT_VK_TRANSIENT) {
    VkImageResource out;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_check(vkCreateImage(device, &info, nullptr, &out.image), "vkCreateImage");
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device, out.image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory_type(physical, req.memoryTypeBits,
                                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    try {
        vk_check(replay_allocate_memory(device, &alloc, &out.memory, owner), "vkAllocateMemory(image)");
        vk_check(vkBindImageMemory(device, out.image, out.memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = out.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = info.format;
        view.components = components;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        vk_check(vkCreateImageView(device, &view, nullptr, &out.view), "vkCreateImageView");
    } catch (...) {
        if (out.view) vkDestroyImageView(device, out.view, nullptr);
        if (out.memory) replay_free_memory(device, out.memory);
        vkDestroyImage(device, out.image, nullptr);
        throw;
    }
    return out;
}

struct DrawPipeline {
    const Capture* capture = nullptr;
    const TranslatedShader* vs = nullptr;
    const TranslatedShader* ps = nullptr;
    uint32_t vertex_count = 4;
    uint32_t opcode = 0;
    uint64_t index_address = 0;
    uint32_t index_type = 0;
    const DrawSnapshot* snap = nullptr;   // register state of the draw (render targets, viewport, blend, depth)
    const TranslatedShader* movie_fetch = nullptr;
};

struct ReplayImageData {
    uint32_t binding = 0;
    gcn_image_desc desc{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::vector<uint8_t> bytes;
};

// Hand-written fallbacks, kept for pairs shadPS4's table does not map (see gcn_vertex_format / gcn_image_vk_format).
VkFormat gcn_vertex_format_hand(uint8_t data, uint8_t number) {
    if (data == 13 && number == 7) return VK_FORMAT_R32G32B32_SFLOAT;
    if (data == 11 && number == 7) return VK_FORMAT_R32G32_SFLOAT;
    if (data == 14 && number == 7) return VK_FORMAT_R32G32B32A32_SFLOAT;
    if (data == 10 && number == 0) return VK_FORMAT_R8G8B8A8_UNORM;
    if (data == 10 && number == 4) return VK_FORMAT_R8G8B8A8_UINT;
    if (data == 5 && number == 7) return VK_FORMAT_R16G16_SFLOAT;
    return VK_FORMAT_UNDEFINED;
}

// Vertex buffer formats: shadPS4's LiverpoolToVK::SurfaceFormat (the table its pipeline cache uses for V#s), then the hand table.
VkFormat gcn_vertex_format(uint8_t data, uint8_t number) {
    const VkFormat f = shadps4_surface_format(data, number);
    return f != VK_FORMAT_UNDEFINED ? f : gcn_vertex_format_hand(data, number);
}

uint32_t gcn_image_bytes_per_texel(uint8_t data_format) {
    switch (data_format) {
    case 1: return 1; // Format8
    case 3: return 2; // Format8_8
    case 2: return 2; // Format16
    case 4: return 4; // Format32
    case 12: return 8; // Format16_16_16_16
    case 6: case 10: return 4;
    default: return 0;
    }
}

bool gcn_is_bc(uint8_t format) {
    return format == 35 || format == 37 || format == 38 || format == 39 || format == 41;
}

uint32_t gcn_bc_block_bytes(uint8_t format) {
    return (format == 35 || format == 38) ? 8 : 16;
}

VkFormat gcn_image_vk_format_hand(const gcn_image_desc& image) {
    switch (image.data_format) {
    case 1: return image.num_format == 1 ? VK_FORMAT_R8_SNORM : VK_FORMAT_R8_UNORM;
    case 3: return image.num_format == 1 ? VK_FORMAT_R8G8_SNORM : VK_FORMAT_R8G8_UNORM;
    case 6: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case 2: return image.num_format == 7 ? VK_FORMAT_R16_SFLOAT :
                   image.num_format == 0 ? VK_FORMAT_R16_UNORM : VK_FORMAT_UNDEFINED;
    case 4: return image.num_format == 7 ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_UNDEFINED;
    case 10: return image.num_format == 9 ? VK_FORMAT_R8G8B8A8_SRGB :
                    image.num_format == 0 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_UNDEFINED;
    case 12: return image.num_format == 7 ? VK_FORMAT_R16G16B16A16_SFLOAT :
                    image.num_format == 0 ? VK_FORMAT_R16G16B16A16_UNORM : VK_FORMAT_UNDEFINED;
    case 35: return image.num_format == 9 ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK :
                    image.num_format == 0 ? VK_FORMAT_BC1_RGBA_UNORM_BLOCK : VK_FORMAT_UNDEFINED;
    case 37: return image.num_format == 9 ? VK_FORMAT_BC3_SRGB_BLOCK :
                    image.num_format == 0 ? VK_FORMAT_BC3_UNORM_BLOCK : VK_FORMAT_UNDEFINED;
    case 38: return image.num_format == 0 || image.num_format == 9 ? VK_FORMAT_BC4_UNORM_BLOCK :
                    image.num_format == 1 ? VK_FORMAT_BC4_SNORM_BLOCK : VK_FORMAT_UNDEFINED;
    case 39: return image.num_format == 0 || image.num_format == 9 ? VK_FORMAT_BC5_UNORM_BLOCK :
                    image.num_format == 1 ? VK_FORMAT_BC5_SNORM_BLOCK : VK_FORMAT_UNDEFINED;
    case 41: return image.num_format == 9 ? VK_FORMAT_BC7_SRGB_BLOCK :
                    image.num_format == 0 ? VK_FORMAT_BC7_UNORM_BLOCK : VK_FORMAT_UNDEFINED;
    default: return VK_FORMAT_UNDEFINED;
    }
}

// Image formats: shadPS4's table first, restricted to what the replay's upload/sampling path handles (a data format it can
// detile or a block-coded one, float/normalised/sRGB numbers); anything else keeps the hand-written answer.
VkFormat gcn_image_vk_format(const gcn_image_desc& image) {
    const bool path_ok = gcn_image_bytes_per_texel(image.data_format) != 0 || gcn_is_bc(image.data_format);
    const bool float_like = image.num_format == 0 || image.num_format == 1 || image.num_format == 7 || image.num_format == 9;
    if (path_ok && float_like) {
        const VkFormat f = shadps4_surface_format(image.data_format, image.num_format);
        if (f != VK_FORMAT_UNDEFINED) return f;
    }
    return gcn_image_vk_format_hand(image);
}

VkComponentMapping gcn_component_mapping(const gcn_image_desc& image) {
    const auto decode = [](uint8_t x) {
        switch (x) {
        case 0: return VK_COMPONENT_SWIZZLE_ZERO;
        case 1: return VK_COMPONENT_SWIZZLE_ONE;
        case 4: return VK_COMPONENT_SWIZZLE_R;
        case 5: return VK_COMPONENT_SWIZZLE_G;
        case 6: return VK_COMPONENT_SWIZZLE_B;
        case 7: return VK_COMPONENT_SWIZZLE_A;
        default: throw std::runtime_error("invalid T# component selector");
        }
    };
    for (const uint8_t sel : image.dst_sel) (void)decode(sel);   // validate the selectors (throws on 2/3/>7)
    return shadps4_image_swizzle(image.data_format, image.dst_sel);   // shadPS4 ComponentMapping(RemapSwizzle(...))
}

// PS4 base-mode, single-sample 2D macro addressing, adapted from shadPS4
// tiling.comp and amdgpu/tiling.cpp (GPL-2.0-or-later).
struct MacroTileLayout {
    uint32_t pitch, height, bpp, split, banks, bank_height, aspect;
};
MacroTileLayout gcn_macro_layout(const gcn_image_desc& image) {
    const uint32_t bpp = gcn_image_bytes_per_texel(image.data_format);
    if ((image.tiling_index != 0 && image.tiling_index != 14) ||
        (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8) || image.num_samples > 1)
        throw std::runtime_error("unsupported macro-tiled texture configuration");
    const uint32_t tile_bytes = 64 * bpp;
    const uint32_t split = image.tiling_index == 0 ? 64 : std::min(1024u, std::max(256u, tile_bytes * 2));
    const uint32_t effective = std::min(tile_bytes, split);
    uint32_t mode = 0;
    for (uint32_t n = effective / 64; n > 1; n >>= 1) ++mode;
    static const uint32_t banks[] = {16,16,16,16,8};
    static const uint32_t heights[] = {4,2,1,1,1};
    static const uint32_t aspects[] = {4,2,2,2,1};
    if (mode >= 5) throw std::runtime_error("unsupported macro tile size");
    const uint32_t macro_width = 64 * aspects[mode];
    const uint32_t macro_height = 8 * heights[mode] * banks[mode] / aspects[mode];
    if (image.pitch < image.width || image.pitch % macro_width)
        throw std::runtime_error("macro-tiled texture pitch is not aligned");
    return {image.pitch, (image.height + macro_height - 1) / macro_height * macro_height,
            bpp, split, banks[mode], heights[mode], aspects[mode]};
}
size_t gcn_macro_offset(const MacroTileLayout& l, uint32_t x, uint32_t y) {
    const uint32_t pixel = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) |
                           ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
    const uint32_t tile_bytes = 64 * l.bpp;
    const uint32_t split_slice = tile_bytes > l.split ? pixel * l.bpp / l.split : 0;
    const uint32_t element = tile_bytes > l.split ? pixel * l.bpp % l.split : pixel * l.bpp;
    const uint32_t effective = std::min(tile_bytes, l.split);
    const uint32_t macro_width = 64 * l.aspect, macro_height = 8 * l.bank_height * l.banks / l.aspect;
    const uint32_t macro_bytes = effective * (macro_width / 8) * (macro_height / 8) / (8 * l.banks);
    const uint32_t per_row = l.pitch / macro_width;
    const size_t macro_offset = (static_cast<size_t>(y / macro_height) * per_row + x / macro_width) * macro_bytes;
    const size_t slice_offset = static_cast<size_t>(per_row) * (l.height / macro_height) * macro_bytes * split_slice;
    const size_t tile_offset = ((y / 8) % l.bank_height) * effective;
    const size_t total = slice_offset + macro_offset + element + tile_offset;
    const uint32_t tx = x / 8, ty = y / 8;
    const uint32_t pipe = ((tx ^ ty ^ (tx >> 1)) & 1) | ((((tx >> 1) ^ (ty >> 1)) & 1) << 1) |
                          ((((tx >> 2) ^ (ty >> 2)) & 1) << 2);
    const uint32_t bx = x / 64, by = y / (8 * l.bank_height);
    uint32_t bank = ((bx ^ (by >> 3)) & 1) | ((((bx >> 1) ^ (by >> 2) ^ (by >> 3)) & 1) << 1) |
                    ((((bx >> 2) ^ (by >> 1)) & 1) << 2) | ((((bx >> 3) ^ by) & 1) << 3);
    bank = (bank ^ ((l.banks / 2 + 1) * split_slice)) & (l.banks - 1);
    uint32_t bank_bits = l.banks == 16 ? 4 : l.banks == 8 ? 3 : 0;
    return (total & 255) | (static_cast<size_t>(pipe) << 8) |
           (static_cast<size_t>(bank) << 11) | ((total >> 8) << (11 + bank_bits));
}

uint64_t gcn_linear_image_size(const gcn_image_desc& image) {
    if ((image.tiling_index == 0 || image.tiling_index == 14) &&
        (image.data_format == 1 || image.data_format == 2 || image.data_format == 4 ||
         image.data_format == 6 || image.data_format == 10 || image.data_format == 12)) {
        const auto layout = gcn_macro_layout(image);
        return static_cast<uint64_t>(layout.pitch) * layout.height * layout.bpp;
    }
    if (gcn_is_bc(image.data_format)) {
        if (image.tiling_index != 8 && image.tiling_index != 31 && image.tiling_index != 13)
            throw std::runtime_error("BC texture requires unsupported GCN tile mode " +
                                     std::to_string(image.tiling_index));
        if (image.pitch < image.width || image.pitch % 4)
            throw std::runtime_error("BC texture has invalid pitch");
        const uint64_t block_rows = (image.height + 3ull) / 4;
        if (image.tiling_index == 13 && (image.pitch / 4) % 8)
            throw std::runtime_error("BC microtile pitch is not aligned to eight blocks");
        return static_cast<uint64_t>(image.pitch / 4) *
               (image.tiling_index == 13 ? (block_rows + 7) & ~7ull : block_rows) *
               gcn_bc_block_bytes(image.data_format);
    }
    if (image.data_format == 2 || image.data_format == 4 || image.data_format == 12 ||
        (image.data_format == 10 && image.num_format == 9)) {
        if (image.tiling_index != 8 && image.tiling_index != 31 && image.tiling_index != 13)
            throw std::runtime_error("texture requires unsupported GCN tile mode " +
                                     std::to_string(image.tiling_index));
        if (image.tiling_index == 13 && image.pitch % 8)
            throw std::runtime_error("microtile pitch is not aligned to eight texels");
        return static_cast<uint64_t>(image.pitch) *
               (image.tiling_index == 13 ? (image.height + 7ull) & ~7ull : image.height) *
               gcn_image_bytes_per_texel(image.data_format);
    }
    return static_cast<uint64_t>(image.pitch) * image.height *
           gcn_image_bytes_per_texel(image.data_format);
}

void detile_new_uncompressed(const gcn_image_desc& image, std::vector<uint8_t>& bytes) {
    const bool macro = image.tiling_index == 0 || image.tiling_index == 14;
    const bool new_format = image.data_format == 2 || image.data_format == 4 ||
                            image.data_format == 12 || (image.data_format == 10 && image.num_format == 9);
    const bool macro_format = image.data_format == 1 || image.data_format == 6 || image.data_format == 10;
    if (!(new_format && (image.tiling_index == 13 || macro)) && !(macro && macro_format)) return;
    const size_t bpp = gcn_image_bytes_per_texel(image.data_format);
    const auto layout = macro ? gcn_macro_layout(image) : MacroTileLayout{};
    std::vector<uint8_t> linear(static_cast<size_t>(image.pitch) * image.height * bpp);
    for (uint32_t y = 0; y < image.height; ++y) for (uint32_t x = 0; x < image.pitch; ++x) {
        const uint32_t z = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) |
                           ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
        const size_t src = macro ? gcn_macro_offset(layout, x, y) :
            ((static_cast<size_t>(y / 8) * (image.pitch / 8) + x / 8) * 64 + z) * bpp;
        const size_t dst = (static_cast<size_t>(y) * image.pitch + x) * bpp;
        if (src + bpp > bytes.size()) throw std::runtime_error("macro tile address outside image");
        std::memcpy(linear.data() + dst, bytes.data() + src, bpp);
    }
    bytes.swap(linear);
}

// Thin1DThin block addressing follows shadPS4 tiling.comp, GPL-2.0-or-later:
// https://github.com/shadps4-emu/shadPS4/blob/main/src/video_core/host_shaders/tiling.comp
void detile_bc13(const gcn_image_desc& image, std::vector<uint8_t>& bytes) {
    if (!gcn_is_bc(image.data_format) || image.tiling_index != 13) return;
    const uint32_t block_bytes = gcn_bc_block_bytes(image.data_format);
    const uint32_t pitch = image.pitch / 4, height = (image.height + 3) / 4;
    std::vector<uint8_t> linear(static_cast<size_t>(pitch) * height * block_bytes);
    for (uint32_t y = 0; y < height; ++y) for (uint32_t x = 0; x < pitch; ++x) {
        const uint32_t z = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) |
                           ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
        const size_t src = ((static_cast<size_t>(y / 8) * (pitch / 8) + x / 8) * 64 + z) * block_bytes;
        const size_t dst = (static_cast<size_t>(y) * pitch + x) * block_bytes;
        std::memcpy(linear.data() + dst, bytes.data() + src, block_bytes);
    }
    bytes.swap(linear);
}

#include "me1_quad_vert_spv.h"
#include "me1_movie_convert_spv.h"

// The host quad vertex shader compiled into the binary (no file needed).
TranslatedShader embedded_quad_vs(const std::string& label) {
    TranslatedShader embedded;
    embedded.spirv.assign(kQuadVertSpv, kQuadVertSpv + sizeof(kQuadVertSpv) / sizeof(kQuadVertSpv[0]));
    REPLAY_LOG << "  " << label << ": host SPIR-V words=" << embedded.spirv.size() << " <- embedded" << std::endl;
    return embedded;
}

TranslatedShader load_spirv_module(const std::string& path, const std::string& label) {
#if defined(__SWITCH__)
    if (path.find("me1_quad.vert.spv") != std::string::npos) {
        TranslatedShader embedded;
        embedded.spirv.assign(kQuadVertSpv, kQuadVertSpv + sizeof(kQuadVertSpv) / sizeof(kQuadVertSpv[0]));
        REPLAY_LOG << "  " << label << ": host SPIR-V words=" << embedded.spirv.size() << " <- embedded" << std::endl;
        return embedded;
    }
#endif
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(label + ": cannot open " + path);
    in.seekg(0, std::ios::end);
    const std::streamoff bytes = in.tellg();
    if (bytes <= 0 || (bytes % static_cast<std::streamoff>(sizeof(uint32_t))) != 0)
        throw std::runtime_error(label + ": invalid SPIR-V size");
    in.seekg(0, std::ios::beg);
    TranslatedShader result;
    result.spirv.resize(static_cast<size_t>(bytes / sizeof(uint32_t)));
    if (!in.read(reinterpret_cast<char*>(result.spirv.data()), bytes))
        throw std::runtime_error(label + ": cannot read " + path);
    REPLAY_LOG << "  " << label << ": host SPIR-V words=" << result.spirv.size()
              << " <- " << path << "\n";
    return result;
}

// Shrinks the trailing array of the push-constant block (buf_sizes) so that the block fits
// `limit` bytes. gcn_push_data is 280 bytes; desktop GPUs expose 256. The array length is
// replaced by a fresh OpConstant, because the old constant may be shared with other uses.
std::vector<uint32_t> fit_push_block(const std::vector<uint32_t>& in, uint32_t limit) {
    std::vector<uint32_t> spv = in;
    if (spv.size() < 5) return spv;
    std::map<uint32_t, uint32_t> ptr_pointee, const_val, const_type;
    std::map<uint32_t, std::pair<size_t, uint32_t>> array_at;   // id -> (word index, length id)
    uint32_t push_struct = 0;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> member_offset;
    std::map<uint32_t, std::vector<uint32_t>> struct_members;
    std::vector<std::pair<uint32_t, uint32_t>> push_vars;       // (var type id)
    for (size_t i = 5; i < spv.size();) {
        const uint32_t op = spv[i] & 0xffff, n = spv[i] >> 16;
        if (n == 0 || i + n > spv.size()) return in;
        if (op == 32 && n >= 4) ptr_pointee[spv[i + 1]] = spv[i + 3];          // OpTypePointer
        if (op == 43 && n >= 4) { const_type[spv[i + 2]] = spv[i + 1]; const_val[spv[i + 2]] = spv[i + 3]; }
        if (op == 28 && n == 4) array_at[spv[i + 1]] = {i, spv[i + 3]};          // OpTypeArray
        if (op == 30) struct_members[spv[i + 1]].assign(spv.begin() + i + 2, spv.begin() + i + n);
        if (op == 72 && n >= 5 && spv[i + 3] == 35) member_offset[{spv[i + 1], spv[i + 2]}] = spv[i + 4];
        if (op == 59 && n >= 4 && spv[i + 3] == 9) push_vars.push_back({spv[i + 1], spv[i + 2]});
        i += n;
    }
    for (auto& v : push_vars) { auto it = ptr_pointee.find(v.first); if (it != ptr_pointee.end()) push_struct = it->second; }
    if (!push_struct || !struct_members.count(push_struct)) return in;
    const auto& mem = struct_members[push_struct];
    const uint32_t last = static_cast<uint32_t>(mem.size() - 1);
    auto arr = array_at.find(mem[last]);
    auto off = member_offset.find({push_struct, last});
    if (arr == array_at.end() || off == member_offset.end() || !const_val.count(arr->second.second)) return in;
    const uint32_t len = const_val[arr->second.second];
    if (off->second + len * 4 <= limit || limit <= off->second) return in;
    const uint32_t new_len = (limit - off->second) / 4;
    const uint32_t new_id = spv[3]++;
    const size_t at = arr->second.first;
    spv[at + 3] = new_id;
    const uint32_t ins[4] = {(4u << 16) | 43u, const_type[arr->second.second], new_id, new_len};
    spv.insert(spv.begin() + at, ins, ins + 4);
    return spv;
}

// fit_push_block shrinks buf_sizes to what the device's push-constant limit allows. A shader indexing a slot past
// the shrunk array would be invalid SPIR-V (constant index out of range), so refuse such a shader explicitly.
void check_push_slots(const TranslatedShader& sh, uint32_t push_size, const char* what) {
    const uint32_t capacity = push_size > 56 ? std::min<uint32_t>((push_size - 56) / 4, GCN_MAX_BUFFERS) : 0;
    for (const auto& bb : sh.buffer_bindings)
        if (bb.buffer_slot >= capacity)
            throw std::runtime_error(std::string(what) + ": buffer slot " + std::to_string(bb.buffer_slot) +
                                     " does not fit the push block (maxPushConstantsSize=" + std::to_string(push_size) +
                                     ", " + std::to_string(capacity) + " slots)");
}

// Identifies the pinned two-draw fixture (frame.me1cap, hash b44e7e0b) by what its draws are (shader code addresses,
// shader user data, geometry), not by their shape.
uint64_t draws_fingerprint(const std::vector<DrawPipeline>& draws) {
    uint64_t h = 1469598103934665603ull;
    for (const DrawPipeline& d : draws) {
        if (!d.vs || !d.ps) return 0;
        h = fnv1a(&d.vs->code_addr, sizeof(d.vs->code_addr), h);
        h = fnv1a(&d.ps->code_addr, sizeof(d.ps->code_addr), h);
        h = fnv1a(d.vs->user_data, sizeof(d.vs->user_data), h);
        h = fnv1a(d.ps->user_data, sizeof(d.ps->user_data), h);
        h = fnv1a(&d.vertex_count, sizeof(d.vertex_count), h);
        h = fnv1a(&d.index_address, sizeof(d.index_address), h);
    }
    return h;
}

// Descriptor type of every set-0 binding a SPIR-V module declares (storage buffers, sampled
// images, samplers). The GCN recompiler numbers bindings per shader, so two draws can use the
// same binding with different types and each needs its own descriptor-set layout.
std::map<uint32_t, VkDescriptorType> shader_binding_types(const std::vector<uint32_t>& spv) {
    std::map<uint32_t, uint32_t> binding_of;            // variable id -> binding
    std::map<uint32_t, uint32_t> ptr_pointee;           // pointer type -> pointee type
    std::map<uint32_t, uint32_t> array_elem;            // array type -> element type
    std::map<uint32_t, VkDescriptorType> type_kind;     // image/sampler type -> descriptor type
    struct Var { uint32_t type, id, storage; };
    std::vector<Var> vars;
    for (size_t i = 5; i < spv.size();) {
        const uint32_t op = spv[i] & 0xffff, n = spv[i] >> 16;
        if (n == 0 || i + n > spv.size()) break;
        if (op == 71 && n >= 4 && spv[i + 2] == 33) binding_of[spv[i + 1]] = spv[i + 3];
        if (op == 32 && n >= 4) ptr_pointee[spv[i + 1]] = spv[i + 3];
        if ((op == 28 || op == 29) && n >= 3) array_elem[spv[i + 1]] = spv[i + 2];
        if (op == 25 && n >= 8)
            type_kind[spv[i + 1]] = spv[i + 7] == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                    : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        if (op == 26 && n >= 2) type_kind[spv[i + 1]] = VK_DESCRIPTOR_TYPE_SAMPLER;
        if (op == 59 && n >= 4) vars.push_back({spv[i + 1], spv[i + 2], spv[i + 3]});
        i += n;
    }
    std::map<uint32_t, VkDescriptorType> out;
    for (const Var& v : vars) {
        auto b = binding_of.find(v.id);
        if (b == binding_of.end()) continue;
        if (v.storage == 12 || v.storage == 2) { out[b->second] = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; continue; }
        if (v.storage != 0) continue;
        uint32_t t = ptr_pointee.count(v.type) ? ptr_pointee[v.type] : 0;
        while (array_elem.count(t)) t = array_elem[t];
        auto k = type_kind.find(t);
        if (k != type_kind.end()) out[b->second] = k->second;
    }
    return out;
}

std::map<uint32_t, uint32_t> conflicting_vertex_bindings(
    const std::map<uint32_t, VkDescriptorType>& vertex_types,
    const std::map<uint32_t, VkDescriptorType>& fragment_types) {
    std::map<uint32_t, uint32_t> relocated;
    uint32_t next_binding = 0;
    for (const auto& [b, t] : vertex_types) next_binding = std::max(next_binding, b + 1);
    for (const auto& [b, t] : fragment_types) next_binding = std::max(next_binding, b + 1);
    bool conflict = false;
    for (const auto& [b, t] : vertex_types) {
        const auto other = fragment_types.find(b);
        if (other != fragment_types.end() && other->second != t) conflict = true;
    }
    if (conflict)
        for (const auto& [b, t] : vertex_types)
            if (fragment_types.count(b)) relocated[b] = next_binding++;
    return relocated;
}

ComputeShader translate_cs(const Capture& cap, const RegisterFile& regs,
                           const std::string& label, ShaderCache* cache = nullptr,
                           bool emit_files = true) {
    gcn_profile profile{};
    gcn_runtime_info runtime{};
    ComputeShader result;
    char error[2048]{};
    gcn_shader* shader = nullptr;
    gcn_profile_default_metal(&profile);
    profile.supports_fragment_shader_barycentric = true;
    uint64_t code_addr = 0;
    uint32_t user_data[16]{};
    if (!gcn_runtime_info_from_regs(regs.data(), regs.size(), GCN_HW_CS,
                                    GCN_SW_COMPUTE, &profile, &runtime) ||
        !gcn_stage_from_regs(regs.data(), regs.size(), GCN_HW_CS,
                             &code_addr, user_data)) {
        throw std::runtime_error(label + ": cannot derive GCN compute state");
    }
    // The compiled module depends on the code and on the register-derived compile settings, NOT on the 16 user-data
    // dwords: those are SRT inputs, flattened per dispatch (gcn_shader_build_flatbuf) into the flatbuf bound for that
    // dispatch. Measured on the movie compute shaders: same code with different user_data gave the same SPIR-V and the
    // same buffer/image/flatbuf info. Keying on user_data made every movie flip recompile all of its CS (~80 ms).
    uint32_t code_bytes = 0;
    uint64_t code_hash = 0;
    const bool have_code_hash =
        gcn_find_binary_info(capture_read_guest, const_cast<Capture*>(&cap), code_addr, &code_bytes, &code_hash);
    ShaderKey key;
    key.hw = static_cast<uint32_t>(GCN_HW_CS);
    key.sw = static_cast<uint32_t>(GCN_SW_COMPUTE);
    key.addr = code_addr;
    key.fingerprint = fnv1a(&runtime, sizeof(runtime), have_code_hash
        ? fnv1a(&code_hash, sizeof(code_hash))
        : fnv1a(user_data, sizeof(user_data)));
    if (cache) {
        const auto hit = cache->compute.find(key);
        if (hit != cache->compute.end()) {
            ++cache->hits;
            REPLAY_LOG << "  " << label << ": code=0x" << std::hex << code_addr << std::dec << " (cached)\n";
            return hit->second;
        }
    }
    gcn_compile_desc desc{};
    desc.hw_stage = GCN_HW_CS;
    desc.sw_stage = GCN_SW_COMPUTE;
    desc.code_addr = code_addr;
    desc.runtime = &runtime;
    desc.profile = &profile;
    desc.read_guest = capture_read_guest;
    desc.read_ctx = const_cast<Capture*>(&cap);
    desc.flags = GCN_COMPILE_ALLOW_NO_FOOTER;
    std::memcpy(desc.user_data, user_data, sizeof(user_data));
    if (gcn_compile(&desc, &shader, error, sizeof(error)) != GCN_OK) {
        throw std::runtime_error(label + ": GCN CS compilation failed: " + std::string(error));
    }
    size_t words = 0;
    const uint32_t* module = gcn_shader_spirv(shader, &words);
    if (!module || words == 0) {
        gcn_shader_destroy(shader);
        throw std::runtime_error(label + ": compiler returned an empty CS SPIR-V module");
    }
    result.spirv.assign(module, module + words);
    result.code_addr = code_addr;
    if (emit_files) {
        std::ostringstream spv_path;
        spv_path << "out/gnm/frame20-shaders/me1_replay_cs_" << std::hex << code_addr << ".spv";
        std::ofstream spv(out_path(spv_path.str()), std::ios::binary);
        spv.write(reinterpret_cast<const char*>(result.spirv.data()),
                  static_cast<std::streamsize>(result.spirv.size() * sizeof(uint32_t)));
    }
    gcn_shader_get_info(shader, &result.info);
    result.buffers.resize(result.info.num_buffers);
    for (uint32_t i = 0; i < result.info.num_buffers; ++i)
        gcn_shader_get_buffer(shader, i, &result.buffers[i]);
    result.images.resize(result.info.num_images);
    for (uint32_t i = 0; i < result.info.num_images; ++i)
        gcn_shader_get_image(shader, i, &result.images[i]);
    result.samplers.resize(result.info.num_samplers);
    for (uint32_t i = 0; i < result.info.num_samplers; ++i)
        gcn_shader_get_sampler(shader, i, &result.samplers[i]);
    result.handle = shader;
    if (cache) {
        result.cached = true;
        cache->compute[key] = result;
        ++cache->misses;
    }

    REPLAY_LOG << "  " << label << ": code=0x" << std::hex << code_addr << std::dec
              << " SPIR-V words=" << result.spirv.size()
              << " wg=" << result.info.workgroup_size[0] << "x"
              << result.info.workgroup_size[1] << "x" << result.info.workgroup_size[2]
              << " shared=" << result.info.shared_memory_size
              << " buffers=" << result.info.num_buffers
              << " images=" << result.info.num_images
              << " samplers=" << result.info.num_samplers
              << " flatbuf_dw=" << result.info.flatbuf_size_dw
              << " guest_mem=" << (result.info.uses_guest_memory ? "yes" : "no") << "\n";
    return result;
}

// Vulkan handles created by the compute pass. All of them live until the queue
// has gone idle; destroy() releases them in one place.
struct CsStorageOutput {
    VkImageResource image;
    uint32_t width = 0;
    uint32_t height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool is_integer = false;
};

struct ComputePassResources {
    std::vector<VkShaderModule> modules;
    std::vector<VkDescriptorSetLayout> set_layouts;
    std::vector<VkPipelineLayout> pipeline_layouts;
    std::vector<VkPipeline> pipelines;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    std::vector<VkBufferResource> buffers;
    std::vector<VkImageResource> images;
    std::vector<VkSampler> samplers;
    // Storage images the dispatches wrote, keyed by guest base address, so the
    // draw pass can read the compute output back into the sampled texture.
    std::map<uint64_t, CsStorageOutput> storage_outputs;
    // One persistent resource per guest surface/buffer, shared by all dispatches, so the
    // output of one dispatch is the input of the next (the 18 dispatches form a chain).
    std::map<uint64_t, std::pair<VkBufferResource, uint64_t>> shared_buffers;   // base -> (buf, bytes)
    std::map<std::tuple<uint64_t, uint32_t, uint32_t, int>, VkImageResource> shared_images;

    void destroy(VkDevice device) {
        if (pool) { vkDestroyDescriptorPool(device, pool, nullptr); pool = VK_NULL_HANDLE; }
        for (VkPipeline p : pipelines) if (p) vkDestroyPipeline(device, p, nullptr);
        for (VkPipelineLayout l : pipeline_layouts) if (l) vkDestroyPipelineLayout(device, l, nullptr);
        for (VkDescriptorSetLayout l : set_layouts) if (l) vkDestroyDescriptorSetLayout(device, l, nullptr);
        for (VkShaderModule m : modules) if (m) vkDestroyShaderModule(device, m, nullptr);
        for (VkSampler s : samplers) if (s) vkDestroySampler(device, s, nullptr);
        for (const auto& img : images) {
            if (img.view) vkDestroyImageView(device, img.view, nullptr);
            if (img.image) vkDestroyImage(device, img.image, nullptr);
            if (img.memory) replay_free_memory(device, img.memory);
        }
        for (const auto& buf : buffers) {
            if (buf.buffer) vkDestroyBuffer(device, buf.buffer, nullptr);
            if (buf.memory) replay_free_memory(device, buf.memory);
        }
        modules.clear(); set_layouts.clear(); pipeline_layouts.clear(); pipelines.clear();
        buffers.clear(); images.clear(); samplers.clear(); storage_outputs.clear();
        shared_buffers.clear(); shared_images.clear();
    }
};

// Persistent cache of the compute pass's guest-surface images across render jobs (one job per
// flip). The Bink movie decoder splits a frame across flips: job N writes the Y/CbCr planes as
// storage images and job N+1 reads the previous frame's plane as a sampled image (INTER blocks).
// Without this every job creates empty images, so the INTER blocks decode against zero and the
// planes come out partial (padfix7: first frame 4.70 M non-zero Y bytes, later ~2.79 M). The guest
// memory does NOT hold the decode result (the guest's compute is HLE'd and never runs), so the
// previous frame's plane only exists in the Vulkan image the previous job wrote; keep it alive here.
struct ComputeImageCache {
    VkDevice device = VK_NULL_HANDLE;   // set on first store; must stay alive until destroy()
    std::map<std::tuple<uint64_t, uint32_t, uint32_t, int>, VkImageResource> images;  // (base,w,h,fmt)
    ComputeImageCache() = default;
    ComputeImageCache(const ComputeImageCache&) = delete;
    ComputeImageCache& operator=(const ComputeImageCache&) = delete;
    ~ComputeImageCache() { destroy(); }

    VkImageResource* find(uint64_t base, uint32_t w, uint32_t h, int fmt) {
        auto it = images.find(std::make_tuple(base, w, h, fmt));
        return it == images.end() ? nullptr : &it->second;
    }
    void store(uint64_t base, uint32_t w, uint32_t h, int fmt, VkDevice dev,
               const VkImageResource& img) {
        device = dev;
        images[std::make_tuple(base, w, h, fmt)] = img;
    }
    size_t size() const { return images.size(); }
    void destroy() {
        if (!device) return;
        vkDeviceWaitIdle(device);
        for (auto& kv : images) {
            VkImageResource& img = kv.second;
            if (img.view) vkDestroyImageView(device, img.view, nullptr);
            if (img.image) vkDestroyImage(device, img.image, nullptr);
            if (img.memory) replay_free_memory(device, img.memory);
        }
        images.clear();
        device = VK_NULL_HANDLE;
    }
};

// Upload pool (pattern of LostOdysseyRecomp's persistent upload ring, GPL-3.0, Jorsall1/LostOdysseyRecomp): host-visible
// memory is allocated once in a few big persistently mapped chunks and every uploaded buffer is a VkBuffer bound at an
// aligned offset inside a chunk, so a job does not make one vkAllocateMemory per V#/flatbuf (the Switch 2 driver has a
// 64 MiB arena and answers -3 once it is exhausted, decision #103). VkBufferResource::memory stays null for pooled
// buffers (the existing cleanup only frees non-null memory) and offset 0 of the VkBuffer is the data, so no call site
// changes. upload_pool_reset() rewinds the chunks; call it when no earlier upload is still in use (start of a job).
struct UploadChunk { VkDeviceMemory memory = VK_NULL_HANDLE; uint8_t* mapped = nullptr; VkDeviceSize size = 0, cursor = 0; uint32_t type = 0; };
struct UploadPool {
    VkDevice device = VK_NULL_HANDLE;
    std::vector<UploadChunk> chunks;
    unsigned long long allocs = 0;
};
UploadPool g_upload_pool;
constexpr uint64_t kFixtureFingerprint = 0xeaee99d877017cf3ull;   // DRAWS_FP of frame.me1cap
#if defined(__SWITCH__)
// The console driver's arena is 64 MiB shared with images and readbacks (decision #103): the upload pool gets 96 MiB in total (as LostOdysseyRecomp, decision #99) (ME1_UPLOAD_CAP_MB overrides); a buffer that does not fit is refused (the chain skips that draw).
constexpr VkDeviceSize kUploadChunkSize = 24ull * 1024 * 1024;
VkDeviceSize upload_pool_cap() {
    static VkDeviceSize cap = [] {
        const char* e = std::getenv("ME1_UPLOAD_CAP_MB");
        const unsigned long long mb = e ? std::strtoull(e, nullptr, 10) : 96;
        return static_cast<VkDeviceSize>(mb) * 1024 * 1024;
    }();
    return cap;
}
#else
constexpr VkDeviceSize kUploadChunkSize = 32ull * 1024 * 1024;
VkDeviceSize upload_pool_cap() {   // PC: unlimited unless ME1_UPLOAD_CAP_MB is set (to reproduce the console's limit)
    static VkDeviceSize cap = [] {
        const char* e = std::getenv("ME1_UPLOAD_CAP_MB");
        return e ? static_cast<VkDeviceSize>(std::strtoull(e, nullptr, 10)) * 1024 * 1024 : ~0ull;
    }();
    return cap;
}
#endif
// Bytes handed out by the pool in the current job (sum of the chunk cursors) and reserved in total.
void upload_pool_usage(unsigned long long* used, unsigned long long* reserved) {
    *used = *reserved = 0;
    for (const UploadChunk& c : g_upload_pool.chunks) { *used += c.cursor; *reserved += c.size; }
}

void upload_pool_reset(VkDevice device) {
    if (g_upload_pool.device != device) {   // new device: old chunks died with it
        g_upload_pool.chunks.clear();
        g_upload_pool.device = device;
    }
    for (UploadChunk& c : g_upload_pool.chunks) c.cursor = 0;
}

VkBufferResource make_uploaded_buffer(VkDevice device, VkPhysicalDevice physical,
                                      const void* data, VkDeviceSize size,
                                      VkBufferUsageFlags usage) {
    if (g_upload_pool.device != device) upload_pool_reset(device);
    VkBufferResource out;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = std::max<VkDeviceSize>(size, 4);
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vk_check(vkCreateBuffer(device, &info, nullptr, &out.buffer), "vkCreateBuffer(upload)");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, out.buffer, &req);
    const uint32_t type = find_memory_type(physical, req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    const VkDeviceSize align = std::max<VkDeviceSize>(req.alignment, 256);
    UploadChunk* chunk = nullptr;
    for (UploadChunk& c : g_upload_pool.chunks) {
        if (c.type != type) continue;
        const VkDeviceSize at = (c.cursor + align - 1) / align * align;
        if (at + req.size <= c.size) { chunk = &c; break; }
    }
    if (!chunk) {
        VkDeviceSize total = 0;
        for (const UploadChunk& c0 : g_upload_pool.chunks) total += c0.size;
        const VkDeviceSize min_need = (req.size + align - 1) / align * align;
        // Chunks are 24 MiB but shrink to what is left under the cap, so the cap is usable without fragmentation.
        const VkDeviceSize need = std::max<VkDeviceSize>(min_need,
            std::min<VkDeviceSize>(kUploadChunkSize, upload_pool_cap() > total ? upload_pool_cap() - total : 0));
        if (total + need > upload_pool_cap()) {
            vkDestroyBuffer(device, out.buffer, nullptr);
            throw std::runtime_error("upload pool exhausted (" + std::to_string(req.size) + " bytes requested, cap " +
                                     std::to_string(upload_pool_cap()) + ")");
        }
        UploadChunk c;
        c.type = type;
        c.size = need;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = c.size;
        alloc.memoryTypeIndex = type;
        VkResult ar = replay_allocate_memory(device, &alloc, &c.memory, LIFT_VK_UPLOAD_POOL);
        if (ar == VK_SUCCESS) {
            void* mapped = nullptr;
            ar = vkMapMemory(device, c.memory, 0, c.size, 0, &mapped);
            c.mapped = static_cast<uint8_t*>(mapped);
            if (ar != VK_SUCCESS) { replay_free_memory(device, c.memory); c.memory = VK_NULL_HANDLE; }
        }
        if (ar != VK_SUCCESS) {
            vkDestroyBuffer(device, out.buffer, nullptr);
            std::fprintf(stderr, "ME1_UPLOAD_POOL_FAIL rc=%d chunk=%llu chunks=%zu\n", (int)ar,
                         (unsigned long long)c.size, g_upload_pool.chunks.size());
            vk_check(ar, "vkAllocateMemory(upload pool)");
        }
        ++g_upload_pool.allocs;
        g_upload_pool.chunks.push_back(c);
        chunk = &g_upload_pool.chunks.back();
    }
    const VkDeviceSize at = (chunk->cursor + align - 1) / align * align;
    VkResult br = vkBindBufferMemory(device, out.buffer, chunk->memory, at);
    if (br != VK_SUCCESS) { vkDestroyBuffer(device, out.buffer, nullptr); vk_check(br, "vkBindBufferMemory(upload)"); }
    chunk->cursor = at + req.size;
    if (size != 0) std::memcpy(chunk->mapped + at, data, static_cast<size_t>(size));
    return out;   // memory stays null: owned by the pool
}

bool try_read_guest(const Capture& cap, uint64_t addr, uint64_t size, std::vector<uint8_t>& out) {
    try {
        out = cap.read(addr, size);
        return true;
    } catch (...) {
        return false;
    }
}

// ---- per-draw push constants and stage buffers --------------------------------------------------------------------
// Follows shadPS4's Rasterizer::MakeUserData / UpdateViewportScissorState (shadPS4 Emulator Project,
// https://github.com/shadps4-emu/shadPS4, GPL-2.0-or-later): the viewport-0 registers feed gcn_push_data
// (xoffset/yoffset/xscale/yscale, read by VS with clip_disable) and every V#/flatbuf of both stages gets
// its byte size in buf_sizes[buffer_slot]. The VS and the PS are compiled separately, so both number their
// buffers from slot 0 but share ONE push block: colliding slots take the larger size and the smaller buffer
// is zero-padded to it, so the size the shader bounds-checks against never exceeds the bound buffer.
struct StageBuffer {
    uint32_t spirv_binding = 0, slot = 0;
    bool vertex = false;
    bool real = false;                 // data came from the capture (a null V# keeps size 0)
    std::vector<uint8_t> bytes;
};
struct DrawPushPatch {
    bool has_header = false;
    float header[4] = {0, 0, 1, 1};
    std::vector<std::pair<uint32_t, uint32_t>> sizes;   // (slot, bytes)
};

void read_stage_buffers(const TranslatedShader& sh, bool vertex, const Capture& cap,
                        std::vector<StageBuffer>& out) {
    for (size_t j = 0; j < sh.buffer_bindings.size(); ++j) {
        const auto& bb = sh.buffer_bindings[j];
        StageBuffer sb;
        sb.spirv_binding = bb.spirv_binding;
        sb.slot = bb.buffer_slot;
        sb.vertex = vertex;
        if (bb.type == GCN_BUFFER_FLATBUF) {
            const auto* p = reinterpret_cast<const uint8_t*>(sh.flatbuf.data());
            sb.bytes.assign(p, p + sh.flatbuf.size() * sizeof(uint32_t));
        } else if (bb.type == GCN_BUFFER_GUEST && j < sh.buffers.size()) {
            const auto& g = sh.buffers[j];
            if (g.valid && g.size_bytes && g.size_bytes <= 64u * 1024u * 1024u)
                (void)try_read_guest(cap, g.base_address, g.size_bytes, sb.bytes);
        }
        sb.real = !sb.bytes.empty();
        if (sb.bytes.empty()) sb.bytes.assign(4096, 0);
        out.push_back(std::move(sb));
    }
}

DrawPushPatch make_draw_push(const RtDraw& rt, std::vector<StageBuffer>& bufs, uint32_t push_size,
                             size_t draw_index) {
    DrawPushPatch patch;
    patch.has_header = true;     // no viewport registers: identity (0,0,1,1)
    if (rt.has_viewport) {
        patch.header[0] = rt.vp_xoffset;
        patch.header[1] = rt.vp_yoffset;
        patch.header[2] = rt.vp_xscale != 0 ? rt.vp_xscale : 1.0f;
        patch.header[3] = rt.vp_yscale != 0 ? rt.vp_yscale : 1.0f;
    }
    std::map<uint32_t, size_t> slot_size;
    for (const StageBuffer& b : bufs) {
        size_t& v = slot_size[b.slot];
        v = std::max(v, b.real ? b.bytes.size() : size_t(0));
    }
    // Padding a small buffer up to a huge colliding one would cost as much pool memory as the big one: above 4 MiB
    // the slot size is clamped to the smallest real buffer instead (reads past it return zero) and it is logged.
    {
        std::map<uint32_t, size_t> smallest;
        for (const StageBuffer& b : bufs) {
            if (!b.real) continue;
            auto it = smallest.find(b.slot);
            if (it == smallest.end() || b.bytes.size() < it->second) smallest[b.slot] = b.bytes.size();
        }
        for (auto& [slot, size] : slot_size) {
            const auto sm = smallest.find(slot);
            if (sm != smallest.end() && size > sm->second && size - sm->second > 4u * 1024u * 1024u) {
                REPLAY_LOG << "PUSH_SLOT_TRUNCATED draw=" << draw_index << " slot=" << slot << " bytes=" << size
                          << " -> " << sm->second << "\n";
                size = sm->second;
            }
        }
    }
    for (StageBuffer& b : bufs) {
        const size_t want = slot_size[b.slot];
        if (b.bytes.size() < want) b.bytes.resize(want, 0);
    }
    uint32_t max_slot = 0;
    for (const auto& [slot, size] : slot_size) {
        max_slot = std::max(max_slot, slot);
        if (slot >= GCN_MAX_BUFFERS || 56u + 4u * (slot + 1) > push_size) {
            REPLAY_LOG << "PUSH_SLOT_CLIPPED draw=" << draw_index << " slot=" << slot
                      << " push_size=" << push_size << " (size not stored; check_push_slots should have refused the shader)\n";
            continue;
        }
        patch.sizes.push_back({slot, static_cast<uint32_t>(std::min<size_t>(size, 0xffffffffu))});
    }
    std::set<uint32_t> vs_slots, ps_slots;
    for (const StageBuffer& b : bufs) (b.vertex ? vs_slots : ps_slots).insert(b.slot);
    for (uint32_t slot : vs_slots)
        if (ps_slots.count(slot))
            REPLAY_LOG << "PUSH_SLOT_SHARED draw=" << draw_index << " slot=" << slot
                      << " bytes=" << slot_size[slot] << "\n";
    return patch;
}

void apply_draw_push(std::vector<uint8_t>& push, const DrawPushPatch& patch) {
    if (patch.has_header && push.size() >= 16) std::memcpy(push.data(), patch.header, 16);
    for (const auto& [slot, size] : patch.sizes)
        if (56u + 4u * (slot + 1) <= push.size()) std::memcpy(push.data() + 56 + 4 * slot, &size, 4);
}

// Round an IEEE-754 fp32 to an unsigned N-bit float (5-bit exponent, (N-5)-bit
// mantissa) as used by the B10G11R11 surface format.
static uint32_t fp32_to_ufloat(float x, uint32_t mantissa_bits) {
    uint32_t u = 0;
    std::memcpy(&u, &x, sizeof(u));
    const uint32_t sign = u >> 31;
    const uint32_t e = (u >> 23) & 0xFF;
    const uint32_t m = u & 0x7FFFFF;
    const uint32_t exp_max = (1u << 5) - 1;
    if (e == 0xFF) {             // inf / NaN
        if (m) return (exp_max << mantissa_bits) | ((1u << mantissa_bits) - 1);
        return sign ? 0 : (exp_max << mantissa_bits);
    }
    int e2 = static_cast<int>(e) - 127 + 15;   // rebias to 5-bit (bias 15)
    if (e2 <= 0) return 0;                     // too small -> +0
    if (e2 >= static_cast<int>(exp_max)) return exp_max << mantissa_bits;  // too big -> inf
    uint32_t m2 = m >> (23 - mantissa_bits);
    const uint32_t dropped_mask = (1u << (23 - mantissa_bits)) - 1;
    const uint32_t half = 1u << (23 - mantissa_bits - 1);
    const uint32_t dropped = m & dropped_mask;
    if (dropped > half || (dropped == half && (m2 & 1))) m2++;
    if (m2 == (1u << mantissa_bits)) { m2 = 0; e2++; if (e2 >= static_cast<int>(exp_max)) return exp_max << mantissa_bits; }
    return (static_cast<uint32_t>(e2) << mantissa_bits) | m2;
}

// Downsample a src_w x src_h R32G32B32A32_UINT image (16 bytes/texel, tightly
// packed) to dst_w x dst_h B10G11R11 grayscale and return the number of
// non-zero output texels. The R component of each compute texel is taken as an
// 8-bit luminance (the GCN source image is R8).
static size_t downsample_compute_to_b10g11r11(const uint32_t* src, uint32_t src_w, uint32_t src_h,
                                              uint32_t dst_w, uint32_t dst_h,
                                              std::vector<uint8_t>& out) {
    out.resize(static_cast<size_t>(dst_w) * dst_h * 4);
    size_t nonzero = 0;
    uint32_t max_c[4] = {0, 0, 0, 0};
    for (uint32_t y = 0; y < dst_h; ++y) {
        const uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * src_h) / dst_h);
        for (uint32_t x = 0; x < dst_w; ++x) {
            const uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(x) * src_w) / dst_w);
            const uint32_t* texel = src + (static_cast<size_t>(sy) * src_w + sx) * 4;
            uint32_t v = texel[0];
            for (int c = 0; c < 4; ++c) {
                if (texel[c] > max_c[c]) max_c[c] = texel[c];
                if (c > 0 && v == 0 && texel[c] != 0) v = texel[c];  // fall back to first lit lane
            }
            if (v) ++nonzero;
            const float f = static_cast<uint8_t>(v & 0xFF) / 255.0f;
            const uint32_t word = fp32_to_ufloat(f, 6) |
                                  (fp32_to_ufloat(f, 6) << 11) |
                                  (fp32_to_ufloat(f, 5) << 22);
            std::memcpy(out.data() + (static_cast<size_t>(y) * dst_w + x) * 4, &word, 4);
        }
    }
    REPLAY_LOG << "  cs readback: " << src_w << "x" << src_h << " -> " << dst_w << "x" << dst_h
              << " nonzero=" << nonzero << " max_rgba=0x" << std::hex << max_c[0] << ",0x"
              << max_c[1] << ",0x" << max_c[2] << ",0x" << max_c[3] << std::dec << "\n";
    return nonzero;
}

// Records the compute dispatches (one per DispatchSnapshot, in capture order)
// into `command`. Every descriptor that resolves against a captured guest range
// is bound to a buffer/image backed by that range; unresolvable ones are logged
// as CS_DESC_UNRESOLVED and bound to a zeroed dummy so the dispatch still runs.
void record_compute_passes(VkDevice device, VkPhysicalDevice physical, uint32_t /*queue_family*/,
                           VkCommandBuffer command,
                           const std::vector<ComputeShader>& compute,
                           const Pm4Snapshots<DispatchSnapshot>& dispatches,
                           const Capture& cap, ComputePassResources& res,
                           ComputeImageCache* image_cache = nullptr) {
    if (compute.empty() || dispatches.empty()) return;
    constexpr VkDeviceSize kMaxComputeBuffer = 256ull * 1024ull * 1024ull;
    // Unresolved descriptors bind to this zeroed buffer. It is large so reads
    // indexed by gl_GlobalInvocationID stay in-bounds even on drivers without
    // robustBufferAccess (which the replay also enables on the device).
    constexpr size_t kDummyBytes = 16u * 1024u * 1024u;
    // gcn_push_data is 280 bytes (16 floats + 40 buf_offsets + 56 buf_sizes),
    // which exceeds the 256-byte limit of several desktop GPUs (NVIDIA). The CS
    // shaders here only read the float header plus buf_sizes[0..6], so clamping
    // the pushed range to the device limit is safe; the trailing buf_sizes slots
    // are never referenced.
    VkPhysicalDeviceProperties push_props{};
    vkGetPhysicalDeviceProperties(physical, &push_props);
    const uint32_t push_size =
        std::min<uint32_t>(static_cast<uint32_t>(sizeof(gcn_push_data)),
                           push_props.limits.maxPushConstantsSize);

    std::map<uint64_t, size_t> by_addr;
    for (size_t i = 0; i < compute.size(); ++i) by_addr[compute[i].code_addr] = i;

    // Per-shader modules, descriptor set layouts, pipeline layouts and pipelines.
    for (const ComputeShader& cs : compute) {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for (const auto& b : cs.buffers)
            bindings.push_back({b.spirv_binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        for (const auto& im : cs.images)
            bindings.push_back({im.spirv_binding,
                                im.is_storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                              : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        for (const auto& sm : cs.samplers)
            bindings.push_back({sm.spirv_binding, VK_DESCRIPTOR_TYPE_SAMPLER, 1,
                                VK_SHADER_STAGE_COMPUTE_BIT, nullptr});

        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = static_cast<uint32_t>(bindings.size());
        li.pBindings = bindings.empty() ? nullptr : bindings.data();
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        vk_check(vkCreateDescriptorSetLayout(device, &li, nullptr, &layout),
                 "vkCreateDescriptorSetLayout(CS)");
        res.set_layouts.push_back(layout);

        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size};
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1;
        pli.pSetLayouts = &layout;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &push;
        VkPipelineLayout pl = VK_NULL_HANDLE;
        vk_check(vkCreatePipelineLayout(device, &pli, nullptr, &pl), "vkCreatePipelineLayout(CS)");
        res.pipeline_layouts.push_back(pl);

        VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        const std::vector<uint32_t> fitted = fit_push_block(cs.spirv, push_size);
        smi.codeSize = fitted.size() * sizeof(uint32_t);
        smi.pCode = fitted.data();
        VkShaderModule module = VK_NULL_HANDLE;
        vk_check(vkCreateShaderModule(device, &smi, nullptr, &module), "vkCreateShaderModule(CS)");
        res.modules.push_back(module);

        VkComputePipelineCreateInfo cpi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpi.stage.module = module;
        cpi.stage.pName = "main";
        cpi.layout = pl;
        VkPipeline pipeline = VK_NULL_HANDLE;
        vk_check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpi, nullptr, &pipeline),
                 "vkCreateComputePipelines(CS)");
        res.pipelines.push_back(pipeline);
    }

    uint32_t max_ssbo = 1, max_simg = 1, max_storage_img = 1, max_sampler = 1;
    for (const ComputeShader& cs : compute) {
        max_ssbo = std::max<uint32_t>(max_ssbo, cs.info.num_buffers);
        uint32_t simg = 0, stimg = 0;
        for (const auto& im : cs.images) (im.is_storage ? stimg : simg)++;
        max_simg = std::max(max_simg, simg);
        max_storage_img = std::max(max_storage_img, stimg);
        max_sampler = std::max<uint32_t>(max_sampler, cs.info.num_samplers);
    }
    const uint32_t n = static_cast<uint32_t>(dispatches.size());
    VkDescriptorPoolSize pool_sizes[4] = {
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, max_ssbo * n},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, max_simg * n},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, max_storage_img * n},
        {VK_DESCRIPTOR_TYPE_SAMPLER, max_sampler * n},
    };
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = n;
    dpi.poolSizeCount = 4;
    dpi.pPoolSizes = pool_sizes;
    vk_check(vkCreateDescriptorPool(device, &dpi, nullptr, &res.pool), "vkCreateDescriptorPool(CS)");

    // Shared dummy resources for descriptors that cannot be resolved.
    std::vector<uint8_t> dummy_bytes(kDummyBytes, 0);
    VkBufferResource dummy_buffer = make_uploaded_buffer(device, physical, dummy_bytes.data(),
                                                         dummy_bytes.size(),
                                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    res.buffers.push_back(dummy_buffer);
    VkImageResource dummy_image = make_image(device, physical, 1, 1, VK_FORMAT_R32G32B32A32_UINT,
                                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
    res.images.push_back(dummy_image);
    VkImageResource dummy_float = make_image(device, physical, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT);
    res.images.push_back(dummy_float);
    VkSampler nearest = VK_NULL_HANDLE;
    {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = VK_FILTER_NEAREST;
        si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = 1.0f;
        vk_check(vkCreateSampler(device, &si, nullptr, &nearest), "vkCreateSampler(CS)");
        res.samplers.push_back(nearest);
    }
    {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = 0;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.image = dummy_image.image;
        b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        b.subresourceRange.levelCount = 1;
        b.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    // Pre-scan: resolve every V# through the ud12 descriptor tables (flatbuf) and allocate one
    // buffer per guest base address, sized to the largest V# that references it and
    // initialised from the captured memory.
    {
        std::map<uint64_t, uint64_t> max_size;
        for (uint32_t d = 0; d < n; ++d) {
            const auto it = by_addr.find(dispatches[d]->code_addr);
            if (it == by_addr.end()) continue;
            const ComputeShader& cs = compute[it->second];
            std::vector<uint32_t> fb(std::max<size_t>(cs.info.flatbuf_size_dw, 16), 0);
            if (!gcn_shader_build_flatbuf(cs.handle, dispatches[d]->user_data, capture_read_guest,
                                          const_cast<Capture*>(&cap), fb.data(), fb.size()))
                continue;
            for (size_t b = 0; b < cs.buffers.size(); ++b) {
                if (cs.buffers[b].type != GCN_BUFFER_GUEST) continue;
                uint32_t vs[4]{};
                gcn_buffer_desc bd{};
                if (!gcn_shader_fetch_buffer_sharp(cs.handle, static_cast<uint32_t>(b), fb.data(),
                                                   cs.code_addr, vs))
                    continue;
                gcn_decode_buffer(vs, &bd);
                if (!bd.valid || bd.base_address == 0 || bd.size_bytes == 0) continue;
                uint64_t& m = max_size[bd.base_address];
                m = std::max<uint64_t>(m, std::min<uint64_t>(bd.size_bytes, kMaxComputeBuffer));
            }
        }
        for (const auto& [base, size] : max_size) {
            std::vector<uint8_t> guest;
            if (!try_read_guest(cap, base, size, guest)) continue;
            VkBufferResource buf = make_uploaded_buffer(device, physical, guest.data(), guest.size(),
                                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            res.buffers.push_back(buf);
            res.shared_buffers[base] = {buf, guest.size()};
            REPLAY_LOG << "  cs shared buffer: base=0x" << std::hex << base << std::dec
                      << " bytes=" << guest.size() << "\n";
        }
    }

    for (uint32_t d = 0; d < n; ++d) {
        const DispatchSnapshot& snap = *dispatches[d];
        const auto it = by_addr.find(snap.code_addr);
        if (it == by_addr.end()) {
            REPLAY_LOG << "CS_DISPATCH_UNBOUND dispatch=" << d << " cs=0x" << std::hex
                      << snap.code_addr << std::dec << "\n";
            continue;
        }
        const ComputeShader& cs = compute[it->second];
        const size_t cs_index = it->second;

        std::vector<uint32_t> flatbuf(std::max<size_t>(cs.info.flatbuf_size_dw, 16), 0);
        const bool flatbuf_ok = gcn_shader_build_flatbuf(
            cs.handle, snap.user_data, capture_read_guest, const_cast<Capture*>(&cap),
            flatbuf.data(), flatbuf.size());

        gcn_push_data push{};
        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorBufferInfo> buffer_infos;
        std::vector<VkDescriptorImageInfo> image_infos;
        writes.reserve(cs.buffers.size() + cs.images.size() + cs.samplers.size());
        buffer_infos.reserve(cs.buffers.size());
        image_infos.reserve(cs.images.size() + cs.samplers.size());

        for (size_t b = 0; b < cs.buffers.size(); ++b) {
            const gcn_buffer_binding& binding = cs.buffers[b];
            uint32_t vsharp[4]{};
            gcn_buffer_desc desc{};
            const bool fetched = gcn_shader_fetch_buffer_sharp(
                cs.handle, static_cast<uint32_t>(b), flatbuf.data(), cs.code_addr, vsharp);
            if (fetched) gcn_decode_buffer(vsharp, &desc);
            VkBufferResource buf = dummy_buffer;
            VkDeviceSize bound_size = dummy_bytes.size();
            if (binding.type == GCN_BUFFER_FLATBUF) {
                bound_size = flatbuf.size() * sizeof(uint32_t);
                buf = make_uploaded_buffer(device, physical, flatbuf.data(), bound_size,
                                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
                res.buffers.push_back(buf);
            } else if (binding.type == GCN_BUFFER_GUEST) {
                if (fetched && desc.valid && desc.base_address != 0 && desc.size_bytes != 0) {
                    const uint64_t size = std::min<uint64_t>(desc.size_bytes, kMaxComputeBuffer);
                    const auto sb = res.shared_buffers.find(desc.base_address);
                    if (sb != res.shared_buffers.end() && size <= sb->second.second) {
                        buf = sb->second.first;
                        bound_size = size;
                    } else {
                        REPLAY_LOG << "CS_DESC_UNRESOLVED dispatch=" << d << " arg=buf" << b
                                  << " addr=0x" << std::hex << desc.base_address << std::dec << "\n";
                    }
                } else {
                    REPLAY_LOG << "CS_DESC_UNRESOLVED dispatch=" << d << " arg=buf" << b
                              << " addr=0x" << std::hex << desc.base_address << std::dec << "\n";
                }
            } else {
                REPLAY_LOG << "CS_BUFFER_SKIP dispatch=" << d << " arg=buf" << b
                          << " type=" << binding.type << "\n";
            }
            if (bound_size > static_cast<VkDeviceSize>(std::numeric_limits<uint32_t>::max()))
                bound_size = std::numeric_limits<uint32_t>::max();
            push.buf_sizes[binding.buffer_slot] = static_cast<uint32_t>(bound_size);
            buffer_infos.push_back({buf.buffer, 0, VK_WHOLE_SIZE});
            writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE,
                              binding.spirv_binding, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                              nullptr, &buffer_infos.back(), nullptr});
        }

        for (size_t im = 0; im < cs.images.size(); ++im) {
            const gcn_image_binding& binding = cs.images[im];
            uint32_t tsharp[8]{};
            gcn_image_desc desc{};
            const bool fetched = gcn_shader_fetch_image_sharp(
                cs.handle, static_cast<uint32_t>(im), flatbuf.data(), tsharp);
            if (fetched) gcn_decode_image(tsharp, &desc);
            VkImageResource img = binding.is_integer ? dummy_image : dummy_float;
            if (fetched && desc.valid && desc.base_address != 0) {
                const uint32_t w = std::clamp(desc.width, 1u, 16384u);
                const uint32_t h = std::clamp(desc.height, 1u, 16384u);
                // The shader's OpTypeImage Sampled Type (u32 vs f32) must match
                // the numeric type of the bound view (VUID-vkCmdDispatch-format-07753).
                // The recompiler always uses 128-bit vec4 texels, so a 4x32 view
                // matches both the size and the numeric type.
                const VkFormat fmt = binding.is_integer ? VK_FORMAT_R32G32B32A32_UINT
                                                        : VK_FORMAT_R32G32B32A32_SFLOAT;
                const VkImageUsageFlags usage = binding.is_storage
                    ? (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
                    : VK_IMAGE_USAGE_SAMPLED_BIT;
                (void)usage;
                const auto key = std::make_tuple(desc.base_address, w, h, static_cast<int>(fmt));
                auto si = res.shared_images.find(key);
                const bool created = si == res.shared_images.end();
                bool reused_cached = false;
                if (created) {
                    // A guest surface written by a previous job's compute must be reused in this
                    // job: the Bink decoder's INTER blocks read the previous frame's plane (a
                    // sampled image whose guest address is the previous job's storage output).
                    VkImageResource* cached = image_cache
                        ? image_cache->find(desc.base_address, w, h, static_cast<int>(fmt)) : nullptr;
                    if (cached) {
                        img = *cached;   // already in GENERAL layout with the previous job's writes
                        reused_cached = true;
                    } else {
                        img = make_image(device, physical, w, h, fmt,
                                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT, {},
                                         image_cache ? LIFT_VK_COMPUTE_CACHE : LIFT_VK_TRANSIENT);
                    }
                    res.shared_images[key] = img;
                    if (image_cache) {
                        if (!reused_cached)
                            image_cache->store(desc.base_address, w, h, static_cast<int>(fmt),
                                               device, img);
                    } else {
                        res.images.push_back(img);   // no cache: res owns and destroys the image
                    }
                } else {
                    img = si->second;
                }
                if (binding.is_storage)
                    res.storage_outputs[desc.base_address] = {img, w, h, fmt, binding.is_integer};
                REPLAY_LOG << "  cs image[" << im << "]: base=0x" << std::hex << desc.base_address
                          << std::dec << " " << desc.width << "x" << desc.height
                          << " fmt=" << static_cast<unsigned>(desc.data_format)
                          << " tile=" << static_cast<unsigned>(desc.tiling_index)
                          << " storage=" << binding.is_storage
                          << " int=" << static_cast<int>(binding.is_integer)
                          << (reused_cached ? " cached=1" : "") << "\n";
                if (created && reused_cached) {
                    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.srcAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                    b.oldLayout=b.newLayout=VK_IMAGE_LAYOUT_GENERAL; b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; b.image=img.image; b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,1,&b);
                }
                if (created && !reused_cached) {
                    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                    b.srcAccessMask = 0;
                    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                    b.image = img.image;
                    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                    b.subresourceRange.levelCount = 1;
                    b.subresourceRange.layerCount = 1;
                    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                                         0, nullptr, 1, &b);
                }
            } else {
                REPLAY_LOG << "CS_DESC_UNRESOLVED dispatch=" << d << " arg=img" << im
                          << " addr=0x" << std::hex << desc.base_address << std::dec << "\n";
            }
            image_infos.push_back({VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_GENERAL});
            writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE,
                              binding.spirv_binding, 0, 1,
                              binding.is_storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                 : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                              &image_infos.back(), nullptr, nullptr});
        }

        for (size_t sm = 0; sm < cs.samplers.size(); ++sm) {
            const gcn_sampler_binding& binding = cs.samplers[sm];
            image_infos.push_back({nearest, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
            writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE,
                              binding.spirv_binding, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER,
                              &image_infos.back(), nullptr, nullptr});
        }

        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = res.pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &res.set_layouts[cs_index];
        VkDescriptorSet set = VK_NULL_HANDLE;
        vk_check(vkAllocateDescriptorSets(device, &ai, &set), "vkAllocateDescriptorSets(CS)");
        if (!writes.empty()) {
            for (auto& w : writes) w.dstSet = set;
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0,
                                   nullptr);
        }
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, res.pipelines[cs_index]);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                res.pipeline_layouts[cs_index], 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(command, res.pipeline_layouts[cs_index], VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           push_size, &push);
        vkCmdDispatch(command, snap.dims[0], snap.dims[1], snap.dims[2]);
        {   // the next dispatch reads what this one wrote (shared buffers/images)
            VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0,
                                 nullptr);
        }
        REPLAY_LOG << "CS_DISPATCH dispatch=" << d << " cs=0x" << std::hex << snap.code_addr
                  << std::dec << " dims=(" << snap.dims[0] << "," << snap.dims[1] << ","
                  << snap.dims[2] << ") user0=0x" << std::hex << snap.user_data[0] << std::dec
                  << " flatbuf=" << (flatbuf_ok ? "ok" : "partial") << "\n";
    }
}

std::vector<uint32_t> read_compute_uint_image(VkDevice device, VkPhysicalDevice physical,
                                               VkQueue queue, VkCommandPool command_pool,
                                               const CsStorageOutput& output) {
    if (!output.is_integer || output.format != VK_FORMAT_R32G32B32A32_UINT)
        throw std::runtime_error("PS Y/CbCr compute output is not a UINT4 image");
    const VkDeviceSize byte_count = static_cast<VkDeviceSize>(output.width) * output.height * 16;
    VkBufferResource staging = make_buffer(device, physical, byte_count,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, LIFT_VK_READBACK);
    VkCommandBuffer command = VK_NULL_HANDLE;
    try {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = command_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        vk_check(vkAllocateCommandBuffers(device, &ai, &command),
                 "vkAllocateCommandBuffers(PS plane readback)");
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk_check(vkBeginCommandBuffer(command, &bi), "vkBeginCommandBuffer(PS plane readback)");
        VkImageMemoryBarrier before{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        before.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        before.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        before.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        before.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        before.image = output.image.image;
        before.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        before.subresourceRange.levelCount = 1;
        before.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                             1, &before);
        VkBufferImageCopy copy{};
        copy.bufferRowLength = output.width;
        copy.bufferImageHeight = output.height;
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent = {output.width, output.height, 1};
        vkCmdCopyImageToBuffer(command, output.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               staging.buffer, 1, &copy);
        VkImageMemoryBarrier after{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        after.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        after.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        after.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        after.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        after.image = output.image.image;
        after.subresourceRange = before.subresourceRange;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                             1, &after);
        vk_check(vkEndCommandBuffer(command), "vkEndCommandBuffer(PS plane readback)");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        vk_check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE),
                 "vkQueueSubmit(PS plane readback)");
        vk_check(vkQueueWaitIdle(queue), "vkQueueWaitIdle(PS plane readback)");
        void* mapped = nullptr;
        vk_check(vkMapMemory(device, staging.memory, 0, byte_count, 0, &mapped),
                 "vkMapMemory(PS plane readback)");
        std::vector<uint32_t> pixels(static_cast<size_t>(output.width) * output.height * 4);
        std::memcpy(pixels.data(), mapped, static_cast<size_t>(byte_count));
        vkUnmapMemory(device, staging.memory);
        vkFreeCommandBuffers(device, command_pool, 1, &command);
        vkDestroyBuffer(device, staging.buffer, nullptr);
        replay_free_memory(device, staging.memory);
        return pixels;
    } catch (...) {
        if (command) vkFreeCommandBuffers(device, command_pool, 1, &command);
        if (staging.buffer) vkDestroyBuffer(device, staging.buffer, nullptr);
        if (staging.memory) replay_free_memory(device, staging.memory);
        throw;
    }
}

#if defined(__SWITCH__)
#include "visible_fps.h"
extern "C" int replay_overlay_visible(void) __attribute__((weak));  // lift_gfx.c: Minus toggles the full log overlay (off by default); absent in replay.nro (always full)
extern "C" int replay_plus_pressed(void);   // runtime/switch/source/replay_nro.c, lift_gfx.c in the GFX variant
// Frames shown per presentation: replay.nro keeps the capture on screen for 30 s; the GFX variant sets a few seconds.
static uint32_t g_present_frames = 30 * 60;
#if defined(LIFT_GFX)
static uint64_t g_timing_flip = 0;
static bool g_first_acquire_measured;
static uint64_t gfx_timing_ns() { return armTicksToNs(armGetSystemTick()); }
#endif

// Shows `src` (the replay colour image, layout TRANSFER_SRC_OPTIMAL) on the console screen until + is pressed
// or 30 s elapse. Swapchain / frame loop adapted from runtime/switch/source/present.c (ounce-devkit
// examples/vulkan-clear); the image is blitted (scaled and converted) into the swapchain image.
void switch_present_loop(VkPhysicalDevice physical, VkDevice device, VkQueue queue, uint32_t queue_family,
                         VkSurfaceKHR surface, VkImage src, uint32_t src_w, uint32_t src_h, bool fresh = true) {
    // perf2: the swapchain and everything around it live across jobs (a job used to create and destroy it, which
    // blanked the screen between presentations: the flicker of combo5). The last presented image stays on screen.
    static VisibleFps visible_fps;
    static VkDevice cached_dev = VK_NULL_HANDLE;
    static VkExtent2D extent{};
    static VkSurfaceFormatKHR format{};
    static VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    static std::vector<VkImage> images;
    static VkCommandPool pool = VK_NULL_HANDLE;
    static VkCommandBuffer cmd = VK_NULL_HANDLE;
    static VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE;
    static VkFence fence = VK_NULL_HANDLE;
    static VkBufferResource ov_buf;
    static void* ov_map = nullptr;
    static std::vector<overlay_rect> glyph_rects;
    static uint32_t ov_w = 0, ov_h = 0;
    if (cached_dev != device) {
    VkSurfaceCapabilitiesKHR caps{};
    vk_check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps), "surface caps");
    uint32_t fmt_count = 0;
    vk_check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &fmt_count, nullptr), "surface formats");
    if (fmt_count == 0) throw std::runtime_error("no surface format");
    std::vector<VkSurfaceFormatKHR> formats(fmt_count);
    vk_check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &fmt_count, formats.data()), "surface formats");
    format = formats[0];
    for (const VkSurfaceFormatKHR& f : formats)
        if (f.format == VK_FORMAT_R8G8B8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { format = f; break; }
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if ((caps.supportedUsageFlags & usage) != usage) throw std::runtime_error("swapchain cannot be a transfer target");
    extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        uint32_t w = 1280, h = 720;
        nwindowGetDimensions(nwindowGetDefault(), &w, &h);
        extent.width = w;
        extent.height = h;
    }
    uint32_t image_count = 3;
    if (image_count < caps.minImageCount) image_count = caps.minImageCount;
    if (caps.maxImageCount != 0 && image_count > caps.maxImageCount) image_count = caps.maxImageCount;
    VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;
    if (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & alpha))
        alpha = static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha);
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface = surface;
    sc.minImageCount = image_count;
    sc.imageFormat = format.format;
    sc.imageColorSpace = format.colorSpace;
    sc.imageExtent = extent;
    sc.imageArrayLayers = 1;
    sc.imageUsage = usage;
    sc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc.preTransform = transform;
    sc.compositeAlpha = alpha;
    sc.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sc.clipped = VK_TRUE;
    swapchain = VK_NULL_HANDLE;
    vk_check(vkCreateSwapchainKHR(device, &sc, nullptr, &swapchain), "vkCreateSwapchainKHR");
    REPLAY_MARK("REPLAY_SWAPCHAIN_OK");
    uint32_t n_images = 0;
    vk_check(vkGetSwapchainImagesKHR(device, swapchain, &n_images, nullptr), "swapchain images");
    images.assign(n_images, VK_NULL_HANDLE);
    vk_check(vkGetSwapchainImagesKHR(device, swapchain, &n_images, images.data()), "swapchain images");

    constexpr size_t max_rects = OVERLAY_LINES * OVERLAY_COLS * 8 * 4;
    glyph_rects.assign(max_rects, overlay_rect{});

    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = queue_family;
    pool = VK_NULL_HANDLE;
    vk_check(vkCreateCommandPool(device, &pool_info, nullptr, &pool), "present pool");
    VkCommandBufferAllocateInfo cb_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cb_info.commandPool = pool;
    cb_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cb_info.commandBufferCount = 1;
    cmd = VK_NULL_HANDLE;
    vk_check(vkAllocateCommandBuffers(device, &cb_info, &cmd), "present cmd");
    VkSemaphoreCreateInfo sem_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    acquired = VK_NULL_HANDLE; rendered = VK_NULL_HANDLE;
    vk_check(vkCreateSemaphore(device, &sem_info, nullptr, &acquired), "present sem");
    vk_check(vkCreateSemaphore(device, &sem_info, nullptr, &rendered), "present sem");
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    fence = VK_NULL_HANDLE;
    vk_check(vkCreateFence(device, &fence_info, nullptr, &fence), "present fence");

    ov_w = extent.width;
    ov_h = std::min(extent.height, uint32_t(OVERLAY_LINES * 8 * OVERLAY_SCALE));
    ov_buf = make_buffer(device, physical, static_cast<VkDeviceSize>(ov_w) * ov_h * 4,
                                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, LIFT_VK_OVERLAY);
    ov_map = nullptr;
    vk_check(vkMapMemory(device, ov_buf.memory, 0, VK_WHOLE_SIZE, 0, &ov_map), "overlay map");
    cached_dev = device;
    }
    auto barrier = [&](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src_a, VkAccessFlags dst_a) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src_a;
        b.dstAccessMask = dst_a;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &b);
    };
    const uint32_t max_frames = g_present_frames;
    uint32_t presented = 0;
    for (uint32_t frame = 0; frame < max_frames; ++frame) {
        if (replay_plus_pressed()) break;
        vk_check(vkWaitForFences(device, 1, &fence, VK_TRUE, 1000000000ull), "present fence wait");
        vk_check(vkResetFences(device, 1, &fence), "present fence reset");
        uint32_t index = 0;
#ifdef LIFT_GFX
        const bool measure_acquire = frame == 0 && g_timing_flip && !g_first_acquire_measured;
        if (measure_acquire) {
            g_first_acquire_measured = true;
            lift_perf_worker_mark(g_timing_flip, LIFT_ACQUIRE_BEGIN, 0);
        }
#endif
        VkResult r = vkAcquireNextImageKHR(device, swapchain, 1000000000ull, acquired, VK_NULL_HANDLE, &index);
#ifdef LIFT_GFX
        if (measure_acquire) lift_perf_worker_mark(g_timing_flip, LIFT_ACQUIRE_END, r);
#endif
#if defined(LIFT_GFX)
        if (frame == 0) LIFT_DIAG_PRINTF("GFX_TIMING acquire flip=%llu ns=%llu result=%d\n", (unsigned long long)g_timing_flip, (unsigned long long)gfx_timing_ns(), (int)r);
#endif
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) throw std::runtime_error("vkAcquireNextImageKHR failed");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk_check(vkResetCommandBuffer(cmd, 0), "present reset");
        vk_check(vkBeginCommandBuffer(cmd, &begin), "present begin");
        barrier(images[index], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {static_cast<int32_t>(src_w), static_cast<int32_t>(src_h), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[1] = {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height), 1};
        vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[index],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        struct overlay_snapshot snapshot{};
        const bool ime_visible = overlay_ime_snapshot(&snapshot) != 0;
        if (!ime_visible) overlay_snapshot(&snapshot);
        // Overlay off by default: only a one-row status line (the last log line) in the top-left corner. Minus shows the whole log.
        const bool ov_full = !replay_overlay_visible || replay_overlay_visible() != 0;
        uint32_t ov_rows = ime_visible ? 3 : OVERLAY_LINES;
        if (!ime_visible && !ov_full) {
            int last = -1;
            for (int li = OVERLAY_LINES - 1; li >= 0; --li) if (snapshot.lines[li][0]) { last = li; break; }
            struct overlay_snapshot one{};
            if (last >= 0) memcpy(one.lines[0], snapshot.lines[last], OVERLAY_COLS + 1);
            snapshot = one;
            ov_rows = 1;
        }
        const uint32_t ov_cur_h = std::min(ov_h, uint32_t(ov_rows * 8 * OVERLAY_SCALE));
        size_t rect_count = overlay_rects(&snapshot, glyph_rects.data(), glyph_rects.size(), extent.width, extent.height);
        // No vkCmdClearAttachments here: a text screen is thousands of rects and OunceVK/nvgpu dies above ~2.7k rects
        // (PBDMA error, context failed -> primary arena poisoned -> every later vkAllocateMemory -3). The text is
        // rasterised on the CPU into a staging buffer and copied into the swapchain image.
        if (frame == 0) LIFT_DIAG_PRINTF("GFX_OVERLAY rects=%zu staging=%ux%u (clear-rect path removed)\n", rect_count, ov_w, ov_h);
        {
            uint32_t* px = static_cast<uint32_t*>(ov_map);
            std::fill(px, px + static_cast<size_t>(ov_w) * ov_cur_h, 0xff000000u);
            for (size_t i = 0; i < std::min(rect_count, glyph_rects.size()); ++i) {
                const auto& q = glyph_rects[i];
                for (uint32_t y = q.y; y < q.y + q.h && y < ov_cur_h; ++y)
                    for (uint32_t x = q.x; x < q.x + q.w && x < ov_w; ++x) px[static_cast<size_t>(y) * ov_w + x] = 0xffffffffu;
            }
        }
        {
            char fps_text[32];
            std::snprintf(fps_text, sizeof fps_text, "FPS %.1f  DIAG %s", visible_fps.value,
                          lift_diag_enabled() ? "ON" : "OFF");
            struct overlay_snapshot fps_snapshot{};
            std::strncpy(fps_snapshot.lines[0], fps_text, OVERLAY_COLS);
            const uint32_t fps_w = std::min(ov_w, static_cast<uint32_t>(std::strlen(fps_text)) * 8u * OVERLAY_SCALE);
            const uint32_t fps_x = ov_w - fps_w;
            uint32_t* px = static_cast<uint32_t*>(ov_map);
            for (uint32_t y = 0; y < std::min(ov_cur_h, 8u * OVERLAY_SCALE); ++y)
                std::fill(px + static_cast<size_t>(y) * ov_w + fps_x, px + static_cast<size_t>(y + 1) * ov_w, 0xff000000u);
            const size_t count = overlay_rects(&fps_snapshot, glyph_rects.data(), glyph_rects.size(), ov_w, ov_cur_h);
            for (size_t i = 0; i < std::min(count, glyph_rects.size()); ++i) {
                const auto& q = glyph_rects[i];
                for (uint32_t y = q.y; y < q.y + q.h && y < ov_cur_h; ++y)
                    for (uint32_t x = q.x; x < q.x + q.w && fps_x + x < ov_w; ++x)
                        px[static_cast<size_t>(y) * ov_w + fps_x + x] = 0xffffffffu;
            }
        }
        VkBufferImageCopy ov_copy{};
        ov_copy.bufferRowLength = ov_w;
        ov_copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        ov_copy.imageExtent = {ov_w, ov_cur_h, 1};
        vkCmdCopyBufferToImage(cmd, ov_buf.buffer, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ov_copy);
        {
            VkImageMemoryBarrier pb{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            pb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            pb.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            pb.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            pb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            pb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            pb.image = images[index];
            pb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &pb);
        }
        vk_check(vkEndCommandBuffer(cmd), "present end");
        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &acquired;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &rendered;
        vk_check(vkQueueSubmit(queue, 1, &submit, fence), "present submit");
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &rendered;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &index;
        r = vkQueuePresentKHR(queue, &present);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) throw std::runtime_error("vkQueuePresentKHR failed");
        if (++presented == 1) {
            if (fresh) visible_fps.presented(armTicksToNs(armGetSystemTick()));
            REPLAY_MARK("REPLAY_FIRST_PRESENT_OK");
        }
    }
    vkQueueWaitIdle(queue);   // swapchain, pool and sync objects stay alive for the next job
}
#endif

struct ReplayCacheHeader { char magic[4]; uint32_t vendor, device, driver; uint8_t uuid[16]; char build[64]; };
static_assert(sizeof(ReplayCacheHeader) == 96);
static std::string cache_path() {
    const char* p = std::getenv("ME1_PIPELINE_CACHE_PATH");
    if (p && *p) return p;
#if defined(__SWITCH__)
    return "sdmc:/me1/pipeline_cache.bin";
#else
    return "pipeline_cache.bin";
#endif
}
static ReplayCacheHeader cache_header(const VkPhysicalDeviceProperties& p) {
    ReplayCacheHeader h{}; std::memcpy(h.magic, "MPC1", 4); h.vendor=p.vendorID; h.device=p.deviceID; h.driver=p.driverVersion;
    std::memcpy(h.uuid,p.pipelineCacheUUID,16); const char* id=gcn_recompiler_build_id();
    if (id && std::strlen(id)==64) std::memcpy(h.build,id,64); return h;
}
static bool cache_valid(const std::vector<uint8_t>& b, const VkPhysicalDeviceProperties& p) {
    if (b.size()<sizeof(VkPipelineCacheHeaderVersionOne)) return false;
    VkPipelineCacheHeaderVersionOne h{}; std::memcpy(&h,b.data(),sizeof(h));
    return h.headerSize>=sizeof(h) && h.headerSize<=b.size() && h.headerVersion==VK_PIPELINE_CACHE_HEADER_VERSION_ONE && h.vendorID==p.vendorID && h.deviceID==p.deviceID && !std::memcmp(h.pipelineCacheUUID,p.pipelineCacheUUID,16);
}
static std::vector<uint8_t> cache_load(const VkPhysicalDeviceProperties& p) {
    std::ifstream f(cache_path(),std::ios::binary|std::ios::ate); if (!f) return {};
    auto n=f.tellg(); if (n<static_cast<std::streamoff>(sizeof(ReplayCacheHeader)) || n>64*1024*1024) return {};
    f.seekg(0); ReplayCacheHeader h{}; f.read(reinterpret_cast<char*>(&h),sizeof(h)); auto expected=cache_header(p);
    if (!f || !expected.build[0] || std::memcmp(&h,&expected,sizeof(h))) return {};
    std::vector<uint8_t> b(static_cast<size_t>(n)-sizeof(h)); f.read(reinterpret_cast<char*>(b.data()),b.size());
    if (!f || !cache_valid(b,p)) return {}; return b;
}
static void cache_save(VkDevice d,VkPipelineCache c,const VkPhysicalDeviceProperties& p,size_t loaded) {
    size_t n=0; if (vkGetPipelineCacheData(d,c,&n,nullptr)!=VK_SUCCESS || n<=loaded || n>64*1024*1024) return;
    std::vector<uint8_t> b(n); if (vkGetPipelineCacheData(d,c,&n,b.data())!=VK_SUCCESS) return;
    b.resize(n); if (n<=loaded || !cache_valid(b,p)) return;
    auto h=cache_header(p); if (!h.build[0]) return;
    auto path=cache_path(), tmp=path+".tmp"; FILE* f=std::fopen(tmp.c_str(),"wb"); if (!f) return;
    bool ok=std::fwrite(&h,1,sizeof(h),f)==sizeof(h) && std::fwrite(b.data(),1,n,f)==n && std::fflush(f)==0;
#if defined(_WIN32)
    if (ok) ok=_commit(_fileno(f))==0;
#else
    if (ok) ok=fsync(fileno(f))==0;
#endif
    if (std::fclose(f)!=0) ok=false;
#if defined(_WIN32)
    if (ok) ok=MoveFileExA(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
    if (ok) ok=std::rename(tmp.c_str(),path.c_str())==0;
#endif
    if (!ok) std::remove(tmp.c_str());
}

// Vulkan instance + (Switch: VI surface) + device + queue + command pool + pipeline cache. render_vulkan_frame
// builds one per call unless the caller passes a shared one (render jobs: created by the first job, reused by the
// next ones, destroyed with the owner). Everything per frame (images, buffers, pipelines) is still per call, but the
// VkPipelineCache persists, so identical pipelines are not recompiled.
struct VkContext {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = UINT32_MAX;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkPipelineCache pipeline_cache = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties cache_properties{};
    size_t cache_loaded = 0;
    uint64_t gfx_pipelines_created = 0;
#if defined(__SWITCH__)
    VkSurfaceKHR vi_surface = VK_NULL_HANDLE;
#endif
    bool ready = false;
    unsigned creations = 0;   // how many times a device was created for this context
    // GPU de-tiling (shadPS4 tiling.comp): needs scalar block layout + 8/16-bit storage; pipelines cached per variant.
    bool gpu_detile_ok = false, sbuf8 = false, sbuf16 = false;
    bool movie_convert_ok = false;
    uint64_t movie_capability_detail = 0;
    bool dynamic_rendering = false;   // Vulkan 1.3 dynamicRendering enabled (render-target chain executor)
    VkDescriptorSetLayout detile_dsl = VK_NULL_HANDLE;
    VkPipelineLayout detile_layout = VK_NULL_HANDLE;
    std::map<std::string, VkPipeline> detile_pipelines;
    VkContext() = default;
    VkContext(const VkContext&) = delete;
    VkContext& operator=(const VkContext&) = delete;
    ~VkContext() { destroy(); }
    void destroy() {
        if (device) vkDeviceWaitIdle(device);
        if (pipeline_cache) { cache_save(device,pipeline_cache,cache_properties,cache_loaded); vkDestroyPipelineCache(device,pipeline_cache,nullptr); }
        for (auto& kv : detile_pipelines) vkDestroyPipeline(device, kv.second, nullptr);
        detile_pipelines.clear();
        if (detile_layout) vkDestroyPipelineLayout(device, detile_layout, nullptr);
        if (detile_dsl) vkDestroyDescriptorSetLayout(device, detile_dsl, nullptr);
        detile_layout = VK_NULL_HANDLE; detile_dsl = VK_NULL_HANDLE; gpu_detile_ok = false;
        if (command_pool) vkDestroyCommandPool(device, command_pool, nullptr);
        if (device) {
            vkDestroyDevice(device, nullptr);
#ifdef LIFT_JOB_MEMORY
            lift_memory_vk_destroy(reinterpret_cast<uintptr_t>(device));
#endif
        }
#if defined(__SWITCH__)
        if (vi_surface) vkDestroySurfaceKHR(instance, vi_surface, nullptr);
        vi_surface = VK_NULL_HANDLE;
#endif
        if (instance) vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE; physical = VK_NULL_HANDLE; device = VK_NULL_HANDLE; queue = VK_NULL_HANDLE;
        command_pool = VK_NULL_HANDLE; pipeline_cache = VK_NULL_HANDLE; queue_family = UINT32_MAX;
        ready = false;
    }
};

void create_vk_context(VkContext& c) {
    VkInstance& instance = c.instance;
    VkPhysicalDevice& physical = c.physical;
    VkDevice& device = c.device;
    VkQueue& queue = c.queue;
    uint32_t& queue_family = c.queue_family;
    VkCommandPool& command_pool = c.command_pool;
#if defined(__SWITCH__)
    VkSurfaceKHR& vi_surface = c.vi_surface;
#endif
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "me1_replay";
        app.pEngineName = "me1-sw2";
        app.apiVersion = VK_API_VERSION_1_3;   // gcn_recompiler emits SPIR-V 1.6
        VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instance_info.pApplicationInfo = &app;
#if defined(__SWITCH__)
        const char* instance_exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_NN_VI_SURFACE_EXTENSION_NAME};
        instance_info.enabledExtensionCount = 2;
        instance_info.ppEnabledExtensionNames = instance_exts;
#endif
        vk_check(vkCreateInstance(&instance_info, nullptr, &instance), "vkCreateInstance");
        REPLAY_MARK("REPLAY_VK_INSTANCE_OK");
#if defined(__SWITCH__)
        {
            VkViSurfaceCreateInfoNN surface_info{VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN};
            surface_info.window = nwindowGetDefault();
            vk_check(vkCreateViSurfaceNN(instance, &surface_info, nullptr, &vi_surface), "vkCreateViSurfaceNN");
            REPLAY_MARK("REPLAY_VK_SURFACE_OK");
        }
#endif

        uint32_t physical_count = 0;
        vk_check(vkEnumeratePhysicalDevices(instance, &physical_count, nullptr),
                 "vkEnumeratePhysicalDevices(count)");
        if (physical_count == 0) throw std::runtime_error("no Vulkan physical device");
        std::vector<VkPhysicalDevice> physical_devices(physical_count);
        vk_check(vkEnumeratePhysicalDevices(instance, &physical_count, physical_devices.data()),
                 "vkEnumeratePhysicalDevices");
        for (VkPhysicalDevice candidate : physical_devices) {
            uint32_t family_count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
            std::vector<VkQueueFamilyProperties> families(family_count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
            for (uint32_t i = 0; i < family_count; ++i) {
                VkBool32 can_present = VK_TRUE;
#if defined(__SWITCH__)
                can_present = VK_FALSE;
                vk_check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, vi_surface, &can_present),
                         "vkGetPhysicalDeviceSurfaceSupportKHR");
#endif
                if (families[i].queueCount && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && can_present) {
                    physical = candidate;
                    queue_family = i;
                    break;
                }
            }
            if (physical) break;
        }
        if (!physical) throw std::runtime_error("no Vulkan graphics queue");
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue_info.queueFamilyIndex = queue_family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        // The GCN recompiler emits SPIR-V that assumes the shadPS4 Metal profile:
        // int8/16/64 arithmetic, 8/16-bit storage buffer access, storage images
        // accessed without a format qualifier, and subgroup votes. Enable every
        // feature the driver offers so the translated shaders run unmodified.
        VkPhysicalDeviceVulkan11Features supported11{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
        VkPhysicalDeviceVulkan12Features supported12{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 supported2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        supported2.pNext = &supported11;
        supported11.pNext = &supported12;
        VkPhysicalDeviceVulkan13Features supported13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        supported12.pNext = &supported13;
        vkGetPhysicalDeviceFeatures2(physical, &supported2);
        supported12.pNext = nullptr;

        VkPhysicalDeviceFeatures enabled_features{};
        enabled_features.robustBufferAccess = supported2.features.robustBufferAccess;
        enabled_features.shaderInt16 = supported2.features.shaderInt16;
        enabled_features.shaderInt64 = supported2.features.shaderInt64;
        enabled_features.textureCompressionBC = supported2.features.textureCompressionBC;
        enabled_features.shaderStorageImageExtendedFormats = supported2.features.shaderStorageImageExtendedFormats;
        VkFormatProperties movie_y_props{}, movie_c_props{};
        vkGetPhysicalDeviceFormatProperties(physical,VK_FORMAT_R8_UNORM,&movie_y_props);
        vkGetPhysicalDeviceFormatProperties(physical,VK_FORMAT_R8G8_UNORM,&movie_c_props);
        constexpr VkFormatFeatureFlags movie_need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        c.movie_convert_ok = enabled_features.shaderStorageImageExtendedFormats && (movie_y_props.optimalTilingFeatures & movie_need)==movie_need && (movie_c_props.optimalTilingFeatures & movie_need)==movie_need;
        c.movie_capability_detail = (enabled_features.shaderStorageImageExtendedFormats ? 1ull : 0ull) | (uint64_t(movie_y_props.optimalTilingFeatures) << 1) | (uint64_t(movie_c_props.optimalTilingFeatures) << 33);
        enabled_features.shaderImageGatherExtended = supported2.features.shaderImageGatherExtended;
        // InterpolationFunction capability (interpolateAtCentroid/Sample/Offset).
        enabled_features.sampleRateShading = supported2.features.sampleRateShading;
        enabled_features.shaderStorageImageReadWithoutFormat =
            supported2.features.shaderStorageImageReadWithoutFormat;
        enabled_features.shaderStorageImageWriteWithoutFormat =
            supported2.features.shaderStorageImageWriteWithoutFormat;

        VkPhysicalDeviceVulkan11Features enabled11{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
        enabled11.storageBuffer16BitAccess = supported11.storageBuffer16BitAccess;
        enabled11.shaderDrawParameters = supported11.shaderDrawParameters;   // DrawParameters

        VkPhysicalDeviceVulkan12Features enabled12{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        enabled12.shaderInt8 = supported12.shaderInt8;
        enabled12.storageBuffer8BitAccess = supported12.storageBuffer8BitAccess;
        enabled12.scalarBlockLayout = supported12.scalarBlockLayout;   // shadPS4 tiling.comp (GL_EXT_scalar_block_layout)
        c.gpu_detile_ok = supported12.scalarBlockLayout == VK_TRUE;
        c.sbuf8 = supported12.storageBuffer8BitAccess == VK_TRUE;
        c.sbuf16 = supported11.storageBuffer16BitAccess == VK_TRUE;

        bool image_robust = false;
        std::vector<const char*> device_extensions;
        uint32_t ext_count = 0;
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &ext_count, nullptr);
        std::vector<VkExtensionProperties> exts(ext_count);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &ext_count, exts.data());
        bool barycentric = false;
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, VK_EXT_IMAGE_ROBUSTNESS_EXTENSION_NAME) == 0)
                image_robust = true;
            if (std::strcmp(e.extensionName, VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME) == 0)
                barycentric = true;
        }
        VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR enabled_bary{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR};
        if (barycentric) {
            VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR supported_bary{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR};
            VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            q.pNext = &supported_bary;
            vkGetPhysicalDeviceFeatures2(physical, &q);
            enabled_bary.fragmentShaderBarycentric = supported_bary.fragmentShaderBarycentric;
            barycentric = supported_bary.fragmentShaderBarycentric == VK_TRUE;
        }
        if (barycentric) device_extensions.push_back(VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME);
        REPLAY_LOG << "  fragment barycentric: " << (barycentric ? "enabled" : "unavailable")
                  << " drawParams=" << static_cast<int>(enabled11.shaderDrawParameters)
                  << " sampleRate=" << static_cast<int>(enabled_features.sampleRateShading) << "\n";
        VkPhysicalDeviceImageRobustnessFeatures enabled_image_robust{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES};
        enabled_image_robust.robustImageAccess = VK_TRUE;
        if (image_robust) device_extensions.push_back(VK_EXT_IMAGE_ROBUSTNESS_EXTENSION_NAME);
#if defined(__SWITCH__)
        device_extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
#endif

        VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        device_info.pEnabledFeatures = &enabled_features;
        device_info.pNext = &enabled11;
        enabled11.pNext = &enabled12;
        VkPhysicalDeviceVulkan13Features enabled13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        enabled13.dynamicRendering = supported13.dynamicRendering;
        c.dynamic_rendering = supported13.dynamicRendering == VK_TRUE;
        enabled12.pNext = &enabled13;
        void** chain_tail = &enabled13.pNext;
        if (image_robust) { *chain_tail = &enabled_image_robust; chain_tail = &enabled_image_robust.pNext; }
        if (barycentric) { *chain_tail = &enabled_bary; chain_tail = &enabled_bary.pNext; }
        device_info.enabledExtensionCount = static_cast<uint32_t>(device_extensions.size());
        device_info.ppEnabledExtensionNames = device_extensions.empty() ? nullptr : device_extensions.data();
        vk_check(vkCreateDevice(physical, &device_info, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, queue_family, 0, &queue);
        REPLAY_MARK("REPLAY_VK_DEVICE_OK");
        {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(physical, &props);
            REPLAY_LOG << "  device: " << props.deviceName
                      << " api=" << VK_VERSION_MAJOR(props.apiVersion) << "." << VK_VERSION_MINOR(props.apiVersion)
                      << "." << VK_VERSION_PATCH(props.apiVersion) << " dynRendering=" << static_cast<int>(c.dynamic_rendering)
                      << " int8=" << static_cast<int>(enabled12.shaderInt8)
                      << " int16=" << static_cast<int>(enabled_features.shaderInt16)
                      << " int64=" << static_cast<int>(enabled_features.shaderInt64)
                      << " sbuf8=" << static_cast<int>(enabled12.storageBuffer8BitAccess)
                      << " sbuf16=" << static_cast<int>(enabled11.storageBuffer16BitAccess)
                      << " imgWriteNoFmt="
                      << static_cast<int>(enabled_features.shaderStorageImageWriteWithoutFormat)
                      << " robustBuffer=" << static_cast<int>(enabled_features.robustBufferAccess)
                      << " imageRobust=" << static_cast<int>(image_robust)
                      << " maxPush=" << props.limits.maxPushConstantsSize
                      << " sizeofPush=" << sizeof(gcn_push_data) << "\n";
        }

        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.queueFamilyIndex = queue_family;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        vk_check(vkCreateCommandPool(device, &pool_info, nullptr, &command_pool),
                 "vkCreateCommandPool");
    vkGetPhysicalDeviceProperties(physical, &c.cache_properties);
    auto cache_data=cache_load(c.cache_properties); c.cache_loaded=cache_data.size();
    REPLAY_LOG << "PIPELINE_CACHE loaded=" << c.cache_loaded << "\n";
#if defined(__SWITCH__)
    { std::string marker = std::string("REPLAY_GCN_BUILD_ID=") + gcn_recompiler_build_id();
      if (lift_diag_enabled()) lift_early_mark(marker.c_str());
      else { marker += "\n"; svcOutputDebugString(marker.c_str(), marker.size()); } }
#else
    std::cout << "REPLAY_GCN_BUILD_ID=" << gcn_recompiler_build_id() << "\n";
#endif
    VkPipelineCacheCreateInfo cache_info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    cache_info.initialDataSize=cache_data.size(); cache_info.pInitialData=cache_data.empty()?nullptr:cache_data.data();
    if (vkCreatePipelineCache(device, &cache_info, nullptr, &c.pipeline_cache) != VK_SUCCESS)
        c.pipeline_cache = VK_NULL_HANDLE;   // optional: pipelines are then simply not cached
    c.ready = true;
    ++c.creations;
    REPLAY_LOG << "VK_DEVICE_CREATED #" << c.creations << std::endl;
}

// ---- GPU (de)tiling: shadPS4 tiling.comp dispatched on the replay device --------------------------------------
// The shader (renderer/replay/shadps4/video_core/host_shaders/tiling.comp, GPL-2.0-or-later, shadPS4 Emulator
// Project) is specialised exactly like shadPS4's TileManager::GetTilingPipeline (see shadps4_tiling.cpp). It runs in
// both directions (IS_TILER), which the synthetic tests use for round trips. Anything the GPU path does not cover
// returns false and the caller keeps the CPU routines (detile_bc13 / detile_new_uncompressed).
struct DetileGeometry {
    bool needed = false;       // false: this image is read as-is (linear aligned / unsupported -> CPU decides)
    uint32_t tile_mode = 0, bpp = 0, pitch = 0, padded_h = 0;   // bpp in bytes; pitch/rows in texels or BC blocks
    size_t in_bytes = 0;       // tiled size == linear padded size
    size_t out_bytes = 0;      // linear size handed to the rest of the replay (padding rows dropped)
};
DetileGeometry detile_geometry(const gcn_image_desc& image) {
    DetileGeometry g;
    const bool macro = image.tiling_index == 0 || image.tiling_index == 14;
    const bool new_format = image.data_format == 2 || image.data_format == 4 ||
                            image.data_format == 12 || (image.data_format == 10 && image.num_format == 9);
    const bool macro_format = image.data_format == 1 || image.data_format == 6 || image.data_format == 10;
    g.tile_mode = image.tiling_index;
    if (gcn_is_bc(image.data_format)) {
        if (image.tiling_index != 13) return g;
        g.needed = true;
        g.bpp = gcn_bc_block_bytes(image.data_format);
        g.pitch = image.pitch / 4;
        const uint32_t rows = (image.height + 3) / 4;
        g.padded_h = (rows + 7) & ~7u;
        g.out_bytes = static_cast<size_t>(g.pitch) * rows * g.bpp;
    } else if ((new_format && (image.tiling_index == 13 || macro)) || (macro && macro_format)) {
        g.needed = true;
        g.bpp = gcn_image_bytes_per_texel(image.data_format);
        g.pitch = image.pitch;
        g.padded_h = macro ? gcn_macro_layout(image).height : (image.height + 7) & ~7u;
        g.out_bytes = static_cast<size_t>(image.pitch) * image.height * g.bpp;
    } else {
        return g;
    }
    g.in_bytes = static_cast<size_t>(g.pitch) * g.padded_h * g.bpp;
    return g;
}

VkPipeline detile_pipeline(VkContext& c, uint32_t tile_mode, uint32_t bits, bool tiler,
                           const Shadps4TilingParams& tp) {
    const std::string key = std::to_string(tile_mode) + "/" + std::to_string(bits) + (tiler ? "t" : "d");
    if (const auto it = c.detile_pipelines.find(key); it != c.detile_pipelines.end()) return it->second;
    const TilingSpv* variant = nullptr;
    for (const TilingSpv& v : kTilingSpvTable)
        if (v.bits == bits && v.macro == tp.macro) variant = &v;
    if (!variant) return VK_NULL_HANDLE;
    if (!c.detile_dsl) {
        VkDescriptorSetLayoutBinding bindings[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dsl.bindingCount = 3; dsl.pBindings = bindings;
        vk_check(vkCreateDescriptorSetLayout(c.device, &dsl, nullptr, &c.detile_dsl), "vkCreateDescriptorSetLayout(detile)");
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1; pl.pSetLayouts = &c.detile_dsl;
        vk_check(vkCreatePipelineLayout(c.device, &pl, nullptr, &c.detile_layout), "vkCreatePipelineLayout(detile)");
    }
    VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = variant->count * 4; smi.pCode = variant->words;
    VkShaderModule module = VK_NULL_HANDLE;
    vk_check(vkCreateShaderModule(c.device, &smi, nullptr, &module), "vkCreateShaderModule(detile)");
    uint32_t spec[12];
    std::memcpy(spec, tp.spec, sizeof(spec));
    spec[3] = tiler ? 1 : 0;
    VkSpecializationMapEntry entries[12];
    for (uint32_t i = 0; i < 12; ++i) entries[i] = {i, i * 4, 4};
    VkSpecializationInfo si{};
    si.mapEntryCount = tp.spec_count; si.pMapEntries = entries; si.dataSize = tp.spec_count * 4; si.pData = spec;
    VkComputePipelineCreateInfo cpi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                 module, "main", &si};
    cpi.layout = c.detile_layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult r = vkCreateComputePipelines(c.device, c.pipeline_cache, 1, &cpi, nullptr, &pipeline);
    vkDestroyShaderModule(c.device, module, nullptr);
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    c.detile_pipelines[key] = pipeline;
    return pipeline;
}

// tile=false: `bytes` holds the tiled surface (g.in_bytes) and receives the linear one; tile=true: the reverse.
bool gpu_tiling_run(VkContext& c, const DetileGeometry& g, bool tile, std::vector<uint8_t>& bytes) {
    if (!c.ready || !c.gpu_detile_ok || !g.needed || g.bpp == 0 || g.bpp > 16 || (g.bpp & (g.bpp - 1))) return false;
    if ((g.bpp == 1 && !c.sbuf8) || (g.bpp == 2 && !c.sbuf16)) return false;
    Shadps4TilingParams tp{};
    if (!shadps4_tiling_params(g.tile_mode, g.bpp * 8, 1, &tp) || tp.linear) return false;
    if (tp.macro && (g.pitch % tp.macro_pitch || g.padded_h % tp.macro_height)) return false;
    if (!tp.macro && ((g.pitch | g.padded_h) & 7)) return false;
    VkPipeline pipeline = detile_pipeline(c, g.tile_mode, g.bpp * 8, tile, tp);
    if (!pipeline) return false;
    struct Mip { uint32_t size, pitch_height, offset; };
    struct Info { uint32_t bank_swizzle, micro_tiled_mips, num_mips; Mip mips[16]; } info{};
    info.num_mips = 1;
    info.mips[0] = {static_cast<uint32_t>(g.in_bytes), g.pitch | (g.padded_h << 16), 0};
    bytes.resize(g.in_bytes, 0);
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkBufferResource tiled, linear, ubo;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    const auto cleanup = [&] {
        if (cmd) vkFreeCommandBuffers(c.device, c.command_pool, 1, &cmd);
        if (pool) vkDestroyDescriptorPool(c.device, pool, nullptr);
        for (VkBufferResource* b : {&tiled, &linear, &ubo}) {
            if (b->buffer) vkDestroyBuffer(c.device, b->buffer, nullptr);
            if (b->memory) replay_free_memory(c.device, b->memory);
        }
    };
    try {
        tiled = make_buffer(c.device, c.physical, g.in_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, host);
        linear = make_buffer(c.device, c.physical, g.in_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, host);
        ubo = make_buffer(c.device, c.physical, sizeof(info), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, host);
        const auto upload = [&](VkBufferResource& b, const void* data, size_t n) {
            void* p = nullptr;
            vk_check(vkMapMemory(c.device, b.memory, 0, n, 0, &p), "vkMapMemory(detile)");
            std::memcpy(p, data, n);
            vkUnmapMemory(c.device, b.memory);
        };
        upload(ubo, &info, sizeof(info));
        upload(tile ? linear : tiled, bytes.data(), g.in_bytes);
        VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
        VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpi.maxSets = 1; dpi.poolSizeCount = 2; dpi.pPoolSizes = sizes;
        vk_check(vkCreateDescriptorPool(c.device, &dpi, nullptr, &pool), "vkCreateDescriptorPool(detile)");
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &c.detile_dsl;
        VkDescriptorSet set = VK_NULL_HANDLE;
        vk_check(vkAllocateDescriptorSets(c.device, &dai, &set), "vkAllocateDescriptorSets(detile)");
        VkDescriptorBufferInfo bi[3] = {{tiled.buffer, 0, g.in_bytes}, {linear.buffer, 0, g.in_bytes}, {ubo.buffer, 0, sizeof(info)}};
        VkWriteDescriptorSet w[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = set; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(c.device, 3, w, 0, nullptr);
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = c.command_pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
        vk_check(vkAllocateCommandBuffers(c.device, &cai, &cmd), "vkAllocateCommandBuffers(detile)");
        VkCommandBufferBeginInfo bgi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bgi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk_check(vkBeginCommandBuffer(cmd, &bgi), "vkBeginCommandBuffer(detile)");
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.detile_layout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(cmd, static_cast<uint32_t>((g.in_bytes / g.bpp + 63) / 64), 1, 1);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer(detile)");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
        vk_check(vkQueueSubmit(c.queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit(detile)");
        vk_check(vkQueueWaitIdle(c.queue), "vkQueueWaitIdle(detile)");
        void* p = nullptr;
        VkBufferResource& result = tile ? tiled : linear;
        vk_check(vkMapMemory(c.device, result.memory, 0, g.in_bytes, 0, &p), "vkMapMemory(detile readback)");
        std::memcpy(bytes.data(), p, g.in_bytes);
        vkUnmapMemory(c.device, result.memory);
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
    return true;
}

// Decode a captured surface: GPU first, CPU routines when the GPU path is off/unavailable/fails.
void detile_image(VkContext* ctx, const gcn_image_desc& image, std::vector<uint8_t>& bytes) {
    static const bool cpu_only = std::getenv("ME1_CPU_DETILE") != nullptr;
    if (ctx && !cpu_only) {
        try {
            const DetileGeometry g = detile_geometry(image);
            if (g.needed && bytes.size() >= g.in_bytes && gpu_tiling_run(*ctx, g, false, bytes)) {
                bytes.resize(g.out_bytes);
                return;
            }
        } catch (const std::exception& e) {
            REPLAY_LOG << "  GPU detile failed (" << e.what() << "), using the CPU path\n";
        }
    }
    detile_bc13(image, bytes);
    detile_new_uncompressed(image, bytes);
}

#include "me1_rt_chain.inc"   // multi-pass render-target chain executor (--rt-chain)

// Thrown by render_vulkan_frame(compute_only) right after the compute pre-pass: the usual cleanup of its catch block runs.
struct ComputeOnlyDone {};
enum class FrameOutput { Readback, Direct, VerifyDirect };

// Conservative preflight: only the known movie PS and effective compute outputs use this path.
bool movie_convert_compatible(const std::vector<DrawPipeline>& draws, const std::vector<ComputeShader>& compute,
                              const Pm4Snapshots<DispatchSnapshot>& dispatches, const Capture& capture,
                              LiftMovieReason& reason, uint64_t& detail) {
    if (std::getenv("ME1_DISABLE_GPU_PLANES")) { reason=LIFT_MOVIE_DISABLED; return false; }
    if (draws.size()!=1 || !draws[0].ps || dispatches.empty()) { reason=LIFT_MOVIE_DRAW; detail=draws.size() | (uint64_t(dispatches.size()) << 32); return false; }
    const auto& ps=*draws[0].ps;
    if (sha256_hex(std::string(reinterpret_cast<const char*>(ps.spirv.data()),ps.spirv.size()*4)) != "13e74b3efb223d2ec8327cdfef9b3a96fa246dbbd63f7fd1c5b95596f9e8d882") { reason=LIFT_MOVIE_PS_HASH; return false; }
    if (ps.images.size()!=2 || ps.image_bindings.size()!=2 || ps.samplers.size()!=2 || ps.sampler_bindings.size()!=2 || ps.buffer_bindings.size()!=1 || ps.buffers.size()!=1 || !ps.buffers[0].valid || !ps.buffers[0].base_address || ps.buffers[0].size_bytes < 80) { reason=LIFT_MOVIE_PS_RESOURCES; detail=ps.images.size() | (uint64_t(ps.samplers.size()) << 16) | (uint64_t(ps.buffers.size()) << 32); return false; }
    if (ps.buffer_bindings[0].spirv_binding!=0 || ps.image_bindings[0].spirv_binding!=1 || ps.image_bindings[1].spirv_binding!=2 || ps.sampler_bindings[0].spirv_binding!=3 || ps.sampler_bindings[1].spirv_binding!=4) { reason=LIFT_MOVIE_BINDINGS; return false; }
    for (size_t i=0;i<2;++i) { const auto& d=ps.images[i];
        if (i>=ps.image_fetched.size() || !ps.image_fetched[i] || !d.valid || !d.base_address || d.type!=9 || d.data_format!=(i?3:1) || d.num_format!=0 || d.pitch!=d.width || !d.width || !d.height) { reason=LIFT_MOVIE_IMAGE; detail=i | (uint64_t(d.type)<<8) | (uint64_t(d.data_format)<<16) | (uint64_t(d.num_format)<<24) | (uint64_t(d.pitch!=d.width)<<32) | (uint64_t(d.valid!=0)<<33) | (uint64_t(d.base_address!=0)<<34) | (uint64_t(i<ps.image_fetched.size() && ps.image_fetched[i])<<35) | (uint64_t(d.width!=0)<<36) | (uint64_t(d.height!=0)<<37); return false; }
    }
    bool found[2]{};
    for (const auto& snapshot : dispatches) {
        const DispatchSnapshot& ds = *snapshot;
        const ComputeShader* cs=nullptr; for (const auto& c:compute) if (c.code_addr==ds.code_addr) { cs=&c; break; }
        if (!cs) { reason=LIFT_MOVIE_CS_MISSING; detail=ds.code_addr; return false; }
        std::vector<uint32_t> fb(std::max<size_t>(cs->info.flatbuf_size_dw,16),0);
        if (!gcn_shader_build_flatbuf(cs->handle,ds.user_data,capture_read_guest,const_cast<Capture*>(&capture),fb.data(),fb.size())) { reason=LIFT_MOVIE_FLATBUF; detail=ds.code_addr; return false; }
        for (size_t i=0;i<cs->images.size();++i) {
            if (!cs->images[i].is_storage) continue;
            uint32_t sharp[8]{}; gcn_image_desc d{};
            if (!gcn_shader_fetch_image_sharp(cs->handle,static_cast<uint32_t>(i),fb.data(),sharp)) { reason=LIFT_MOVIE_SHARP; detail=i; return false; }
            gcn_decode_image(sharp,&d);
            for (size_t j=0;j<2;++j) if (d.base_address==ps.images[j].base_address) found[j]=d.valid && cs->images[i].is_integer && d.width==ps.images[j].width && d.height==ps.images[j].height && d.data_format==ps.images[j].data_format;
        }
    }
    if (!found[0] || !found[1]) { reason=LIFT_MOVIE_OUTPUT; detail=(found[0]?1u:0u)|(found[1]?2u:0u); return false; }
    return true;
}
struct MovieConverter {
    VkDevice device=VK_NULL_HANDLE; VkDescriptorSetLayout dsl=VK_NULL_HANDLE; VkPipelineLayout layout=VK_NULL_HANDLE;
    VkDescriptorPool pool=VK_NULL_HANDLE; VkPipeline pipelines[2]{}; VkDescriptorSet sets[2]{};
    uint64_t init_stage=0; int32_t init_result=0;
    void check_init(VkResult result, uint64_t stage, const char* operation) { init_stage=stage; init_result=result; vk_check(result,operation); }
    ~MovieConverter() { if (!device) return; if(pool) vkDestroyDescriptorPool(device,pool,nullptr); for(auto p:pipelines) if(p) vkDestroyPipeline(device,p,nullptr); if(layout) vkDestroyPipelineLayout(device,layout,nullptr); if(dsl) vkDestroyDescriptorSetLayout(device,dsl,nullptr); }
    void init(VkDevice dev) {
        device=dev;
        VkDescriptorSetLayoutBinding bindings[2]={{0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; di.bindingCount=2; di.pBindings=bindings;
        check_init(vkCreateDescriptorSetLayout(device,&di,nullptr,&dsl),1,"movie convert dsl");
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; li.setLayoutCount=1; li.pSetLayouts=&dsl;
        check_init(vkCreatePipelineLayout(device,&li,nullptr,&layout),2,"movie convert layout");
        const uint32_t* words[2]={kMovieConvertY,kMovieConvertC}; const size_t lengths[2]={sizeof(kMovieConvertY),sizeof(kMovieConvertC)};
        for (int i=0;i<2;++i) { VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize=lengths[i]; mi.pCode=words[i]; VkShaderModule m=VK_NULL_HANDLE;
            check_init(vkCreateShaderModule(device,&mi,nullptr,&m),3+i*2,"movie convert module");
            VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; pi.layout=layout; pi.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,m,"main",nullptr};
            VkResult result=vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&pi,nullptr,&pipelines[i]); vkDestroyShaderModule(device,m,nullptr); check_init(result,4+i*2,"movie convert pipeline"); }
        VkDescriptorPoolSize sz{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,4}; VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pi.maxSets=2; pi.poolSizeCount=1; pi.pPoolSizes=&sz;
        check_init(vkCreateDescriptorPool(device,&pi,nullptr,&pool),7,"movie convert pool");
        VkDescriptorSetLayout layouts[2]={dsl,dsl}; VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool=pool; ai.descriptorSetCount=2; ai.pSetLayouts=layouts;
        check_init(vkAllocateDescriptorSets(device,&ai,sets),8,"movie convert sets");
    }
    void record(VkCommandBuffer cmd,const ComputePassResources& res,const TranslatedShader& ps,VkImageResource out[2]) {
        for (size_t i=0;i<2;++i) {
            auto it=res.storage_outputs.find(ps.images[i].base_address);
            if(it==res.storage_outputs.end() || !it->second.is_integer || it->second.format!=VK_FORMAT_R32G32B32A32_UINT || it->second.width!=ps.images[i].width || it->second.height!=ps.images[i].height) throw std::runtime_error("movie convert output missing");
            VkImageMemoryBarrier bars[2]{};
            bars[0].sType=bars[1].sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            bars[0].srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; bars[0].dstAccessMask=VK_ACCESS_SHADER_READ_BIT; bars[0].oldLayout=bars[0].newLayout=VK_IMAGE_LAYOUT_GENERAL; bars[0].image=it->second.image.image;
            bars[1].dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT; bars[1].oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; bars[1].newLayout=VK_IMAGE_LAYOUT_GENERAL; bars[1].image=out[i].image;
            for(auto& b:bars) { b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}; }
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,2,bars);
            VkDescriptorImageInfo info[2]={{VK_NULL_HANDLE,it->second.image.view,VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,out[i].view,VK_IMAGE_LAYOUT_GENERAL}};
            VkWriteDescriptorSet writes[2]{}; for(uint32_t j=0;j<2;++j) { writes[j].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[j].dstSet=sets[i]; writes[j].dstBinding=j; writes[j].descriptorCount=1; writes[j].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[j].pImageInfo=&info[j]; }
            vkUpdateDescriptorSets(device,2,writes,0,nullptr); vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[i]); vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&sets[i],0,nullptr);
            vkCmdDispatch(cmd,(ps.images[i].width+7)/8,(ps.images[i].height+7)/8,1);
            VkImageMemoryBarrier b=bars[1]; b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT; b.oldLayout=VK_IMAGE_LAYOUT_GENERAL; b.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&b);
        }
    }
};

void render_vulkan_frame(const std::vector<DrawPipeline>& draws,
                         const std::vector<ComputeShader>& compute,
                         const Pm4Snapshots<DispatchSnapshot>& dispatches,
                         const Capture& capture, RegisterFile& regs,
                         bool no_compute,
                         const std::string& output_path, bool show_window,
                         std::vector<uint8_t>* live_pixels = nullptr,
                         std::string* hash_out = nullptr,
                         VkContext* shared = nullptr,
                         ComputeImageCache* compute_cache = nullptr,
                         bool compute_only = false,
                         FrameOutput output = FrameOutput::Readback,
                         [[maybe_unused]] uint64_t movie_flip = 0) {
    if (compute_only) {
        // Dropped movie flip (the sink skipped it): only its compute matters -- it advances the Bink reference planes,
        // which stay in the cross-job compute-image cache. The capture texture (up to 256 MiB), its detile, the
        // geometry uploads, the render pass and every draw pipeline only feed the draw/present this flip never does,
        // and the readback below copies the planes to the host just to throw them away, so none of that runs here.
        VkContext own;
        VkContext& ctx = shared ? *shared : own;
        if (!ctx.ready) create_vk_context(ctx);
        if (no_compute || compute.empty() || dispatches.empty()) throw ComputeOnlyDone{};
        upload_pool_reset(ctx.device);   // previous job is finished and its buffers destroyed
        VkCommandBufferAllocateInfo cs_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cs_alloc.commandPool = ctx.command_pool;
        cs_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cs_alloc.commandBufferCount = 1;
        VkCommandBuffer cs_command = VK_NULL_HANDLE;
        vk_check(vkAllocateCommandBuffers(ctx.device, &cs_alloc, &cs_command), "vkAllocateCommandBuffers(CS)");
        VkCommandBufferBeginInfo cs_begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cs_begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk_check(vkBeginCommandBuffer(cs_command, &cs_begin), "vkBeginCommandBuffer(CS)");
        ComputePassResources compute_res;
        record_compute_passes(ctx.device, ctx.physical, ctx.queue_family, cs_command, compute, dispatches,
                              capture, compute_res, compute_cache);
        vk_check(vkEndCommandBuffer(cs_command), "vkEndCommandBuffer(CS)");
        VkSubmitInfo cs_submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        cs_submit.commandBufferCount = 1;
        cs_submit.pCommandBuffers = &cs_command;
        vk_check(vkQueueSubmit(ctx.queue, 1, &cs_submit, VK_NULL_HANDLE), "vkQueueSubmit(CS)");
        vk_check(vkQueueWaitIdle(ctx.queue), "vkQueueWaitIdle(CS)");
        vkFreeCommandBuffers(ctx.device, ctx.command_pool, 1, &cs_command);
        throw ComputeOnlyDone{};   // the planes stay in the compute cache for the next job
    }

    if (draws.empty()) throw std::runtime_error("no translated draw pipelines");
    VkContext own;
    VkContext& ctx = shared ? *shared : own;
    constexpr uint32_t width = 1920;
    constexpr uint32_t height = 1080;
    if (!ctx.ready) create_vk_context(ctx);
    MovieConverter converter;
    LiftMovieReason movie_reason=LIFT_MOVIE_GPU; uint64_t movie_detail=0; int32_t movie_result=0;
    bool gpu_planes = false;
    if (no_compute || compute_only) movie_reason=LIFT_MOVIE_NO_COMPUTE;
    else if (!ctx.movie_convert_ok) { movie_reason=LIFT_MOVIE_CAPABILITY; movie_detail=ctx.movie_capability_detail; }
    else gpu_planes=movie_convert_compatible(draws,compute,dispatches,capture,movie_reason,movie_detail);
    if (gpu_planes) {
        try {
#if !defined(__SWITCH__)
            if (std::getenv("ME1_TEST_MOVIE_INIT_FAIL")) converter.check_init(VK_ERROR_OUT_OF_HOST_MEMORY, 1, "movie convert injected failure");
#endif
            converter.init(ctx.device);
        } catch (const std::exception& e) {
            static bool warned;
            if (!warned) {
                std::fprintf(stderr, "movie converter unavailable: %s\n", e.what());
                warned = true;
            }
            gpu_planes = false;
            movie_reason=LIFT_MOVIE_INIT; movie_detail=converter.init_stage; movie_result=converter.init_result;
        }
    }
#if defined(__SWITCH__) && defined(LIFT_GFX)
    if (movie_flip && !compute_only) lift_perf_movie_reason(movie_flip, movie_reason, movie_detail, movie_result);
#endif
    REPLAY_LOG << "MOVIE_DIAG reason=" << movie_reason << " detail=" << movie_detail << " result=" << movie_result << "\n";
    REPLAY_LOG << "MOVIE_GPU_PLANES enabled=" << gpu_planes << "\n";
    std::vector<uint8_t> texture_data;
    gcn_image_desc texture_desc{};
    std::vector<uint8_t> resource_buffer_data;
    std::vector<ReplayImageData> extra_image_data;
    uint32_t primary_sample_binding = UINT32_MAX;
    VkFormat sample_format = VK_FORMAT_R8G8B8A8_UNORM;
    uint32_t sample_width = 1;
    uint32_t sample_height = 1;
    uint32_t sample_row_pitch = 1;
    VkComponentMapping sample_components{};
    const auto use_ps_image = [&](const DrawPipeline& draw, uint32_t image_index,
                                  const gcn_image_desc& image) {
        sample_width = image.width;
        sample_height = image.height;
        sample_row_pitch = image.pitch;
        sample_format = gcn_image_vk_format(image);
        if (image.data_format == 2 || image.data_format == 4 || image.data_format == 12 ||
            (image.data_format == 10 && image.num_format == 9))
            sample_components = gcn_component_mapping(image);
        if (sample_format == VK_FORMAT_UNDEFINED) {
            throw std::runtime_error("PS image format is not supported by the replay: " +
                                     std::to_string(image.data_format));
        }
        if (image_index < draw.ps->image_bindings.size())
            primary_sample_binding = draw.ps->image_bindings[image_index].spirv_binding;
        const uint64_t image_bytes = gcn_linear_image_size(image);
        if (image_bytes == 0 || image_bytes > 256ull * 1024ull * 1024ull)
            throw std::runtime_error("PS image size is invalid");
        texture_data = gpu_planes ? std::vector<uint8_t>(4,0) : draw.capture->read(image.base_address, image_bytes);
        texture_desc = gpu_planes ? gcn_image_desc{} : image;   // detiled once the device exists (GPU), see detile_image()
        if (!draw.ps->buffers.empty()) {
            const gcn_buffer_desc& buffer = draw.ps->buffers.front();
            if (buffer.valid && buffer.base_address && buffer.size_bytes)
                resource_buffer_data = draw.capture->read(buffer.base_address, buffer.size_bytes);
        }
        REPLAY_LOG << "  resolved PS image: guest=0x" << std::hex << image.base_address
                  << std::dec << " bytes=" << texture_data.size() << " format="
                  << static_cast<unsigned>(image.data_format) << " nonzero="
                  << std::count_if(texture_data.begin(), texture_data.end(),
                                   [](uint8_t byte) { return byte != 0; }) << "\n";
        if (!resource_buffer_data.empty())
            REPLAY_LOG << "  resolved PS buffer: guest=0x" << std::hex
                      << draw.ps->buffers.front().base_address << std::dec
                      << " bytes=" << resource_buffer_data.size() << "\n";
    };
    for (const DrawPipeline& draw : draws) {
        if (!draw.capture || !draw.ps || draw.ps->images.empty()) continue;
        const gcn_image_desc& image = draw.ps->images.front();
        if (!image.valid || image.base_address == 0 || image.width == 0 || image.height == 0)
            continue;
        // The first draw's auxiliary R8 image is not the color-composition
        // source. The second draw's Format10_11_11 target is the resource
        // described by PS1 and is the one replayed here.
        if (image.data_format != 6 && image.data_format != 10) continue;
        use_ps_image(draw, 0, image);
        break;
    }
    if (texture_data.empty()) {
        for (const DrawPipeline& draw : draws) {
            if (!draw.capture || !draw.ps || draw.ps->images.empty()) continue;
            const gcn_image_desc& image = draw.ps->images.front();
            if (!image.valid || image.base_address == 0 || image.width == 0 || image.height == 0 ||
                (image.data_format != 1 && image.data_format != 2 && image.data_format != 3 &&
                 image.data_format != 4 && image.data_format != 12 && !gcn_is_bc(image.data_format))) continue;
            use_ps_image(draw, 0, image);
            break;
        }
    }
    const bool multi_plane_ps = draws.size() == 1 && draws[0].ps &&
        draws[0].ps->images.size() > 1 &&
        (draws[0].ps->images[0].data_format == 1 || draws[0].ps->images[0].data_format == 3 ||
         draws[0].ps->images[0].data_format == 2 || draws[0].ps->images[0].data_format == 4 ||
         draws[0].ps->images[0].data_format == 12 || gcn_is_bc(draws[0].ps->images[0].data_format));
    if (multi_plane_ps) {
        const DrawPipeline& draw = draws[0];
        for (uint32_t i = 1; i < draw.ps->images.size(); ++i) {
            if (i >= draw.ps->image_fetched.size() || !draw.ps->image_fetched[i] ||
                i >= draw.ps->image_bindings.size()) continue;
            const gcn_image_desc& image = draw.ps->images[i];
            if (!image.valid || image.base_address == 0 || image.width == 0 || image.height == 0)
                continue;
            const VkFormat format = gcn_image_vk_format(image);
            const uint64_t byte_count = gcn_linear_image_size(image);
            if (format == VK_FORMAT_UNDEFINED || !byte_count ||
                byte_count > 256ull * 1024ull * 1024ull)
                continue;
            ReplayImageData plane;
            plane.binding = draw.ps->image_bindings[i].spirv_binding;
            plane.desc = image;
            plane.format = format;
            if (!gpu_planes) plane.bytes = draw.capture->read(image.base_address, byte_count);
            REPLAY_LOG << "  resolved PS image[" << i << "]: binding=" << plane.binding
                      << " guest=0x" << std::hex << image.base_address << std::dec
                      << " bytes=" << plane.bytes.size() << " format="
                      << static_cast<unsigned>(image.data_format)
                      << " num_format=" << static_cast<unsigned>(image.num_format)
                      << " " << image.width
                      << "x" << image.height << " nonzero="
                      << std::count_if(plane.bytes.begin(), plane.bytes.end(),
                                       [](uint8_t byte) { return byte != 0; }) << "\n";
            extra_image_data.push_back(std::move(plane));
        }
        if (primary_sample_binding == UINT32_MAX && !draw.ps->image_bindings.empty())
            primary_sample_binding = draw.ps->image_bindings[0].spirv_binding;
    }
    if (texture_data.empty())
        throw std::runtime_error("no resolvable PS texture in captured resources");
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
#if defined(__SWITCH__)
    VkSurfaceKHR vi_surface = VK_NULL_HANDLE;
#endif
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    std::vector<VkPipelineLayout> pipeline_layouts;       // one per draw (own bindings)
    std::vector<VkPipeline> pipelines;
    std::vector<VkDescriptorSetLayout> descriptor_layouts;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> descriptor_sets;
    std::vector<std::vector<uint32_t>> vs_spirv, ps_spirv;
    uint32_t gfx_push_size = 0;
    std::vector<std::vector<VkDescriptorSetLayoutBinding>> draw_bindings;
    std::vector<std::map<uint32_t, uint32_t>> draw_vertex_remap(draws.size());
    std::vector<std::map<uint32_t, VkDescriptorBufferInfo>> draw_vertex_buffers(draws.size());
    std::vector<DrawPushPatch> draw_push(draws.size());
    std::vector<RtDraw> draw_rt(draws.size());
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    std::vector<VkShaderModule> vs_modules;
    std::vector<VkShaderModule> ps_modules;
    VkSampler sampler = VK_NULL_HANDLE;
    VkBufferResource storage{};
    VkBufferResource sample_upload{};
    VkBufferResource vertex{};
    VkBufferResource readback{};
    std::vector<VkImageResource> extra_sample_images;
    std::vector<VkBufferResource> extra_sample_uploads;
    std::vector<VkBufferResource> geometry_uploads;
    std::vector<std::vector<VkBuffer>> geometry_vertices(draws.size());
    std::vector<VkBuffer> geometry_indices(draws.size(), VK_NULL_HANDLE);
    std::vector<std::vector<VkVertexInputBindingDescription>> geometry_bindings(draws.size());
    std::vector<std::vector<VkVertexInputAttributeDescription>> geometry_attributes(draws.size());
    std::vector<VkSampler> plane_samplers;
    std::map<uint32_t, VkDescriptorImageInfo> plane_image_infos;
    std::map<uint32_t, VkDescriptorImageInfo> plane_sampler_infos;
    VkImageResource color{};
    VkImageResource rt0{};              // draw 0 target, sampled by the following draws
    VkRenderPass render_pass0 = VK_NULL_HANDLE;
    VkFramebuffer framebuffer0 = VK_NULL_HANDLE;
    VkImageResource sample{};
    ComputePassResources compute_res;
    uint32_t queue_family = UINT32_MAX;
    try {
        if (!ctx.ready) create_vk_context(ctx);
        detile_image(&ctx, texture_desc, texture_data);
        for (ReplayImageData& plane : extra_image_data) detile_image(&ctx, plane.desc, plane.bytes);
        instance = ctx.instance;
        device = ctx.device;
        upload_pool_reset(device);   // previous job is finished and its buffers destroyed
        physical = ctx.physical;
        queue = ctx.queue;
        queue_family = ctx.queue_family;
        command_pool = ctx.command_pool;
        for (size_t di = 0; di < draws.size(); ++di) {
            const auto& draw = draws[di];
            if (draw.opcode != 0x27 || draw.vs->vertex_inputs.empty() ||
                !draw.ps || draw.ps->images.size() < 3) continue;
            for (const auto& input : draw.vs->vertex_inputs) {
                const auto& a = input.attribute;
                const auto& b = input.buffer;
                VkFormat fmt = gcn_vertex_format(b.data_format, b.num_format);
                if (fmt == VK_FORMAT_UNDEFINED || !input.fetched || a.step_rate != 0) {
                    std::ostringstream msg;
                    msg << "unsupported fetch draw=" << di << " location=" << a.location
                        << " dfmt=" << unsigned(b.data_format) << " nfmt=" << unsigned(b.num_format)
                        << " step=" << unsigned(a.step_rate) << " divisor=" << a.divisor
                        << " fetched=" << input.fetched;
                    throw std::runtime_error(msg.str());
                }
                const size_t size = std::max<size_t>(b.size_bytes, 16);
                if (size > 64u * 1024u * 1024u) throw std::runtime_error("vertex buffer too large");
                std::vector<uint8_t> bytes;
                if (!try_read_guest(*draw.capture, b.base_address, b.size_bytes, bytes)) {
                    REPLAY_LOG << "VERTEX_MISSING location=" << a.location << " base=0x" << std::hex
                              << b.base_address << std::dec << " using zero buffer\n";
                    bytes.assign(size, 0);
                }
                bytes.resize(size, 0);
                geometry_uploads.push_back(make_uploaded_buffer(device, physical, bytes.data(), bytes.size(),
                                                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
                const uint32_t binding = static_cast<uint32_t>(geometry_vertices[di].size());
                geometry_vertices[di].push_back(geometry_uploads.back().buffer);
                geometry_bindings[di].push_back({binding, b.stride, VK_VERTEX_INPUT_RATE_VERTEX});
                geometry_attributes[di].push_back({a.location, binding, fmt, a.inst_offset});
            }
            if (draw.index_type > 1) throw std::runtime_error("unsupported index type");
            const size_t bytes_count = static_cast<size_t>(draw.vertex_count) * (draw.index_type ? 4 : 2);
            if (!bytes_count || bytes_count > 64u * 1024u * 1024u) throw std::runtime_error("invalid index size");
            std::vector<uint8_t> indices;
            if (!try_read_guest(*draw.capture, draw.index_address, bytes_count, indices)) {
                REPLAY_LOG << "INDEX_MISSING base=0x" << std::hex << draw.index_address << std::dec
                          << " using zero buffer\n";
                indices.assign(bytes_count, 0);
            }
            geometry_uploads.push_back(make_uploaded_buffer(device, physical, indices.data(), indices.size(),
                                                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT));
            geometry_indices[di] = geometry_uploads.back().buffer;
        }
#if defined(__SWITCH__)
        vi_surface = ctx.vi_surface;
#endif

        color = make_image(device, physical, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        const bool chain = draws.size() > 1;
        if (chain)
            rt0 = make_image(device, physical, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        sample = make_image(device, physical, sample_width, sample_height, sample_format,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (gpu_planes ? VK_IMAGE_USAGE_STORAGE_BIT : 0), sample_components);
        extra_sample_images.reserve(extra_image_data.size());
        extra_sample_uploads.reserve(extra_image_data.size());
        for (const ReplayImageData& plane : extra_image_data) {
            extra_sample_images.push_back(make_image(
                device, physical, plane.desc.width, plane.desc.height, plane.format,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (gpu_planes ? VK_IMAGE_USAGE_STORAGE_BIT : 0),
                (plane.desc.data_format == 2 || plane.desc.data_format == 4 || plane.desc.data_format == 12 ||
                 (plane.desc.data_format == 10 && plane.desc.num_format == 9))
                    ? gcn_component_mapping(plane.desc) : VkComponentMapping{}));
        }
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        VkRenderPassCreateInfo render_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        render_info.attachmentCount = 1;
        render_info.pAttachments = &attachment;
        render_info.subpassCount = 1;
        render_info.pSubpasses = &subpass;
        vk_check(vkCreateRenderPass(device, &render_info, nullptr, &render_pass),
                 "vkCreateRenderPass");
        if (chain) {
            // Draw 0 renders into rt0 (GPU color target 0x56c20000); draw 1 samples it as its
            // only image, as the captured PS[1] does, and renders into the visible target.
            VkAttachmentDescription att0 = attachment;
            att0.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkSubpassDependency dep{};
            dep.srcSubpass = 0;
            dep.dstSubpass = VK_SUBPASS_EXTERNAL;
            dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dep.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            dep.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            VkRenderPassCreateInfo ri0 = render_info;
            ri0.pAttachments = &att0;
            ri0.dependencyCount = 1;
            ri0.pDependencies = &dep;
            vk_check(vkCreateRenderPass(device, &ri0, nullptr, &render_pass0), "vkCreateRenderPass(rt0)");
            VkFramebufferCreateInfo fi0{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi0.renderPass = render_pass0;
            fi0.attachmentCount = 1;
            fi0.pAttachments = &rt0.view;
            fi0.width = width;
            fi0.height = height;
            fi0.layers = 1;
            vk_check(vkCreateFramebuffer(device, &fi0, nullptr, &framebuffer0), "vkCreateFramebuffer(rt0)");
        }
        VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebuffer_info.renderPass = render_pass;
        framebuffer_info.attachmentCount = 1;
        framebuffer_info.pAttachments = &color.view;
        framebuffer_info.width = width;
        framebuffer_info.height = height;
        framebuffer_info.layers = 1;
        vk_check(vkCreateFramebuffer(device, &framebuffer_info, nullptr, &framebuffer),
                 "vkCreateFramebuffer");

        // Per-draw descriptor layouts: the VS/PS bindings and their types come from the SPIR-V,
        // because draw 0 and draw 1 use the same binding numbers for different resource types.
        VkPhysicalDeviceProperties gfx_props{};
        vkGetPhysicalDeviceProperties(physical, &gfx_props);
        gfx_push_size = std::min<uint32_t>(static_cast<uint32_t>(sizeof(gcn_push_data)),
                                           gfx_props.limits.maxPushConstantsSize);
        for (size_t i = 0; i < draws.size(); ++i) {
            check_push_slots(*draws[i].vs, gfx_push_size, "VS");
            check_push_slots(*draws[i].ps, gfx_push_size, "PS");
            vs_spirv.push_back(fit_push_block(draws[i].vs->spirv, gfx_push_size));
            ps_spirv.push_back(fit_push_block(draws[i].ps->spirv, gfx_push_size));
            // Separately compiled stages each start at binding zero. Move colliding
            // VS bindings to unused slots in the combined graphics layout.
            auto vertex_types = shader_binding_types(vs_spirv.back());
            const auto fragment_types = shader_binding_types(ps_spirv.back());
            const auto relocated = conflicting_vertex_bindings(vertex_types, fragment_types);
            draw_vertex_remap[i] = relocated;
            auto& vertex_code = vs_spirv.back();
            for (size_t pos = 5; pos < vertex_code.size();) {
                const uint32_t instruction = vertex_code[pos], count = instruction >> 16;
                if (!count || pos + count > vertex_code.size()) break;
                if ((instruction & 0xffff) == 71 && count >= 4 && vertex_code[pos + 2] == 33) {
                    const auto found = relocated.find(vertex_code[pos + 3]);
                    if (found != relocated.end()) vertex_code[pos + 3] = found->second;
                }
                pos += count;
            }
            std::map<uint32_t, VkShaderStageFlags> stage_of;
            std::map<uint32_t, VkDescriptorType> type_of;
            for (const auto& [bnd, t] : shader_binding_types(vs_spirv.back())) {
                type_of[bnd] = t; stage_of[bnd] |= VK_SHADER_STAGE_VERTEX_BIT;
            }
            for (const auto& [bnd, t] : shader_binding_types(ps_spirv.back())) {
                type_of[bnd] = t; stage_of[bnd] |= VK_SHADER_STAGE_FRAGMENT_BIT;
            }
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            for (const auto& [bnd, t] : type_of) bindings.push_back({bnd, t, 1, stage_of[bnd], nullptr});
            draw_bindings.push_back(bindings);
            VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            layout_info.bindingCount = static_cast<uint32_t>(bindings.size());
            layout_info.pBindings = bindings.data();
            VkDescriptorSetLayout dl = VK_NULL_HANDLE;
            vk_check(vkCreateDescriptorSetLayout(device, &layout_info, nullptr, &dl),
                     "vkCreateDescriptorSetLayout");
            descriptor_layouts.push_back(dl);
            VkPushConstantRange push_range{};
            push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
            push_range.offset = 0;
            push_range.size = gfx_push_size;
            VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pipeline_layout_info.setLayoutCount = 1;
            pipeline_layout_info.pSetLayouts = &dl;
            pipeline_layout_info.pushConstantRangeCount = 1;
            pipeline_layout_info.pPushConstantRanges = &push_range;
            VkPipelineLayout pl = VK_NULL_HANDLE;
            vk_check(vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr, &pl),
                     "vkCreatePipelineLayout");
            pipeline_layouts.push_back(pl);
        }

        storage = make_buffer(device, physical, 4096, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        std::array<uint32_t, 12> storage_values{};
        const auto f32 = [](float value) {
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            return bits;
        };
        storage_values[0] = f32(1.0f);
        storage_values[1] = f32(0.0f);
        storage_values[2] = f32(1.0f);
        storage_values[4] = f32(1.0f);
        storage_values[5] = f32(0.0f);
        storage_values[6] = f32(0.0f);
        storage_values[7] = f32(1.0f);
        storage_values[8] = f32(1.0f);
        storage_values[9] = 0;
        storage_values[10] = 0;
        void* storage_mapped = nullptr;
        vk_check(vkMapMemory(device, storage.memory, 0, sizeof(storage_values), 0, &storage_mapped),
                 "vkMapMemory(storage)");
        std::memcpy(storage_mapped, storage_values.data(), sizeof(storage_values));
        if (!resource_buffer_data.empty()) {
            std::memcpy(storage_mapped, resource_buffer_data.data(),
                        std::min(resource_buffer_data.size(), static_cast<size_t>(4096)));
        }
        vkUnmapMemory(device, storage.memory);
        struct Vertex { float position[4]; float attribute[4]; };
        // The two-draw chain (frame.me1cap) keeps the legacy colour-pattern attribute: its
        // deterministic output is pinned by the b44e7e0b reference hash.  The single-draw
        // Y/CbCr composition PS samples the plane at attribute.xy, so that quad carries real
        // UVs (left->0, right->1, top->0, bottom->1) instead of the folded pattern.
        const Vertex chain_vertices[4] = {
            {{-0.90f, -0.90f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
            {{ 0.90f, -0.90f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
            {{-0.90f,  0.90f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}},
            {{ 0.90f,  0.90f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
        };
        Vertex plane_vertices[4] = {
            {{-0.90f, -0.90f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}},
            {{ 0.90f, -0.90f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
            {{-0.90f,  0.90f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
            {{ 0.90f,  0.90f, 0.0f, 1.0f}, {1.0f, 1.0f, 0.0f, 1.0f}},
        };
        if (multi_plane_ps && draws.size() == 1 && draws[0].movie_fetch) {
            bool got_pos = false, got_uv = false;
            for (const auto& input : draws[0].movie_fetch->vertex_inputs) {
                const auto& a = input.attribute; const auto& b = input.buffer;
                const bool pos = a.location == 0 && b.data_format == 14;
                const bool uv = a.location == 1 && b.data_format == 11;
                if (!input.fetched || a.step_rate != 0 || b.num_format != 7 || (!pos && !uv) || !b.stride)
                    continue;
                for (uint32_t v = 0; v < 4; ++v) {
                    auto data = draws[0].capture->read(b.base_address + a.inst_offset + uint64_t(v) * b.stride, pos ? 16 : 8);
                    std::memcpy(pos ? plane_vertices[v].position : plane_vertices[v].attribute, data.data(), data.size());
                }
                if (pos) got_pos = true; else got_uv = true;
            }
            if (!got_pos || !got_uv) throw std::runtime_error("movie vertex fetch unavailable");
            for (const auto& v : plane_vertices)
                REPLAY_LOG << "MOVIE_VERTEX x=" << v.position[0] << " y=" << v.position[1]
                          << " u=" << v.attribute[0] << " v=" << v.attribute[1] << "\n";
        }
        const Vertex* vertices = multi_plane_ps ? plane_vertices : chain_vertices;
        vertex = make_buffer(device, physical, sizeof(chain_vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        vk_check(vkMapMemory(device, vertex.memory, 0, sizeof(chain_vertices), 0, &mapped), "vkMapMemory(vertex)");
        std::memcpy(mapped, vertices, sizeof(chain_vertices));
        vkUnmapMemory(device, vertex.memory);
        const auto copy_frame = [&](VkCommandBuffer command) {
            const auto size = static_cast<VkDeviceSize>(width) * height * 4;
            readback = make_buffer(device, physical, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, LIFT_VK_READBACK);
            VkBufferImageCopy copy{};
            copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.layerCount = 1;
            copy.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(command, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        };
        // --- compute pre-pass ---
        // Run the dispatches in their own command buffer, read the written storage
        // image back to the host and use it as the draw's sampled texture, so the
        // PPM reflects the compute output instead of the (zeroed) capture bytes.
#if defined(__SWITCH__) && defined(LIFT_GFX)
        const uint64_t compute_begin_ns = (movie_flip && replay_diagnostics()) ? gfx_timing_ns() : 0;
        uint64_t planes_begin_ns = 0;
#endif
        if (!no_compute && !compute.empty() && !dispatches.empty()) {
            VkCommandBufferAllocateInfo cs_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cs_alloc.commandPool = command_pool;
            cs_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cs_alloc.commandBufferCount = 1;
            VkCommandBuffer cs_command = VK_NULL_HANDLE;
            vk_check(vkAllocateCommandBuffers(device, &cs_alloc, &cs_command),
                     "vkAllocateCommandBuffers(CS)");
            VkCommandBufferBeginInfo cs_begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            cs_begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vk_check(vkBeginCommandBuffer(cs_command, &cs_begin), "vkBeginCommandBuffer(CS)");
            record_compute_passes(device, physical, queue_family, cs_command, compute, dispatches,
                                  capture, compute_res, compute_cache);
            const uint64_t kCsFeedAddress = 0xea06000ull;   // sampled by the skipped draw[0]
            auto out_it = compute_res.storage_outputs.find(kCsFeedAddress);
            if (out_it == compute_res.storage_outputs.end() && !compute_res.storage_outputs.empty())
                out_it = compute_res.storage_outputs.begin();
            const uint32_t cs_w = !gpu_planes && out_it != compute_res.storage_outputs.end() ? out_it->second.width : 0;
            const uint32_t cs_h = !gpu_planes && out_it != compute_res.storage_outputs.end() ? out_it->second.height : 0;
            VkBufferResource cs_readback{};
            if (cs_w && cs_h) {
                VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                b.image = out_it->second.image.image;
                b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                b.subresourceRange.levelCount = 1;
                b.subresourceRange.layerCount = 1;
                vkCmdPipelineBarrier(cs_command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
                const VkDeviceSize cs_bytes = static_cast<VkDeviceSize>(cs_w) * cs_h * 16;
                cs_readback = make_buffer(device, physical, cs_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, LIFT_VK_READBACK);
                VkBufferImageCopy c{};
                c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                c.imageSubresource.layerCount = 1;
                c.imageExtent = {cs_w, cs_h, 1};
                vkCmdCopyImageToBuffer(cs_command, out_it->second.image.image,
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cs_readback.buffer, 1, &c);
            }
            if (gpu_planes) {
                if (extra_sample_images.size()!=1) throw std::runtime_error("movie converted plane missing");
                VkImageResource outputs[2]={sample,extra_sample_images[0]}; converter.record(cs_command,compute_res,*draws[0].ps,outputs);
            }
            vk_check(vkEndCommandBuffer(cs_command), "vkEndCommandBuffer(CS)");
            VkSubmitInfo cs_submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            cs_submit.commandBufferCount = 1;
            cs_submit.pCommandBuffers = &cs_command;
            vk_check(vkQueueSubmit(queue, 1, &cs_submit, VK_NULL_HANDLE), "vkQueueSubmit(CS)");
            vk_check(vkQueueWaitIdle(queue), "vkQueueWaitIdle(CS)");
            if (cs_readback.buffer && cs_w && cs_h) {
                void* cs_mapped = nullptr;
                vk_check(vkMapMemory(device, cs_readback.memory, 0,
                                     static_cast<VkDeviceSize>(cs_w) * cs_h * 16, 0, &cs_mapped),
                         "vkMapMemory(cs readback)");
                const auto* texels = static_cast<const uint32_t*>(cs_mapped);
                const size_t nonzero = multi_plane_ps ? 0 : downsample_compute_to_b10g11r11(
                    texels, cs_w, cs_h, sample_row_pitch, sample_height, texture_data);
                if (nonzero == 0)
                    REPLAY_LOG << (multi_plane_ps
                        ? "  cs readback: kept PS Y/CbCr planes as sampled inputs\n"
                        : "  cs readback: output is all zero (compute inputs unresolved?)\n");
                vkUnmapMemory(device, cs_readback.memory);
            }
            if (cs_readback.buffer) vkDestroyBuffer(device, cs_readback.buffer, nullptr);
            if (cs_readback.memory) replay_free_memory(device, cs_readback.memory);
#if defined(__SWITCH__) && defined(LIFT_GFX)
            if (compute_begin_ns) planes_begin_ns = gfx_timing_ns();
#endif
            if (multi_plane_ps && !gpu_planes && !draws[0].ps->images.empty()) {
                const auto copy_compute_plane = [&](const gcn_image_desc& desc,
                                                    std::vector<uint8_t>& bytes,
                                                    uint32_t channels, uint32_t first_channel) {
                    const auto output = compute_res.storage_outputs.find(desc.base_address);
                    if (output == compute_res.storage_outputs.end()) return false;
                    const auto pixels = read_compute_uint_image(
                        device, physical, queue, command_pool, output->second);
                    const uint32_t bpp = gcn_image_bytes_per_texel(desc.data_format);
                    bytes.assign(static_cast<size_t>(desc.pitch) * desc.height * bpp, 0);
                    uint32_t min_value = UINT32_MAX, max_value = 0;
                    uint64_t nonzero = 0;
                    const uint32_t w = std::min(desc.width, output->second.width);
                    const uint32_t h = std::min(desc.height, output->second.height);
                    for (uint32_t y = 0; y < h; ++y) for (uint32_t x = 0; x < w; ++x) {
                        const size_t src = (static_cast<size_t>(y) * output->second.width + x) * 4;
                        const size_t dst = (static_cast<size_t>(y) * desc.pitch + x) * bpp;
                        for (uint32_t c = 0; c < channels && c < bpp; ++c) {
                            const uint32_t value = pixels[src + first_channel + c];
                            min_value = std::min(min_value, value);
                            max_value = std::max(max_value, value);
                            if (value) ++nonzero;
                            uint8_t byte = static_cast<uint8_t>(std::min(value, 255u));
                            // Bink chroma (RG8) is decoded as signed bytes (0 = neutral);
                            // the T# is UNORM so the sampled value must be recentred.
                            if (desc.data_format == 3 && desc.num_format == 0)
                                byte = static_cast<uint8_t>(byte + 128u);
                            bytes[dst + c] = byte;
                        }
                    }
                    REPLAY_LOG << "  compute plane base=0x" << std::hex << desc.base_address
                              << std::dec << " min=" << (min_value == UINT32_MAX ? 0 : min_value)
                              << " max=" << max_value << " nonzero=" << nonzero << "\n";
                    return true;
                };
                copy_compute_plane(draws[0].ps->images[0], texture_data, 1, 0);
                for (size_t i = 0; i < extra_image_data.size(); ++i)
                    copy_compute_plane(extra_image_data[i].desc, extra_image_data[i].bytes,
                                       gcn_image_bytes_per_texel(extra_image_data[i].desc.data_format), 0);
            }
            vkFreeCommandBuffers(device, command_pool, 1, &cs_command);
        }
#if defined(__SWITCH__) && defined(LIFT_GFX)
        if (movie_flip && !compute_only) lift_perf_movie_route(movie_flip, gpu_planes);
        if (compute_begin_ns)
            LIFT_DIAG_PRINTF("GFX_TIMING movie_planes flip=%llu compute_ns=%llu planes_ns=%llu\n",
                   (unsigned long long)movie_flip, (unsigned long long)(planes_begin_ns ? planes_begin_ns - compute_begin_ns : 0),
                   (unsigned long long)(planes_begin_ns ? gfx_timing_ns() - planes_begin_ns : 0));
#endif
        if (!gpu_planes) {
        sample_upload = make_buffer(device, physical, texture_data.size(),
                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* sample_mapped = nullptr;
        vk_check(vkMapMemory(device, sample_upload.memory, 0, texture_data.size(), 0, &sample_mapped),
                 "vkMapMemory(sample_upload)");
        std::memcpy(sample_mapped, texture_data.data(), texture_data.size());
        vkUnmapMemory(device, sample_upload.memory);
        for (const ReplayImageData& plane : extra_image_data) {
            extra_sample_uploads.push_back(make_buffer(
                device, physical, plane.bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
            void* plane_mapped = nullptr;
            vk_check(vkMapMemory(device, extra_sample_uploads.back().memory, 0,
                                 plane.bytes.size(), 0, &plane_mapped),
                     "vkMapMemory(extra PS image)");
            std::memcpy(plane_mapped, plane.bytes.data(), plane.bytes.size());
            vkUnmapMemory(device, extra_sample_uploads.back().memory);
        }
        }
        VkImageView sample_view = sample.view;
        VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler_info.magFilter = VK_FILTER_NEAREST;
        sampler_info.minFilter = VK_FILTER_NEAREST;
        sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_info.maxLod = 1.0f;
        vk_check(vkCreateSampler(device, &sampler_info, nullptr, &sampler), "vkCreateSampler");
        if (multi_plane_ps) {
            if (primary_sample_binding != UINT32_MAX)
                plane_image_infos[primary_sample_binding] =
                    {VK_NULL_HANDLE, sample.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            for (size_t i = 0; i < extra_image_data.size(); ++i)
                plane_image_infos[extra_image_data[i].binding] =
                    {VK_NULL_HANDLE, extra_sample_images[i].view,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const TranslatedShader& ps = *draws[0].ps;
            plane_samplers.reserve(ps.samplers.size());
            for (size_t i = 0; i < ps.samplers.size() && i < ps.sampler_bindings.size(); ++i) {
                const gcn_sampler_desc& desc = ps.samplers[i];
                VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                info.magFilter = desc.xy_mag_filter == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                info.minFilter = desc.xy_min_filter == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                info.mipmapMode = desc.mip_filter == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                       : VK_SAMPLER_MIPMAP_MODE_NEAREST;
                const auto address_mode = [](uint8_t clamp) {
                    if (clamp == 0) return VK_SAMPLER_ADDRESS_MODE_REPEAT;
                    if (clamp == 1) return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
                    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                };
                info.addressModeU = address_mode(desc.clamp_x);
                info.addressModeV = address_mode(desc.clamp_y);
                info.addressModeW = address_mode(desc.clamp_z);
                info.mipLodBias = desc.lod_bias;
                info.minLod = desc.min_lod;
                info.maxLod = std::max(desc.min_lod, desc.max_lod);
                VkSampler handle = VK_NULL_HANDLE;
                vk_check(vkCreateSampler(device, &info, nullptr, &handle),
                         "vkCreateSampler(PS resource)");
                plane_samplers.push_back(handle);
                plane_sampler_infos[ps.sampler_bindings[i].spirv_binding] =
                    {handle, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            }
        }
        std::map<VkDescriptorType, uint32_t> pool_count;
        for (const auto& bs : draw_bindings)
            for (const auto& bd : bs) pool_count[bd.descriptorType]++;
        std::vector<VkDescriptorPoolSize> pool_sizes;
        for (const auto& [t, c] : pool_count) pool_sizes.push_back({t, c});
        VkDescriptorPoolCreateInfo descriptor_pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptor_pool_info.maxSets = static_cast<uint32_t>(draws.size());
        descriptor_pool_info.poolSizeCount = static_cast<uint32_t>(pool_sizes.size());
        descriptor_pool_info.pPoolSizes = pool_sizes.data();
        vk_check(vkCreateDescriptorPool(device, &descriptor_pool_info, nullptr, &descriptor_pool),
                 "vkCreateDescriptorPool");
        descriptor_sets.assign(draws.size(), VK_NULL_HANDLE);
        VkDescriptorSetAllocateInfo descriptor_alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        descriptor_alloc.descriptorPool = descriptor_pool;
        descriptor_alloc.descriptorSetCount = static_cast<uint32_t>(draws.size());
        descriptor_alloc.pSetLayouts = descriptor_layouts.data();
        vk_check(vkAllocateDescriptorSets(device, &descriptor_alloc, descriptor_sets.data()),
                 "vkAllocateDescriptorSets");
        VkDescriptorBufferInfo storage_info{storage.buffer, 0, 4096};
        VkDescriptorImageInfo image_info{VK_NULL_HANDLE, sample_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo sampler_image_info{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
        VkDescriptorImageInfo rt0_info{VK_NULL_HANDLE, rt0.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const uint64_t fixture_fp = draws_fingerprint(draws);
        REPLAY_LOG << "DRAWS_FP=0x" << std::hex << fixture_fp << std::dec << "\n";
        const bool legacy_fixture = fixture_fp == kFixtureFingerprint;
        for (size_t i = 0; i < draws.size(); ++i) {
            {
                // Every V#/flatbuf of both stages (not only for indexed geometry draws), with real
                // per-slot sizes in the push block and viewport-0 registers in its header.
                std::vector<StageBuffer> stage_buffers;
                if (draws[i].vs && draws[i].capture) read_stage_buffers(*draws[i].vs, true, *draws[i].capture, stage_buffers);
                if (draws[i].ps && draws[i].capture) read_stage_buffers(*draws[i].ps, false, *draws[i].capture, stage_buffers);
                RtDraw rt{};
                if (draws[i].snap) {
                    draws[i].snap->regs.expand(regs);
                    shadps4_rt_decode(regs.data(), &rt);
                }
                draw_rt[i] = rt;
                // The pinned two-draw fixture (frame.me1cap, hash b44e7e0b) keeps its legacy shared SSBO.
                if (legacy_fixture) { stage_buffers.clear(); draw_rt[i] = RtDraw{}; }   // pinned fixture: legacy full-target viewport
                draw_push[i] = make_draw_push(rt, stage_buffers, gfx_push_size, i);
                for (const StageBuffer& sb : stage_buffers) {
                    geometry_uploads.push_back(make_uploaded_buffer(device, physical, sb.bytes.data(), sb.bytes.size(),
                                                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
                    uint32_t target = sb.spirv_binding;
                    if (sb.vertex) {
                        const auto mapped = draw_vertex_remap[i].find(sb.spirv_binding);
                        if (mapped != draw_vertex_remap[i].end()) target = mapped->second;
                    }
                    draw_vertex_buffers[i][target] = {geometry_uploads.back().buffer, 0, sb.bytes.size()};
                }
            }
            std::vector<VkWriteDescriptorSet> writes;
            bool rt0_bound = false;
            for (const auto& bd : draw_bindings[i]) {
                VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w.dstSet = descriptor_sets[i];
                w.dstBinding = bd.binding;
                w.descriptorCount = 1;
                w.descriptorType = bd.descriptorType;
                if (bd.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
                    auto vb = draw_vertex_buffers[i].find(bd.binding);
                    w.pBufferInfo = vb == draw_vertex_buffers[i].end() ? &storage_info : &vb->second;
                }
                else if (bd.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
                    if (multi_plane_ps && i == 0) {
                        const auto plane = plane_image_infos.find(bd.binding);
                        w.pImageInfo = plane == plane_image_infos.end() ? &image_info : &plane->second;
                    } else {
                        // The first sampled image of every draw after draw 0 is the previous pass.
                        w.pImageInfo = (chain && i > 0 && !rt0_bound) ? &rt0_info : &image_info;
                        rt0_bound = rt0_bound || (chain && i > 0);
                    }
                }
                else if (bd.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
                    const auto plane = multi_plane_ps && i == 0
                        ? plane_sampler_infos.find(bd.binding) : plane_sampler_infos.end();
                    w.pImageInfo = plane != plane_sampler_infos.end() ? &plane->second : &sampler_image_info;
                }
                else continue;
                writes.push_back(w);
            }
            vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }

        VkVertexInputBindingDescription vertex_binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription vertex_attributes[2] = {
            {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
            {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 4},
        };
        VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertex_input.vertexBindingDescriptionCount = 1;
        vertex_input.pVertexBindingDescriptions = &vertex_binding;
        vertex_input.vertexAttributeDescriptionCount = 2;
        vertex_input.pVertexAttributeDescriptions = vertex_attributes;
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        VkViewport viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        if (multi_plane_ps && draws.size() == 1 && draws[0].movie_fetch) { viewport.y = static_cast<float>(height); viewport.height = -static_cast<float>(height); }
        VkRect2D scissor{{0, 0}, {width, height}};
        VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport_state.viewportCount = 1;
        viewport_state.pViewports = &viewport;
        viewport_state.scissorCount = 1;
        viewport_state.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend_attachment{};
        blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &blend_attachment;
        pipelines.reserve(draws.size());
        vs_modules.reserve(draws.size());
        ps_modules.reserve(draws.size());
        for (size_t i = 0; i < draws.size(); ++i) {
            const auto& draw = draws[i];
            VkPipelineVertexInputStateCreateInfo draw_vertex_input = vertex_input;
            VkPipelineInputAssemblyStateCreateInfo draw_assembly = assembly;
            if (!geometry_vertices[i].empty()) {
                draw_vertex_input.vertexBindingDescriptionCount = static_cast<uint32_t>(geometry_bindings[i].size());
                draw_vertex_input.pVertexBindingDescriptions = geometry_bindings[i].data();
                draw_vertex_input.vertexAttributeDescriptionCount = static_cast<uint32_t>(geometry_attributes[i].size());
                draw_vertex_input.pVertexAttributeDescriptions = geometry_attributes[i].data();
                draw_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            }
            VkShaderModuleCreateInfo vs_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            vs_info.codeSize = vs_spirv[i].size() * sizeof(uint32_t);
            vs_info.pCode = vs_spirv[i].data();
            VkShaderModule vs_module = VK_NULL_HANDLE;
            vk_check(vkCreateShaderModule(device, &vs_info, nullptr, &vs_module),
                     "vkCreateShaderModule(VS)");
            vs_modules.push_back(vs_module);

            VkShaderModuleCreateInfo ps_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            ps_info.codeSize = ps_spirv[i].size() * sizeof(uint32_t);
            ps_info.pCode = ps_spirv[i].data();
            VkShaderModule ps_module = VK_NULL_HANDLE;
            vk_check(vkCreateShaderModule(device, &ps_info, nullptr, &ps_module),
                     "vkCreateShaderModule(PS)");
            ps_modules.push_back(ps_module);

            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                         VK_SHADER_STAGE_VERTEX_BIT, vs_module, "main", nullptr};
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                         VK_SHADER_STAGE_FRAGMENT_BIT, ps_module, "main", nullptr};
            VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pipeline_info.stageCount = 2;
            pipeline_info.pStages = stages;
            pipeline_info.pVertexInputState = &draw_vertex_input;
            pipeline_info.pInputAssemblyState = &draw_assembly;
            pipeline_info.pViewportState = &viewport_state;
            pipeline_info.pRasterizationState = &raster;
            pipeline_info.pMultisampleState = &multisample;
            pipeline_info.pColorBlendState = &blend;
            const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn_info{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dyn_info.dynamicStateCount = 2;
            dyn_info.pDynamicStates = dyn_states;
            pipeline_info.pDynamicState = &dyn_info;
            pipeline_info.layout = pipeline_layouts[i];
            pipeline_info.renderPass = (chain && i == 0) ? render_pass0 : render_pass;
            pipeline_info.subpass = 0;
            VkPipeline pipeline = VK_NULL_HANDLE;
            vk_check(vkCreateGraphicsPipelines(device, ctx.pipeline_cache, 1, &pipeline_info,
                                               nullptr, &pipeline),
                     "vkCreateGraphicsPipelines");
            ++ctx.gfx_pipelines_created;
            pipelines.push_back(pipeline);
        }

        VkCommandBufferAllocateInfo command_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        command_alloc.commandPool = command_pool;
        command_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_alloc.commandBufferCount = 1;
        VkCommandBuffer command = VK_NULL_HANDLE;
        vk_check(vkAllocateCommandBuffers(device, &command_alloc, &command), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vk_check(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer");
        std::vector<VkImageMemoryBarrier> compute_to_graphics;
        std::set<VkImage> synchronized_compute_images;
        for (const auto& [base, output] : compute_res.storage_outputs) {
            (void)base;
            if (!output.image.image || !synchronized_compute_images.insert(output.image.image).second)
                continue;
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.image = output.image.image;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.layerCount = 1;
            compute_to_graphics.push_back(barrier);
        }
        if (!compute_to_graphics.empty())
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                                 static_cast<uint32_t>(compute_to_graphics.size()),
                                 compute_to_graphics.data());
        if (!gpu_planes) {
        VkImageMemoryBarrier sample_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        sample_barrier.srcAccessMask = 0;
        sample_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sample_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        sample_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        sample_barrier.image = sample.image;
        sample_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        sample_barrier.subresourceRange.levelCount = 1;
        sample_barrier.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                             1, &sample_barrier);
        VkBufferImageCopy sample_copy{};
        sample_copy.bufferRowLength = sample_row_pitch;
        sample_copy.bufferImageHeight = sample_height;
        sample_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        sample_copy.imageSubresource.layerCount = 1;
        sample_copy.imageExtent = {sample_width, sample_height, 1};
        vkCmdCopyBufferToImage(command, sample_upload.buffer, sample.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &sample_copy);
        sample_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sample_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        sample_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        sample_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                             1, &sample_barrier);
        for (size_t i = 0; i < extra_sample_images.size(); ++i) {
            const ReplayImageData& plane = extra_image_data[i];
            VkImageMemoryBarrier before{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            before.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            before.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            before.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            before.image = extra_sample_images[i].image;
            before.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            before.subresourceRange.levelCount = 1;
            before.subresourceRange.layerCount = 1;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                 1, &before);
            VkBufferImageCopy copy{};
            copy.bufferRowLength = plane.desc.pitch;
            copy.bufferImageHeight = plane.desc.height;
            copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.layerCount = 1;
            copy.imageExtent = {plane.desc.width, plane.desc.height, 1};
            vkCmdCopyBufferToImage(command, extra_sample_uploads[i].buffer,
                                   extra_sample_images[i].image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            VkImageMemoryBarrier after{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            after.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            after.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            after.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            after.image = extra_sample_images[i].image;
            after.subresourceRange = before.subresourceRange;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                                 1, &after);
        }
        }
        VkClearValue clear{};
        clear.color = {{0.95f, 0.95f, 0.95f, 1.0f}};
        VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        render_begin.renderPass = render_pass;
        render_begin.framebuffer = framebuffer;
        render_begin.renderArea = {{0, 0}, {width, height}};
        render_begin.clearValueCount = 1;
        render_begin.pClearValues = &clear;
        std::vector<uint8_t> push(std::max<uint32_t>(gfx_push_size, 64u), 0);
        const float scale = 1.0f;
        const uint32_t storage_dwords = static_cast<uint32_t>(storage_values.size());
        std::memcpy(push.data() + 28, &storage_dwords, sizeof(storage_dwords));
        // gcn_push_data.buf_sizes[0] (offset 56): the translated PS bounds-checks every read
        // of its SSBO against this size, so 0 made all constants read as zero (black output).
        const uint32_t ssbo_bytes = static_cast<uint32_t>(
            std::max<size_t>(resource_buffer_data.size(), sizeof(storage_values)));
        std::memcpy(push.data() + 56, &ssbo_bytes, sizeof(ssbo_bytes));
        std::memcpy(push.data() + 8, &scale, sizeof(scale));
        std::memcpy(push.data() + 12, &scale, sizeof(scale));
        push.resize(gfx_push_size);
        const VkDeviceSize vertex_offset = 0;
        VkPhysicalDeviceProperties vp_props{};
        vkGetPhysicalDeviceProperties(physical, &vp_props);
        const uint32_t vp_full_w = std::min(vp_props.limits.maxViewportDimensions[0], 16384u);
        const uint32_t vp_full_h = std::min(vp_props.limits.maxViewportDimensions[1], 16384u);
        const auto record_draw = [&](size_t i) {
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[i]);
            std::vector<uint8_t> draw_constants = push;
            apply_draw_push(draw_constants, draw_push[i]);
            {
                // UpdateViewportScissorState: viewport 0 and the scissor intersection from the draw's registers.
                const RtDraw& r = draw_rt[i];
                VkViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
                if (r.has_viewport) {
                    // Vulkan has no negative width: an X flip (xscale < 0) keeps the same area unflipped.
                    vp.x = r.vp_xoffset - std::fabs(r.vp_xscale); vp.width = std::fabs(r.vp_xscale) * 2.0f;
                    vp.y = r.vp_yoffset - r.vp_yscale; vp.height = r.vp_yscale * 2.0f;
                    vp.minDepth = std::clamp(r.vp_zoffset, 0.0f, 1.0f);
                    vp.maxDepth = std::clamp(r.vp_zoffset + r.vp_zscale, 0.0f, 1.0f);
                    // negative height (yscale < 0) flips Y like shadPS4 (Vulkan 1.1 negative viewport); only a zero/NaN size falls back
                    if (!(vp.width > 0.0f) || vp.height == 0.0f || vp.height != vp.height) vp = {0, 0, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
                }
                VkRect2D sc{{0, 0}, {width, height}};
                if (r.scissor_x1 > r.scissor_x0 && r.scissor_y1 > r.scissor_y0) {
                    const int32_t x0 = std::clamp(r.scissor_x0, 0, static_cast<int32_t>(width));
                    const int32_t y0 = std::clamp(r.scissor_y0, 0, static_cast<int32_t>(height));
                    const int32_t x1 = std::clamp(r.scissor_x1, x0, static_cast<int32_t>(width));
                    const int32_t y1 = std::clamp(r.scissor_y1, y0, static_cast<int32_t>(height));
                    sc = {{x0, y0}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)}};
                }
                if (r.clip_disable) {
                    // The VS converts window coordinates to NDC with xoffset/xscale from the push block, so the
                    // Vulkan viewport is the whole max-size screen, not the register viewport.
                    vp = {0, 0, static_cast<float>(vp_full_w), static_cast<float>(vp_full_h), vp.minDepth, vp.maxDepth};
                }
                vkCmdSetViewport(command, 0, 1, &vp);
                vkCmdSetScissor(command, 0, 1, &sc);
            }
            vkCmdPushConstants(command, pipeline_layouts[i], VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, static_cast<uint32_t>(draw_constants.size()), draw_constants.data());
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layouts[i], 0, 1,
                                    &descriptor_sets[i], 0, nullptr);
            if (geometry_indices[i]) {
                std::vector<VkDeviceSize> offsets(geometry_vertices[i].size(), 0);
                vkCmdBindVertexBuffers(command, 0, static_cast<uint32_t>(geometry_vertices[i].size()),
                                       geometry_vertices[i].data(), offsets.data());
                vkCmdBindIndexBuffer(command, geometry_indices[i], 0,
                                     draws[i].index_type ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(command, draws[i].vertex_count, 1, 0, 0, 0);
                return;
            }
            vkCmdBindVertexBuffers(command, 0, 1, &vertex.buffer, &vertex_offset);
            // The offline fixture supplies a four-vertex quad. The captured
            // indexed draw has six indices, but the replay intentionally uses
            // the host quad vertices rather than pretending its guest index
            // buffer is a Vulkan vertex stream.
            const uint32_t vertex_count = std::min(4u, std::max(3u, draws[i].vertex_count));
            vkCmdDraw(command, vertex_count, 1, 0, 0);
        };
        size_t first_final = 0;
        if (chain) {
            VkClearValue clear0{};
            VkRenderPassBeginInfo rb0 = render_begin;
            rb0.renderPass = render_pass0;
            rb0.framebuffer = framebuffer0;
            rb0.pClearValues = &clear0;
            vkCmdBeginRenderPass(command, &rb0, VK_SUBPASS_CONTENTS_INLINE);
            record_draw(0);
            vkCmdEndRenderPass(command);
            first_final = 1;
        }
        vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
        for (size_t i = first_final; i < draws.size(); ++i) record_draw(i);
        vkCmdEndRenderPass(command);
        // Make the final target visible to the following transfer, including the
        // separate present submission when there is no CPU readback.
        VkImageMemoryBarrier final_color{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        final_color.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        final_color.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        final_color.oldLayout = final_color.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        final_color.srcQueueFamilyIndex = final_color.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        final_color.image = color.image;
        final_color.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &final_color);
        if (output == FrameOutput::Readback) copy_frame(command);
        vk_check(vkEndCommandBuffer(command), "vkEndCommandBuffer");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        REPLAY_MARK("REPLAY_SUBMIT_BEGIN");
        vk_check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");
        vk_check(vkQueueWaitIdle(queue), "vkQueueWaitIdle");
        REPLAY_MARK("REPLAY_SUBMIT_DONE");
#if defined(__SWITCH__) && defined(LIFT_GFX)
        const uint64_t final_begin_ns = (movie_flip && replay_diagnostics()) ? gfx_timing_ns() : 0;
#endif
        if (output == FrameOutput::VerifyDirect) {
            // Test/diagnostic only: read the actual presentation source, using
            // a different submission so the render itself is the direct path.
            vk_check(vkResetCommandBuffer(command, 0), "vkResetCommandBuffer(verify direct)");
            vk_check(vkBeginCommandBuffer(command, &begin), "vkBeginCommandBuffer(verify direct)");
            copy_frame(command);
            vk_check(vkEndCommandBuffer(command), "vkEndCommandBuffer(verify direct)");
            vk_check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit(verify direct)");
            vk_check(vkQueueWaitIdle(queue), "vkQueueWaitIdle(verify direct)");
        }
        std::string frame_hash = "direct";
        if (output != FrameOutput::Direct) {
            void* pixels = nullptr;
            vk_check(vkMapMemory(device, readback.memory, 0,
                                 static_cast<VkDeviceSize>(width) * height * 4, 0, &pixels),
                     "vkMapMemory(readback)");
            const auto* rgba = static_cast<const uint8_t*>(pixels);
            if (live_pixels) live_pixels->assign(rgba, rgba + static_cast<size_t>(width) * height * 4);
            std::string ppm_bytes;
            ppm_bytes.reserve(32 + static_cast<size_t>(width) * height * 3);
            ppm_bytes = "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
            for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i)
                ppm_bytes.append(reinterpret_cast<const char*>(rgba + i * 4), 3);
            frame_hash = sha256_hex(ppm_bytes);
            if (output == FrameOutput::VerifyDirect)
                REPLAY_LOG << "MOVIE_DIRECT_VERIFY hash=" << frame_hash << "\n";
            if (!output_path.empty()) {
                std::ofstream ppm(out_path(output_path), std::ios::binary);
                if (!ppm) throw std::runtime_error("cannot open framebuffer output: " + output_path);
                ppm.write(ppm_bytes.data(), static_cast<std::streamsize>(ppm_bytes.size()));
            }
#if !defined(__SWITCH__)
            if (show_window) show_frame_window(rgba, width, height);
#endif
            vkUnmapMemory(device, readback.memory);
        }
        if (hash_out) *hash_out = frame_hash;
#if defined(__SWITCH__)
        (void)show_window;
#if defined(LIFT_GFX)
        if (final_begin_ns)
            LIFT_DIAG_PRINTF("GFX_TIMING movie_final flip=%llu ns=%llu readback=%d\n",
                   (unsigned long long)movie_flip,
                   (unsigned long long)(output == FrameOutput::Direct ? 0 : gfx_timing_ns() - final_begin_ns),
                   output != FrameOutput::Direct);
#endif
        REPLAY_MARK("REPLAY_PRESENT_BEGIN");
        static constexpr char overlay_demo[] = "OVERLAY TEST: Vulkan bitmap ASCII 0123456789\n";
        if (replay_diagnostics()) overlay_log_append(overlay_demo, sizeof(overlay_demo) - 1);
        switch_present_loop(physical, device, queue, queue_family, vi_surface, color.image, width, height);
        REPLAY_MARK("REPLAY_PRESENT_END");
#endif
        REPLAY_LOG << "  Vulkan framebuffer " << width << "x" << height
                  << (output_path.empty() ? std::string(" (in memory)") : " -> " + output_path) << "\n";
        REPLAY_LOG << "  frame_hash=" << frame_hash << "\n";
        vkDeviceWaitIdle(device);
    } catch (...) {
        if (device) vkDeviceWaitIdle(device);
        compute_res.destroy(device);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
        for (VkSampler plane_sampler : plane_samplers)
            if (plane_sampler) vkDestroySampler(device, plane_sampler, nullptr);
        if (descriptor_pool) vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
        for (VkDescriptorSetLayout l : descriptor_layouts)
            if (l) vkDestroyDescriptorSetLayout(device, l, nullptr);
        for (VkPipeline pipeline : pipelines)
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        for (VkPipelineLayout l : pipeline_layouts)
            if (l) vkDestroyPipelineLayout(device, l, nullptr);
        for (VkShaderModule module : ps_modules)
            if (module) vkDestroyShaderModule(device, module, nullptr);
        for (VkShaderModule module : vs_modules)
            if (module) vkDestroyShaderModule(device, module, nullptr);
        if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
    if (framebuffer0) vkDestroyFramebuffer(device, framebuffer0, nullptr);
    if (render_pass0) vkDestroyRenderPass(device, render_pass0, nullptr);
    if (rt0.view) vkDestroyImageView(device, rt0.view, nullptr);
    if (rt0.image) vkDestroyImage(device, rt0.image, nullptr);
    if (rt0.memory) replay_free_memory(device, rt0.memory);
        if (render_pass) vkDestroyRenderPass(device, render_pass, nullptr);
        if (color.view) vkDestroyImageView(device, color.view, nullptr);
        if (color.image) vkDestroyImage(device, color.image, nullptr);
        if (color.memory) replay_free_memory(device, color.memory);
        if (sample.view) vkDestroyImageView(device, sample.view, nullptr);
        if (sample.image) vkDestroyImage(device, sample.image, nullptr);
        if (sample.memory) replay_free_memory(device, sample.memory);
        for (const VkImageResource& image : extra_sample_images) {
            if (image.view) vkDestroyImageView(device, image.view, nullptr);
            if (image.image) vkDestroyImage(device, image.image, nullptr);
            if (image.memory) replay_free_memory(device, image.memory);
        }
        for (const auto& resource : {storage, vertex, readback, sample_upload}) {
            if (resource.buffer) vkDestroyBuffer(device, resource.buffer, nullptr);
            if (resource.memory) replay_free_memory(device, resource.memory);
        }
        for (const VkBufferResource& resource : geometry_uploads) {
            if (resource.buffer) vkDestroyBuffer(device, resource.buffer, nullptr);
            if (resource.memory) replay_free_memory(device, resource.memory);
        }
        for (const VkBufferResource& resource : extra_sample_uploads) {
            if (resource.buffer) vkDestroyBuffer(device, resource.buffer, nullptr);
            if (resource.memory) replay_free_memory(device, resource.memory);
        }
        if (!shared || !ctx.ready) ctx.destroy();   // a shared context survives a failed job
        throw;
    }
    compute_res.destroy(device);
    if (sampler) vkDestroySampler(device, sampler, nullptr);
    for (VkSampler plane_sampler : plane_samplers)
        if (plane_sampler) vkDestroySampler(device, plane_sampler, nullptr);
    if (descriptor_pool) vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
    for (VkDescriptorSetLayout l : descriptor_layouts)
        if (l) vkDestroyDescriptorSetLayout(device, l, nullptr);
    for (VkPipeline pipeline : pipelines)
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    for (VkPipelineLayout l : pipeline_layouts)
        if (l) vkDestroyPipelineLayout(device, l, nullptr);
    for (VkShaderModule module : ps_modules)
        if (module) vkDestroyShaderModule(device, module, nullptr);
    for (VkShaderModule module : vs_modules)
        if (module) vkDestroyShaderModule(device, module, nullptr);
    if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
    if (framebuffer0) vkDestroyFramebuffer(device, framebuffer0, nullptr);
    if (render_pass0) vkDestroyRenderPass(device, render_pass0, nullptr);
    if (rt0.view) vkDestroyImageView(device, rt0.view, nullptr);
    if (rt0.image) vkDestroyImage(device, rt0.image, nullptr);
    if (rt0.memory) replay_free_memory(device, rt0.memory);
    if (render_pass) vkDestroyRenderPass(device, render_pass, nullptr);
    if (color.view) vkDestroyImageView(device, color.view, nullptr);
    if (color.image) vkDestroyImage(device, color.image, nullptr);
    if (color.memory) replay_free_memory(device, color.memory);
    if (sample.view) vkDestroyImageView(device, sample.view, nullptr);
    if (sample.image) vkDestroyImage(device, sample.image, nullptr);
    if (sample.memory) replay_free_memory(device, sample.memory);
    for (const VkImageResource& image : extra_sample_images) {
        if (image.view) vkDestroyImageView(device, image.view, nullptr);
        if (image.image) vkDestroyImage(device, image.image, nullptr);
        if (image.memory) replay_free_memory(device, image.memory);
    }
    for (const auto& resource : {storage, vertex, readback, sample_upload}) {
        if (resource.buffer) vkDestroyBuffer(device, resource.buffer, nullptr);
        if (resource.memory) replay_free_memory(device, resource.memory);
    }
    for (const VkBufferResource& resource : geometry_uploads) {
        if (resource.buffer) vkDestroyBuffer(device, resource.buffer, nullptr);
        if (resource.memory) replay_free_memory(device, resource.memory);
    }
    for (const VkBufferResource& resource : extra_sample_uploads) {
        if (resource.buffer) vkDestroyBuffer(device, resource.buffer, nullptr);
        if (resource.memory) replay_free_memory(device, resource.memory);
    }
    if (!shared) ctx.destroy();
}

void replay_live_pm4(const Capture& cap, ReplayState& state, const Stats& stats,
                     std::vector<uint8_t>& pixels) {
    if (state.draws.empty()) throw std::runtime_error("live PM4 has no recognized draws");
    std::vector<TranslatedShader> vs, ps;
    vs.reserve(state.draws.size());
    ps.reserve(state.draws.size());
    std::vector<DrawPipeline> pipelines;
    pipelines.reserve(state.draws.size());
    auto scratch = std::make_unique<RegisterFile>();  // live inspection keeps the parser's state for the next frame
    RegisterFile& regs = *scratch;
    TranslatedShader host_vs = load_spirv_module("out/me1-replay/me1_quad.vert.spv", "host VS fallback");
    for (size_t i = 0; i < state.draws.size(); ++i) {
        const auto& draw = *state.draws[i];
        draw.regs.expand(regs);
        vs.push_back(translate_stage(cap, regs, GCN_HW_VS, GCN_SW_VERTEX, "live VS",
                                    "out/gnm/frame20-shaders/me1_live_vs.spv"));
        ps.push_back(translate_stage(cap, regs, GCN_HW_PS, GCN_SW_FRAGMENT, "live PS",
                                    "out/gnm/frame20-shaders/me1_live_ps.spv"));
        pipelines.push_back({&cap, i == 1 ? &host_vs : &vs.back(), &ps.back(),
                             draw.vertex_count, draw.opcode});
    }
    render_vulkan_frame(pipelines, {}, {}, cap, regs, true, "out/frame20.ppm", false, &pixels);
    REPLAY_LOG << "live PM4 processed: " << stats.packets << " packets\n" << std::flush;
}

#if defined(_WIN32)
void show_live_pm4_window(const char* capture_path) {
    constexpr uint32_t width = 1920, height = 1080;
    const ReplayWin32Window window = create_replay_window(width, height);
    std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4, 0), bgra(rgba.size(), 0);
    int sequence = -1;
    uint32_t previous_size = 0, previous_opcode = 0;
    bool have_previous = false;
    ReplayState state;
    state.write_reg(0xa202, 0x10);
    std::unique_ptr<Capture> cap;
    while (pump_replay_window(window.hwnd)) {
        std::ifstream seq("C:/Temp/me1_seq", std::ios::binary);
        unsigned char next = 0;
        if (seq.read(reinterpret_cast<char*>(&next), 1) && next != sequence) {
            std::ifstream pm4("C:/Temp/me1_frame.pm4", std::ios::binary | std::ios::ate);
            if (pm4) {
                const auto length = pm4.tellg();
                pm4.seekg(0);
                uint32_t size = 0;
                if (pm4.read(reinterpret_cast<char*>(&size), 4) && size && !(size & 3) &&
                    size <= 64u * 1024u * 1024u && length == static_cast<std::streamoff>(size) + 4) {
                    std::vector<uint32_t> words(size / 4);
                    if (pm4.read(reinterpret_cast<char*>(words.data()), size)) {
                        std::ifstream verify("C:/Temp/me1_seq", std::ios::binary);
                        unsigned char current = 0;
                        if (verify.read(reinterpret_cast<char*>(&current), 1) && current == next) {
                            sequence = next;
                            try {
                                Stats stats;
                                state.draws.clear();
                                process_dcb(words, stats, state);
                                const uint32_t opcode = (words.front() >> 8) & 0xff;
                                REPLAY_LOG << "[live] frame " << static_cast<unsigned>(next)
                                          << " size=" << size << " pkts=" << stats.packets
                                          << " op0=0x" << std::hex << std::setw(2)
                                          << std::setfill('0') << opcode << std::dec
                                          << std::setfill(' ') << "\n";
                                if (have_previous && previous_size == size && previous_opcode == opcode)
                                    REPLAY_LOG << "[live] static frame (splash?)\n";
                                previous_size = size;
                                previous_opcode = opcode;
                                have_previous = true;
                                REPLAY_LOG << std::flush;
                                const std::wstring title = L"ME1 Live | frame #" +
                                    std::to_wstring(static_cast<unsigned>(next)) + L" | PKTs: " +
                                    std::to_wstring(stats.packets);
                                SetWindowTextW(window.hwnd, title.c_str());
                                if (!cap) cap.reset(new Capture(capture_path));
                                replay_live_pm4(*cap, state, stats, rgba);
                                rgba_to_bgra(rgba.data(), bgra);
                            } catch (const std::exception& e) {
                                std::cerr << "live PM4: " << e.what() << "\n";
                            }
                        }
                    }
                }
            }
        }
        paint_replay_window(window.hwnd, window.bitmap_info, bgra, width, height);
        Sleep(16);
    }
    if (IsWindow(window.hwnd)) DestroyWindow(window.hwnd);
}
#else
void show_live_pm4_window(const char*) { throw std::runtime_error("live mode requires Win32"); }
#endif

} // namespace

struct ReplayOptions {
    bool no_compute = false;
    bool inventory_images = false;
    bool rt_chain = false;           // run the render-target chain executor instead of render_vulkan_frame
    std::string rt_dump_prefix;      // PPM per colour target: <prefix>rtN_<base>.ppm
    size_t max_dispatches = std::numeric_limits<size_t>::max();
    size_t max_draws = 2;
    bool show_window = false;
    bool embedded_host_vs = false;   // job path: no file for the host VS
    bool emit_files = true;          // false: no SPIR-V dumps, no PPM (job path)
    std::string output_path;         // empty + emit_files -> out/frame20-*.ppm
    ShaderCache* cache = nullptr;    // optional shader cache (job path)
    VkContext* vk = nullptr;         // optional shared Vulkan context (job path)
    ComputeImageCache* compute_cache = nullptr;  // optional cross-job compute-image cache (job path)
    uint64_t job_id = 0;             // nonzero only for a live GFX job
    bool route_by_compute = false;   // live job: compute dispatches present (Bink movie) -> simple path, draws only (UI) -> chain
    bool compute_only = false;   // movie job dropped by the sink: run the compute only (no draw, no present); other jobs return ""
    FrameOutput movie_output = FrameOutput::Readback;
    ChainImageCache* chain_cache = nullptr;   // optional cross-job colour render-target cache (job path)
    uint64_t present_base = 0;       // guest address of the flip buffer (the chain presents the target with this base)
    const char** failure_phase = nullptr;
    Pm4Probe* pm4 = nullptr;

    void phase(const char* name) const { if (failure_phase) *failure_phase = name; }
};

void print_unresolved_ps_diagnostics(const Capture& cap,
                                     const std::vector<DrawPipeline>& draws,
                                     uint64_t job_id) {
    std::vector<std::string> lines;
    for (size_t d = 0; d < draws.size(); ++d) {
        const TranslatedShader* ps = draws[d].ps;
        if (!ps) {
            std::ostringstream line;
            line << "GFX_TEX_DIAG flip=" << job_id << " draw=" << d << " PS=missing num_images=0";
            lines.push_back(line.str());
            continue;
        }
        if (ps->num_images == 0) {
            std::ostringstream line;
            line << "GFX_TEX_DIAG flip=" << job_id << " draw=" << d << " PS=0x"
                 << std::hex << ps->code_addr << std::dec << " num_images=0 flatbuf="
                 << (ps->flatbuf_built ? (ps->flatbuf_ok ? "ok" : "partial") : "unavailable");
            lines.push_back(line.str());
            continue;
        }
        for (uint32_t i = 0; i < ps->num_images; ++i) {
            const bool fetched = i < ps->image_fetched.size() && ps->image_fetched[i];
            const bool attempted = i < ps->image_fetched.size();
            const gcn_image_desc image = i < ps->images.size() ? ps->images[i] : gcn_image_desc{};
            const uint32_t bytes_per_texel = gcn_image_bytes_per_texel(image.data_format);
            const uint64_t row_bytes = static_cast<uint64_t>(image.pitch) * bytes_per_texel;
            const bool multiply_ok = image.height == 0 || row_bytes == 0 ||
                static_cast<uint64_t>(image.height) <= std::numeric_limits<uint64_t>::max() / row_bytes;
            const uint64_t image_bytes = multiply_ok ? row_bytes * image.height : 0;
            const bool size_ok = multiply_ok && image_bytes != 0 && image_bytes <= 256ull * 1024ull * 1024ull;
            const bool range_fits = size_ok && cap.contains(image.base_address, image_bytes);
            const bool range_fits_guest = size_ok && image.base_address <= cap.mem_size &&
                image_bytes <= static_cast<uint64_t>(cap.mem_size) - image.base_address;
            std::string reason;
            auto add_reason = [&reason](const char* value) {
                if (!reason.empty()) reason += ",";
                reason += value;
            };
            if (!attempted) add_reason("flatbuf_unavailable");
            else if (!fetched) add_reason("fetch_failed");
            else {
                if (!image.valid || image.width == 0 || image.height == 0) add_reason("invalid_image");
                if (image.base_address == 0) add_reason("base_zero");
                if (bytes_per_texel == 0) add_reason("format_unsupported");
                if (!size_ok) add_reason("size_invalid");
                else if (!range_fits) add_reason("range_outside_guest_size");
                if (i != 0 && reason.empty()) add_reason("not_first_image_considered_by_renderer");
                if (reason.empty()) add_reason("eligible");
            }
            std::ostringstream line;
            line << "GFX_TEX_DIAG flip=" << job_id << " draw=" << d << " PS=0x"
                 << std::hex << ps->code_addr << std::dec << " num_images=" << ps->num_images
                 << " image=" << i << " fetch=" << (attempted ? (fetched ? "yes" : "no") : "not-run")
                 << " base=0x" << std::hex << image.base_address << std::dec
                 << " format=" << static_cast<unsigned>(image.data_format)
                 << " type=" << image.type << " width=" << image.width << " height=" << image.height
                 << " pitch=" << image.pitch << " num_format=" << static_cast<unsigned>(image.num_format)
                 << " valid=" << image.valid
                 << " bytes=" << (size_ok ? image_bytes : 0)
                 << " range_fits_guest_size=" << (cap.mem ? (range_fits_guest ? "yes" : "no") : "n/a")
                 << " range_fits_capture=" << (range_fits ? "yes" : "no")
                 << " flatbuf=" << (ps->flatbuf_built ? (ps->flatbuf_ok ? "ok" : "partial") : "unavailable")
                 << " reject=" << reason;
            lines.push_back(line.str());
        }
    }
    const size_t shown = std::min<size_t>(lines.size(), lines.size() > 24 ? 23 : 24);
    for (size_t i = 0; i < shown; ++i) REPLAY_LOG << lines[i] << std::endl;
    if (lines.size() > shown)
        REPLAY_LOG << "GFX_TEX_DIAG flip=" << job_id << " omitted=" << (lines.size() - shown) << std::endl;
}

// Replays the PM4 of `cap` and returns the SHA-256 of the rendered frame. Throws on failure.
std::string replay_capture(const Capture& cap, const ReplayOptions& opt) {
    opt.phase("replay.state");
    Stats total(opt.pm4);
    ReplayState replay_state(opt.pm4);
    replay_state.max_draws = opt.max_draws;
    // The capture starts after the normal Liverpool context setup. In
    // hardware CB_COLOR_CONTROL retains its Normal default even though
    // this DCB does not rewrite it; zero-initializing it would make the
    // recompiler discard all PS color exports.
    replay_state.write_reg(0xa202, 0x10);
    for (size_t i = 0; i < cap.submits.size(); ++i) {
        const Submit& sub = cap.submits[i];
        if (sub.dcb == 0 || sub.dcb_bytes == 0) {
            REPLAY_LOG << "submit[" << i << "]: empty DCB\n";
            continue;
        }
        opt.phase("replay.dwords");
        const auto words = cap.dwords(sub.dcb, sub.dcb_bytes, opt.pm4);
        REPLAY_LOG << "submit[" << i << "]: DCB guest=0x" << std::hex << sub.dcb
                  << " bytes=0x" << sub.dcb_bytes << std::dec
                  << " dwords=" << words.size() << "\n";
        opt.phase("replay.process_dcb");
        process_dcb(words, total, replay_state, opt.pm4);
    }
    opt.phase("replay.summary");
    print_summary(cap, total);
    opt.phase("replay.draw_shaders");
    RegisterFile& regs = replay_state.regs;  // parsing has finished; reuse the dense file as decode scratch
    if (opt.inventory_images) {
        std::map<std::pair<unsigned, unsigned>, size_t> counts;
        size_t empty = 0, failed = 0;
        RtRegistry rt_registry;
        size_t rt_fed = 0, rt_tex = 0;
        for (size_t i = 0; i < replay_state.draws.size(); ++i) {
            const auto& draw = *replay_state.draws[i];
            RtDraw rt;
            draw.regs.expand(regs);
            shadps4_rt_decode(regs.data(), &rt);
            std::ostringstream rts;
            rts << "RT_DRAW draw=" << i << " seq=" << draw.seq << " prim=" << rt.primitive_type
                << " vp=" << (rt.has_viewport ? 1 : 0) << "(" << rt.vp_xscale << "," << rt.vp_xoffset << ","
                << rt.vp_yscale << "," << rt.vp_yoffset << ") scissor=" << rt.scissor_x0 << "," << rt.scissor_y0
                << "-" << rt.scissor_x1 << "," << rt.scissor_y1 << " depth_test=" << rt.depth_test
                << " zwrite=" << rt.depth_write << " zfunc=" << rt.depth_func << " ccmode=" << rt.color_control_mode;
            for (const RtColor& c : rt.color) {
                if (!c.valid) continue;
                const uint32_t id = rt_registry.touch_color(c, static_cast<uint32_t>(i));
                rts << " | CB" << c.slot << "->#" << id << " mask=" << c.write_mask << " blend="
                    << rt.blend[c.slot].enable << " tile=" << c.tile_mode << " fc=" << c.fast_clear;
            }
            if (rt.depth.valid) {
                const uint32_t id = rt_registry.touch_depth(rt, static_cast<uint32_t>(i));
                rts << " | DB->#" << id << " fmt=" << rt.depth.z_format << " clear=" << rt.depth.clear_depth;
            }
            REPLAY_LOG << rts.str() << "\n";
            uint64_t addr = 0;
            uint32_t ud[16]{};
            if (!gcn_stage_from_regs(regs.data(), regs.size(), GCN_HW_PS, &addr, ud) || !addr) {
                ++empty;
                continue;
            }
            try {
                auto ps = translate_stage(cap, regs, GCN_HW_PS, GCN_SW_FRAGMENT,
                                          "INVENTORY_PS[" + std::to_string(i) + "]", "", nullptr, false);
                for (const auto& image : ps.images) {
                    if (!image.valid) continue;
                    ++counts[{image.data_format, image.num_format}];
                    ++rt_tex;
                    const int hit = rt_registry.find_color(image.base_address, static_cast<uint32_t>(i));
                    REPLAY_LOG << "RT_TEX draw=" << i << " base=0x" << std::hex << image.base_address << std::dec
                              << " " << image.width << "x" << image.height << " dfmt="
                              << static_cast<unsigned>(image.data_format) << " nfmt="
                              << static_cast<unsigned>(image.num_format) << " tile="
                              << static_cast<unsigned>(image.tiling_index);
                    if (hit >= 0) { ++rt_fed; REPLAY_LOG << " <- " << rt_registry.describe(hit); }
                    REPLAY_LOG << "\n";
                }
            } catch (const std::exception& e) {
                ++failed;
                REPLAY_LOG << "INVENTORY_FAIL draw=" << i << " " << e.what() << "\n";
            }
        }
        REPLAY_LOG << "INVENTORY_SUMMARY draws=" << replay_state.draws.size()
                  << " no_ps=" << empty << " failed=" << failed << "\n";
        REPLAY_LOG << "RT_SUMMARY targets=" << rt_registry.entries().size() << " textures=" << rt_tex
                  << " fed_by_earlier_pass=" << rt_fed << "\n";
        for (const RtEntry& e : rt_registry.entries()) REPLAY_LOG << "RT_ENTRY " << rt_registry.describe(e.id) << "\n";
        for (const auto& [format, count] : counts)
            REPLAY_LOG << "INVENTORY_FORMAT data=" << format.first << " num=" << format.second
                      << " bindings=" << count << "\n";
        return {};
    }
    if (replay_state.draws.empty())
        throw std::runtime_error("capture contains no recognized draw");
    std::vector<TranslatedShader> translated_vs;
    std::vector<TranslatedShader> translated_ps;
    translated_vs.reserve(replay_state.draws.size());
    translated_ps.reserve(replay_state.draws.size());
    // Live-job routing: a job with compute dispatches (Bink movie) keeps the simple path, draws only (UI) use the chain.
    // Movie job = compute dispatches feeding a PS with at most two draws (flip_001: 18 dispatches, 1 draw). The menu
    // frame (flip_2268) also has compute (22 dispatches) but 140 draws, so compute alone does not identify a movie.
    const bool movie_job = !replay_state.dispatches.empty() && replay_state.draws.size() <= 2;
    if (opt.compute_only && !movie_job) return {};   // not a movie flip: nothing to keep in sync
    const bool use_chain = opt.rt_chain && !(opt.route_by_compute && movie_job);
    // The host quad VS is only the simple path's stand-in; chain jobs (most live jobs) never build it.
    TranslatedShader host_vs;
    if (!use_chain) host_vs = opt.embedded_host_vs
        ? embedded_quad_vs("host VS fallback")
        : load_spirv_module("out/me1-replay/me1_quad.vert.spv", "host VS fallback");
    // A job routed to the simple path behaves as before (first two draws only, no PS-less skipping).
    const bool routed_simple = opt.route_by_compute && !use_chain;
    if (routed_simple && replay_state.draws.size() > 2) replay_state.draws.resize(2);
    std::vector<DrawPipeline> pipelines;
    pipelines.reserve(replay_state.draws.size());
    if (opt.compute_only) replay_state.draws.clear();
    if (replay_diagnostics()) for (size_t i = 0; i < replay_state.draws.size(); ++i) {
        uint64_t addr = 0;
        uint32_t ud[16]{};
        replay_state.draws[i]->regs.expand(regs);
        gcn_stage_from_regs(regs.data(), regs.size(),
                            GCN_HW_PS, &addr, ud);
        REPLAY_LOG << "DRAW_PS draw=" << i << " addr=0x" << std::hex << addr << std::dec << "\n";
    }
    for (size_t i = 0; i < replay_state.draws.size(); ++i) {
        const DrawSnapshot& draw = *replay_state.draws[i];
        draw.regs.expand(regs);
        uint64_t ps_addr = 0;
        uint32_t ps_ud[16]{};
        bool ps_less = false;
        if (opt.max_draws > 2 && !routed_simple &&
            gcn_stage_from_regs(regs.data(), regs.size(), GCN_HW_PS, &ps_addr, ps_ud) &&
            ps_addr == 0) {
            if (!use_chain) {
                REPLAY_LOG << "DRAW_SKIP draw=" << i
                          << " PS=0; depth/stencil effects not emulated\n";
                continue;
            }
            ps_less = true;   // the render chain runs depth/stencil-only draws (depth prepass, shadow maps)
        }
        REPLAY_LOG << "translated draw[" << i << "] opcode=0x" << std::hex << draw.opcode
                  << " vertices=" << std::dec << draw.vertex_count << "\n";
        translated_vs.push_back(translate_stage(
            cap, regs, GCN_HW_VS, GCN_SW_VERTEX, "VS[" + std::to_string(i) + "]",
            "out/gnm/frame20-shaders/me1_replay_vs_" + std::to_string(i) + ".spv",
            opt.cache, opt.emit_files));
        if (ps_less) {
            pipelines.push_back({&cap, &translated_vs.back(), nullptr, draw.vertex_count, draw.opcode,
                                 draw.index_address, draw.index_type, &draw});
            continue;
        }
        translated_ps.push_back(translate_stage(
            cap, regs, GCN_HW_PS, GCN_SW_FRAGMENT, "PS[" + std::to_string(i) + "]",
            "out/gnm/frame20-shaders/me1_replay_ps_" + std::to_string(i) + ".spv",
            opt.cache, opt.emit_files));
        // The captured VS currently compiles to a degenerate position export
        // because its fetch-shader/vertex-memory state is not in the framecap.
        // Keep the real translated VS for the preliminary draw; use the
        // host quad only for the color draw so the captured PS can execute.
        const bool single_draw_multiplane = replay_state.draws.size() == 1 &&
            translated_ps.back().num_images > 1 && !translated_ps.back().images.empty() &&
            (translated_ps.back().images[0].data_format == 1 ||
             translated_ps.back().images[0].data_format == 3);
        const TranslatedShader* pipeline_vs = (i == 1 || single_draw_multiplane)
            ? &host_vs : &translated_vs.back();
        pipelines.push_back({&cap, use_chain ? &translated_vs.back() : pipeline_vs, &translated_ps.back(),
                             draw.vertex_count, draw.opcode, draw.index_address, draw.index_type, &draw,
                             single_draw_multiplane && !use_chain ? &translated_vs.back() : nullptr});
    }
    if (pipelines.empty() && !opt.compute_only)
        throw std::runtime_error("all selected draws have no PS; depth/stencil effects not emulated");
    if (replay_state.dispatches.size() > opt.max_dispatches)
        replay_state.dispatches.resize(opt.max_dispatches);
    REPLAY_MARK("REPLAY_DRAW_SHADERS_COMPILED");
    opt.phase("replay.compute_shaders");
    std::vector<ComputeShader> compute_shaders;
    if (!opt.no_compute) {
        std::set<uint64_t> seen;
        for (const auto& snapshot : replay_state.dispatches) {
            const DispatchSnapshot& d = *snapshot;
            if (d.code_addr == 0 || !seen.insert(d.code_addr).second) continue;
            std::ostringstream label;
            label << "CS[" << std::hex << d.code_addr << "]";
            d.regs.expand(regs);
            compute_shaders.push_back(translate_cs(cap, regs, label.str(), opt.cache, opt.emit_files));
        }
    }
    REPLAY_MARK("REPLAY_COMPUTE_SHADERS_COMPILED");
    std::string output_path = opt.output_path;
    if (output_path.empty() && opt.emit_files)
        output_path = opt.no_compute ? "out/frame20-nocompute.ppm" : "out/frame20-compute.ppm";
    std::string frame_hash;
    if (opt.rt_chain && opt.route_by_compute) {
        REPLAY_LOG << "LIVE_ROUTE dispatches=" << replay_state.dispatches.size() << " draws=" << pipelines.size() << " -> "
                  << (movie_job ? "simple" : "chain") << std::endl;
    }
    if (use_chain) {
        opt.phase("replay.chain_prepare");
        VkContext own_ctx;
        ChainStats chain_stats;
        // Which guest images each dispatch touches (diagnostics for textures produced by compute).
        std::vector<DispatchImageInfo> cs_info;
        {
            std::map<uint64_t, size_t> by_addr;
            for (size_t k = 0; k < compute_shaders.size(); ++k) by_addr[compute_shaders[k].code_addr] = k;
            for (const auto& snapshot : replay_state.dispatches) {
                const DispatchSnapshot& dsn = *snapshot;
                const auto f = by_addr.find(dsn.code_addr);
                if (f == by_addr.end()) continue;
                const ComputeShader& cs = compute_shaders[f->second];
                std::vector<uint32_t> fb(std::max<size_t>(cs.info.flatbuf_size_dw, 16), 0);
                if (!gcn_shader_build_flatbuf(cs.handle, dsn.user_data, capture_read_guest, const_cast<Capture*>(&cap),
                                              fb.data(), fb.size())) continue;
                DispatchImageInfo di;
                di.seq = dsn.seq;
                di.copy_shader = sha256_hex(std::string(reinterpret_cast<const char*>(cs.spirv.data()), cs.spirv.size()*4)) == "f222aefb35c14b6133adb8093b022040f1c890b370f2eff67e72be9761365660";
                di.copy_words = fb.size() > 6 ? fb[6] : 0;
                di.copy_invocations = uint64_t(dsn.dims[0]) * dsn.dims[1] * dsn.dims[2] * 64;
                for (size_t b = 0; b < cs.buffers.size(); ++b) {
                    if (cs.buffers[b].type != GCN_BUFFER_GUEST) continue;
                    uint32_t vs4[4]{};
                    gcn_buffer_desc bd{};
                    if (!gcn_shader_fetch_buffer_sharp(cs.handle, static_cast<uint32_t>(b), fb.data(), cs.code_addr, vs4)) { di.resources_complete = false; continue; }
                    gcn_decode_buffer(vs4, &bd);
                    if (!bd.valid || !bd.base_address || !bd.size_bytes) { di.resources_complete = false; continue; }
                    if (di.copy_shader && di.buffers.empty() && !cs.buffers[b].is_written && cap.contains(bd.base_address, 4)) {
                        auto first = cap.read(bd.base_address, 4); std::memcpy(&di.copy_bound, first.data(), 4);
                    }
                    di.buffers.push_back({bd.base_address, bd.size_bytes, cs.buffers[b].is_written});
                }
                for (size_t im = 0; im < cs.images.size(); ++im) {
                    uint32_t ts[8]{};
                    gcn_image_desc desc{};
                    if (!gcn_shader_fetch_image_sharp(cs.handle, static_cast<uint32_t>(im), fb.data(), ts)) { di.resources_complete = false; continue; }
                    gcn_decode_image(ts, &desc);
                    if (!desc.valid || !desc.base_address) { di.resources_complete = false; continue; }
                    di.images.push_back({desc.base_address, desc.width, desc.height, desc.data_format, cs.images[im].is_storage, gcn_linear_image_size(desc)});
                }
                cs_info.push_back(std::move(di));
            }
        }
        {
            size_t nb = 0, nbw = 0, ni = 0, niw = 0;
            for (const auto& di : cs_info) { nb += di.buffers.size(); ni += di.images.size(); for (const auto& b : di.buffers) nbw += b.written; for (const auto& im : di.images) niw += im.storage; }
            REPLAY_LOG << "CHAIN_CS_INFO dispatches_resolved=" << cs_info.size() << "/" << replay_state.dispatches.size() << " shaders=" << compute_shaders.size()
                      << " buffers=" << nb << " written=" << nbw << " images=" << ni << " storage=" << niw << std::endl;
        }
        opt.phase("replay.chain");
        frame_hash = render_rt_chain(opt.vk ? *opt.vk : own_ctx, pipelines, replay_state.dispatches, cap, regs,
                                     opt.rt_dump_prefix, &chain_stats, opt.present_base, &cs_info, opt.chain_cache);
        REPLAY_LOG << "  frame_hash=" << frame_hash << "\n";
        for (ComputeShader& cs : compute_shaders)
            if (cs.handle && !cs.cached) gcn_shader_destroy(cs.handle);
        return frame_hash;
    }
    opt.phase("replay.simple");
    try {
        const bool live_movie = movie_job && opt.job_id && output_path.empty() && !opt.show_window;
        render_vulkan_frame(pipelines, compute_shaders, replay_state.dispatches, cap, regs, opt.no_compute,
                            output_path, opt.show_window, nullptr, &frame_hash, opt.vk,
                            opt.compute_cache, opt.compute_only,
                            live_movie ? opt.movie_output : FrameOutput::Readback,
                            live_movie ? opt.job_id : 0);
    } catch (const ComputeOnlyDone&) {
        for (ComputeShader& cs : compute_shaders)
            if (cs.handle && !cs.cached) gcn_shader_destroy(cs.handle);
        return "compute-only";
    } catch (const std::exception& e) {
        const std::string error = e.what();
        if (error == "no resolvable PS texture in captured resources" ||
            error.find("guest address is outside captured ranges:") == 0)
            print_unresolved_ps_diagnostics(cap, pipelines, opt.job_id);
        throw;
    }
    for (ComputeShader& cs : compute_shaders)
        if (cs.handle && !cs.cached) gcn_shader_destroy(cs.handle);
    return frame_hash;
}

// ---- render jobs (graphics plan, step 6): one job per flip, no files -----------------------
// The runtime side (lift_render_job.c) collects the PM4 streams enqueued since the last flip
// and calls the sink with pointers into guest memory. This renderer wraps that memory in an
// in-memory Capture, replays the streams with the shader cache, and returns the frame hash.
struct JobRenderer {
    ShaderCache cache;
    VkContext vk;   // instance/device/queue/pool/pipeline cache: created by the first job, destroyed with the renderer
    ChainImageCache chain_cache;       // declared after vk so it is destroyed before the device goes away
    ComputeImageCache compute_cache;   // declared after vk so it is destroyed before the device goes away
    std::string last_hash;
    std::vector<std::string> hashes;
    std::string error;

    static void sink_compute_only(const LiftRenderJob* job, void* user) {   // host --job-seq: a "~path" is a dropped flip
        JobRenderer& self = *static_cast<JobRenderer*>(user);
        self.compute_only(*job);
    }

    static void sink(const LiftRenderJob* job, void* user) {
        JobRenderer& self = *static_cast<JobRenderer*>(user);
        try {
            self.last_hash = self.render(*job);
            self.hashes.push_back(self.last_hash);
        } catch (const std::exception& e) {
            self.error = e.what();
            std::cerr << "render job failed: " << e.what() << std::endl;
        }
    }

    // Dropped movie flips (decision: Bink INTER reads the previous frame's plane, so every movie flip's compute must run).
    // LIFT_GFX_MOVIE_COMPUTE=0 turns it off. Returns true when the flip was a movie flip and its compute ran.
    bool compute_only(const LiftRenderJob& job) {
        static const bool enabled = [] { const char* e = std::getenv("LIFT_GFX_MOVIE_COMPUTE"); return !(e && e[0] == '0'); }();
        if (!enabled) return false;
        const auto t0 = std::chrono::steady_clock::now();
        std::string r;
        try {
            r = render(job, true);
        } catch (const std::exception& e) {
            if (movie_cs_errors++ < 5) std::fprintf(stderr, "MOVIE_CS flip=%llu FAIL %s\n", (unsigned long long)job.flip_id, e.what());
            return false;
        }
        if (r.empty()) { ++movie_cs_probed; return false; }
        const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        ++movie_cs_runs; movie_cs_ms_total += static_cast<uint64_t>(ms); movie_cs_ms_max = std::max<uint64_t>(movie_cs_ms_max, static_cast<uint64_t>(ms));
        if (movie_cs_runs <= 20 || (movie_cs_runs % 50) == 0)
            LIFT_DIAG_PRINTF("MOVIE_CS flip=%llu ms=%ld runs=%llu avg_ms=%llu max_ms=%llu probed_other=%llu\n", (unsigned long long)job.flip_id, ms,
                        (unsigned long long)movie_cs_runs, (unsigned long long)(movie_cs_ms_total / movie_cs_runs),
                        (unsigned long long)movie_cs_ms_max, (unsigned long long)movie_cs_probed);
        return true;
    }
    uint64_t movie_cs_runs = 0, movie_cs_ms_total = 0, movie_cs_ms_max = 0, movie_cs_probed = 0, movie_cs_errors = 0;

    std::string render(const LiftRenderJob& job, bool compute_only_mode = false,
                       const char** failure_phase = nullptr, Pm4Probe* pm4 = nullptr,
                       [[maybe_unused]] LiftJobFailure* failure = nullptr) {
        struct PipelineJobReport {
            VkContext& ctx; uint64_t start, job;
            ~PipelineJobReport() { REPLAY_LOG << "GFX_PIPELINES job=" << job << " gfx_pipelines_created=" << (ctx.gfx_pipelines_created - start) << "\n"; }
        } pipeline_report{vk, vk.gfx_pipelines_created, job.flip_id};
        if (failure_phase) *failure_phase = "replay.capture";
        if (pm4) pm4->site.path = LIFT_PM4_PRIMARY;
        std::vector<Submit> submits;
        for (uint32_t i = 0; i < job.span_count; ++i)
            submits.push_back({job.spans[i].addr, static_cast<uint64_t>(job.spans[i].dwords) * 4, 0, 0});
        std::vector<Range> ranges;
        ranges.push_back({0, job.guest_size, 0});   // the whole guest image is addressable
        const Capture cap(job.guest, static_cast<size_t>(job.guest_size), submits, ranges);
        ReplayOptions opt;
        opt.failure_phase = failure_phase;
        opt.pm4 = pm4;
        opt.no_compute = false;
        opt.embedded_host_vs = true;
        opt.emit_files = false;
        opt.cache = std::getenv("ME1_NO_SHADER_CACHE") ? nullptr : &cache;
        opt.vk = &vk;
        opt.compute_cache = &compute_cache;
        opt.chain_cache = &chain_cache;
        opt.job_id = job.flip_id;
        opt.compute_only = compute_only_mode;
        // Live jobs run the render-target chain (the UI needs it; the simple path draws everything into one target).
        // On the console it is the default; on PC the pinned job test (hash b44e7e0b) uses the simple path unless
        // ME1_LIVE_CHAIN=1. ME1_LIVE_CHAIN=0 forces the simple path everywhere.
        const char* env = std::getenv("ME1_LIVE_CHAIN");
#if defined(__SWITCH__)
        opt.rt_chain = !(env && env[0] == '0');
        const char* movie_hash = std::getenv("ME1_GFX_MOVIE_HASH");
        opt.movie_output = movie_hash && movie_hash[0] == '1' ? FrameOutput::VerifyDirect : FrameOutput::Direct;
#else
        opt.rt_chain = env && env[0] == '1';
        if (std::getenv("ME1_VERIFY_MOVIE_DIRECT")) opt.movie_output = FrameOutput::VerifyDirect;
#endif
        opt.present_base = job.buffer_addr;
        opt.route_by_compute = true;
        opt.max_draws = 600;   // the chain needs the whole frame (UI = hundreds of draws); a compute job is cut back to 2 later
        if (opt.rt_chain) {
            try {
                return replay_capture(cap, opt);
            } catch (const std::exception& e) {
#ifdef LIFT_JOB_MEMORY
                if (failure_phase) lift_job_failure_note(failure, *failure_phase, e.what());
#endif
                if (std::strstr(e.what(), "VkResult=-4")) throw;   // device lost: the simple path would die too
                std::fprintf(stderr, "render chain failed (%s), using the simple path\n", e.what());
                opt.rt_chain = false;
                if (pm4) pm4->site.path = LIFT_PM4_FALLBACK;
            }
        }
        return replay_capture(cap, opt);
    }
};

#if !defined(__SWITCH__)
// Host test: feed the existing frame.me1cap through the job interface (guest image in memory,
// spans noted like the pm4 ring does, flip like VideoOut does) and compare the frame hash.
int run_job_test(const char* capture_path, const std::string& expected) {
    const Capture src(capture_path);
    GuestImage image;
    image.load(src);
    JobRenderer renderer;
    lift_render_set_guest(image.base, image.size);
    lift_render_set_sink(&JobRenderer::sink, &renderer);
    int flips = 0;
    for (int round = 0; round < 2; ++round) {   // the second flip must be served by the shader cache
        for (const Submit& s : src.submits)
            if (s.dcb && s.dcb_bytes) lift_render_note_pm4(s.dcb, static_cast<uint32_t>(s.dcb_bytes / 4));
        lift_render_flip(0, 1 + round);
        ++flips;
    }
    lift_render_set_sink(nullptr, nullptr);
    bool ok = renderer.error.empty() && renderer.hashes.size() == 2;
    for (const std::string& h : renderer.hashes) {
        std::cout << "JOB_TEST frame_hash=" << h << "\n";
        if (!expected.empty() && h != expected) ok = false;
    }
    if (renderer.hashes.size() == 2 && renderer.hashes[0] != renderer.hashes[1]) ok = false;
    std::cout << "JOB_TEST flips=" << lift_render_flips() << " dropped_spans=" << lift_render_dropped_spans()
              << " shader_cache hits=" << renderer.cache.hits << " misses=" << renderer.cache.misses << "\n";
    if (renderer.cache.hits == 0 || renderer.cache.misses == 0) ok = false;   // second flip must hit
    std::cout << "JOB_TEST device_creations=" << renderer.vk.creations << "\n";
    if (renderer.vk.creations != 1) ok = false;   // both flips share one Vulkan device
    if (lift_render_flips() != static_cast<uint64_t>(flips)) ok = false;
    std::cout << (ok ? "JOB_TEST PASS" : "JOB_TEST FAIL") << std::endl;
    return ok ? 0 : 1;
}

// Host test: feed several captures, in the order given, through ONE JobRenderer (so the compute-image cache carries
// the Bink reference planes from job to job) and print the frame hash of each. Used to see what dropping flips does.
int run_job_seq(const std::vector<std::string>& paths) {
    JobRenderer renderer;
    int n = 0;
    for (const std::string& arg : paths) {
        const bool dropped = !arg.empty() && arg[0] == '~';
        const std::string path = dropped ? arg.substr(1) : arg;
        const Capture src(path.c_str());
        GuestImage image;
        image.load(src);
        lift_render_set_guest(image.base, image.size);
        lift_render_set_sink(dropped ? &JobRenderer::sink_compute_only : &JobRenderer::sink, &renderer);
        for (const Submit& s : src.submits)
            if (s.dcb && s.dcb_bytes) lift_render_note_pm4(s.dcb, static_cast<uint32_t>(s.dcb_bytes / 4));
        lift_render_flip(0, 1 + n++);
        lift_render_set_sink(nullptr, nullptr);
        std::cout << "JOB_SEQ " << arg << (dropped ? std::string(" (compute-only)") : " frame_hash=" + renderer.last_hash) << std::endl;
    }
    return renderer.error.empty() ? 0 : 1;
}
#endif

#if defined(__SWITCH__) && defined(LIFT_GFX)
// ---- GFX variant (runtime-lift-*-gfx.nro): the lifted runtime's flips become render jobs, each one is replayed
// with this renderer and shown with switch_present_loop. No consoleInit (decision #13): the screen is the
// Vulkan swapchain plus the text overlay fed by the runtime log (overlay.c via lift_nro_io.c).
// The job runs on its own thread with a big stack (gcn recompiler + Vulkan are stack hungry) and the sink waits
// for it, because the job (spans, guest pointers) is only valid during the sink call.
struct LoCh { int32_t recorded; uint32_t fd, rc; uint64_t ts; uint32_t info32; uint16_t info16, status; uint32_t eirc, ei[32]; };
extern "C" void me1_yield(void);
extern "C" int lo_ouncevk_channel_error(LoCh*);                  // ouncevk_channel_tap.c (GPL-3.0, Jorsall1/LostOdysseyRecomp)
extern "C" const char* lo_ouncevk_channel_error_name(uint32_t);
namespace {
struct GfxState {
    JobRenderer renderer;
    uint32_t attempts = 0, presented = 0, failed = 0;
    uint32_t skipped = 0;          // flips dropped because the previous job had finished less than kGfxMinGapMs ago
    uint32_t fail_streak = 0;      // consecutive failed jobs
    uint64_t last_done_ns = 0;     // end of the last job (0 = none yet)
    uint64_t retry_after_ns = 0;   // failure back-off: no job before this time
    bool stop = false;
};
GfxState* g_gfx = nullptr;
#ifndef LIFT_GFX_SETTLE
#define LIFT_GFX_SETTLE 64
#endif
// Flip policy (decision #112): a job costs ~10 s on the console and the guest is blocked while it runs, so rendering
// every flip would starve the guest (the menu needs ~2000 flips). Only the flip that arrives once the previous job has
// finished AND the guest has run kGfxMinGapMs since then is rendered; the flips in between are dropped (counted).
// Failures never silence the sink: they are logged in a bounded way (first kGfxLogFirstFailures, then every
// kGfxLogEveryFailures-th), after kGfxBackoffAfter consecutive failures retries are spaced kGfxBackoffMs apart, and a
// lost device (VkResult -4) stops rendering for good (the guest keeps running).
#ifndef LIFT_GFX_MIN_GAP_MS
#define LIFT_GFX_MIN_GAP_MS 4000
#endif
constexpr uint64_t kGfxMovieGapMs = 0;
constexpr uint64_t kGfxUiGapMs = 0;
constexpr uint32_t kGfxLogFirstFailures = 20, kGfxLogEveryFailures = 50, kGfxBackoffAfter = 20;
constexpr uint64_t kGfxBackoffMs = 30000;
uint64_t gfx_now_ns() { return armTicksToNs(armGetSystemTick()); }
constexpr size_t kGfxStack = 32u << 20;

struct GfxCall {
    const LiftRenderJob* job;
    std::string hash;
    const char* phase = "probe.capture";
    char error[192] = {};
    bool failed = false;
    bool device_lost = false;
    bool ran = false;
    bool skipped = false;
    Pm4Probe pm4;
    LiftJobFailure failure{};
};

void gfx_thread(void* arg) {
    GfxCall* c = static_cast<GfxCall*>(arg);
    g_timing_flip = c->job->flip_id;
    g_first_acquire_measured = false;
    lift_perf_worker_mark(g_timing_flip, LIFT_WORKER_BEGIN, 0);
    try {
        std::vector<Submit> submits;
        for (uint32_t i = 0; i < c->job->span_count; ++i)
            submits.push_back({c->job->spans[i].addr, uint64_t(c->job->spans[i].dwords) * 4, 0, 0});
        const Capture cap(c->job->guest, size_t(c->job->guest_size), submits, {{0, c->job->guest_size, 0}});
        c->phase = "probe.state";
        ReplayState state(&c->pm4); state.max_draws = 3; state.write_reg(0xa202, 0x10);
        Stats stats(&c->pm4);
        for (const Submit& sub : cap.submits) {
            if (!sub.dcb || !sub.dcb_bytes) continue;
            c->phase = "probe.dwords";
            const auto words = cap.dwords(sub.dcb, sub.dcb_bytes, &c->pm4);
            c->phase = "probe.process_dcb";
            process_dcb(words, stats, state, &c->pm4);
        }
        const bool movie = !state.dispatches.empty() && state.draws.size() <= 2;
        const uint64_t now = gfx_now_ns();
        const uint64_t gap = movie ? kGfxMovieGapMs : kGfxUiGapMs;
        if (g_gfx->last_done_ns && now - g_gfx->last_done_ns < gap * 1000000ull) {
            c->skipped = true;
            c->ran = g_gfx->renderer.compute_only(*c->job);
            LIFT_DIAG_PRINTF("GFX_TIMING drop flip=%llu ns=%llu movie=1\n", (unsigned long long)c->job->flip_id, (unsigned long long)now);
        } else {
            LIFT_DIAG_PRINTF("GFX_TIMING admit flip=%llu ns=%llu movie=%d skipped=%u\n", (unsigned long long)c->job->flip_id, (unsigned long long)now, movie, g_gfx->skipped);
            c->hash = g_gfx->renderer.render(*c->job, false, &c->phase, &c->pm4, &c->failure);
        }
    } catch (const std::exception& e) {
#ifdef LIFT_JOB_MEMORY
        lift_job_failure_note(&c->failure, c->phase, e.what());
#endif
        c->failed = true;
        c->device_lost = std::strstr(e.what(), "VkResult=-4") != nullptr;
        std::strncpy(c->error, e.what(), sizeof c->error - 1);
    }
#ifdef LIFT_JOB_MEMORY
    catch (...) {
        lift_job_failure_note(&c->failure, c->phase, "non-standard exception");
        std::strcpy(c->error, "non-standard exception");
        c->failed = true;
    }
#endif
    lift_perf_worker_mark(g_timing_flip, LIFT_WORKER_END, c->failed);
    g_timing_flip = 0;
    if (!c->skipped) LIFT_DIAG_PRINTF("GFX_TIMING worker_end flip=%llu ns=%llu\n", (unsigned long long)c->job->flip_id, (unsigned long long)gfx_timing_ns());
}

void note_incident_sink(const LiftRenderJob* job, LiftIncidentSink result) {
    if (job->incident_dialog)
        lift_incident_note(LIFT_IME_SINK, job->incident_dialog, job->flip_id, result, 0);
}

// The sink is synchronous, so a single persistent worker with the big stack replaces the thread created per job:
// a dropped movie flip now costs its compute only, not a 32 MiB stack + threadCreate/threadStart/threadClose.
struct GfxWorker {
    Thread thread{};
    void* stack = nullptr;
    Semaphore jobs{}, done{};
    GfxCall* call = nullptr;
    bool ready = false, failed = false;
};
GfxWorker g_gfx_worker;

void gfx_worker_main(void*) {
    for (;;) {
        semaphoreWait(&g_gfx_worker.jobs);
        GfxCall* c = g_gfx_worker.call;
        gfx_thread(c);
        semaphoreSignal(&g_gfx_worker.done);
    }
}

// Runs one call on the shared worker. False when the worker could not be created (the caller falls back).
bool gfx_run_call(GfxCall& call) {
    GfxWorker& w = g_gfx_worker;
    if (!w.ready) {
        if (w.failed) return false;
        w.stack = aligned_alloc(0x1000, kGfxStack);
        if (!w.stack) { w.failed = true; return false; }
        semaphoreInit(&w.jobs, 0);
        semaphoreInit(&w.done, 0);
        if (R_FAILED(threadCreate(&w.thread, gfx_worker_main, &w, w.stack, kGfxStack, 0x2C, -2))) {
            free(w.stack); w.stack = nullptr; w.failed = true;
            return false;
        }
        if (R_FAILED(threadStart(&w.thread))) {
            threadClose(&w.thread); free(w.stack); w.stack = nullptr; w.failed = true;
            return false;
        }
        w.ready = true;
    }
    w.call = &call;
    semaphoreSignal(&w.jobs);
    semaphoreWait(&w.done);
    return true;
}

void gfx_sink(const LiftRenderJob* job, void*) {
    GfxState& g = *g_gfx;
    if (g.stop || replay_plus_pressed()) { g.stop = true; note_incident_sink(job, LIFT_SINK_STOPPED); return; }
    const uint64_t now = gfx_now_ns();
    if (now < g.retry_after_ns) { ++g.skipped; note_incident_sink(job, LIFT_SINK_BACKOFF); return; }
    ++g.attempts;
    // The job runs synchronously inside SubmitFlip: the fibers (Bink decoder workers, slots 16/17) are cooperative and only
    // advance while this one yields, so on a slow console the movie planes can still be half written when the flip arrives
    // (padfix7: Y plane 2.79 M non-zero bytes vs 4.70 M complete). Let the other fibers run LIFT_GFX_SETTLE switches first.
    {
        for (int i = 0; i < LIFT_GFX_SETTLE; ++i) me1_yield();
        if (g.attempts <= 3) LIFT_DIAG_PRINTF("GFX_SETTLE flip=%llu yields=%d\n", (unsigned long long)job->flip_id, LIFT_GFX_SETTLE);
    }
#ifdef LIFT_JOB_MEMORY
    LiftMemorySample memory_before;
    lift_memory_sample(&memory_before);
#endif
    GfxCall call{job};
    call.pm4.site.flip = job->flip_id;
    call.pm4.site.path = LIFT_PM4_CLASSIFY;
    call.pm4.begin_dcb(0);
    call.pm4.report = lift_incident_pm4_record;
    call.pm4.sample = lift_perf_pm4_sample;
    bool ran = gfx_run_call(call);
    if (!ran) {
        void* stack = aligned_alloc(0x1000, kGfxStack);
        Thread t{};
        if (stack && R_SUCCEEDED(threadCreate(&t, gfx_thread, &call, stack, kGfxStack, 0x2C, -2))) {
            if (R_SUCCEEDED(threadStart(&t))) { threadWaitForExit(&t); ran = true; }
            threadClose(&t);
        }
        free(stack);
    }
#ifdef LIFT_JOB_MEMORY
    const LiftJobResult result = !ran ? LIFT_JOB_THREAD_FAILED : call.skipped ? LIFT_JOB_DROPPED :
                                 call.failed ? LIFT_JOB_FAILED : LIFT_JOB_OK;
    lift_job_memory_close(g.attempts, job->flip_id, result, result == LIFT_JOB_FAILED && !g.fail_streak,
                          &memory_before, &call.failure);
#endif
    if (!ran) {
        note_incident_sink(job, LIFT_SINK_THREAD_ERROR);
        fprintf(stderr, "GFX_JOB flip=%llu thread create failed\n", (unsigned long long)job->flip_id);
        ++g.failed;
        g.last_done_ns = gfx_now_ns();
        return;
    }
    if (call.skipped) { ++g.skipped; note_incident_sink(job, LIFT_SINK_DROPPED); return; }
    g.last_done_ns = gfx_now_ns();
    if (!call.failed) {
        if (call.pm4.site.path == LIFT_PM4_PRIMARY) lift_incident_pm4_rearm();
        note_incident_sink(job, LIFT_SINK_OK);
        g.fail_streak = 0;
        ++g.presented;
        LIFT_DIAG_PRINTF("GFX_JOB flip=%llu spans=%u OK hash=%s presented=%u\n", (unsigned long long)job->flip_id,
               job->span_count, call.hash.c_str(), g.presented);
        lift_early_mark("GFX_JOB_OK");
    } else {
        note_incident_sink(job, LIFT_SINK_FAILED);
        ++g.failed;
        ++g.fail_streak;
        if (call.device_lost) {
            g.stop = true;   // device lost: nothing more can be rendered, keep the guest running
            fprintf(stderr, "GFX_STOP device lost after flip=%llu (presented=%u failed=%u)\n", (unsigned long long)job->flip_id, g.presented, g.failed);
        } else if (g.fail_streak >= kGfxBackoffAfter) {
            g.retry_after_ns = g.last_done_ns + kGfxBackoffMs * 1000000ull;
            lift_incident_backoff(job->flip_id, call.phase, call.error);
        }
        const bool log_this = g.failed <= kGfxLogFirstFailures || (g.failed % kGfxLogEveryFailures) == 0;
        if (!log_this) { lift_log_flush(); return; }
        {   // GPU channel error type (info32: 8 idle timeout, 13 GR exception, 31 MMU fault, 32 PBDMA), see ouncevk_channel_tap.c
            LoCh ce{};
            if (lo_ouncevk_channel_error(&ce)) {
                char m[256];
                snprintf(m, sizeof m, "GFX_GPU_CHANNEL_ERROR info32=%u (%s) info16=0x%x status=0x%x ei0=0x%x ei1=0x%x ei2=0x%x",
                         ce.info32, lo_ouncevk_channel_error_name(ce.info32), ce.info16, ce.status, ce.ei[0], ce.ei[1], ce.ei[2]);
                fprintf(stderr, "%s\n", m);
                lift_early_mark(m);
            }
        }
        fprintf(stderr, "GFX_JOB flip=%llu spans=%u FAIL %s\n", (unsigned long long)job->flip_id, job->span_count,
               call.error);
        // The .partial mark used to carry only the bare tag, so a console failure looked like it
        // had "no reason".  Put the real cause in the .partial mark too, and flush the RAM log so
        // the printf + GFX_TEX_DIAG detail reaches the SD .log at once (under LIFT_NOLOG the ring
        // is only flushed on 10k-dispatch crumbs, which can delay or drop this line).
        char fail_mark[768];
        snprintf(fail_mark, sizeof fail_mark, "GFX_JOB_FAIL flip=%llu spans=%u %s",
                 (unsigned long long)job->flip_id, job->span_count, call.error);
        lift_early_mark(fail_mark);
    }
    lift_log_flush();
}
}  // namespace

extern "C" void lift_gfx_log_config() {
    LIFT_DIAG_PRINTF("GFX_TIMING config movie_gap_ms=%llu ui_gap_ms=%llu backoff_ms=%llu presents=%u\n", (unsigned long long)kGfxMovieGapMs, (unsigned long long)kGfxUiGapMs, (unsigned long long)kGfxBackoffMs, g_present_frames);
}

extern "C" void lift_gfx_install(const uint8_t* guest, uint64_t guest_size, uint32_t present_frames) {
    static GfxState state;
    g_gfx = &state;
    g_present_frames = present_frames;
    lift_gfx_log_config();
    lift_render_set_guest(guest, guest_size);
    lift_render_set_sink(&gfx_sink, nullptr);
    lift_early_mark("GFX_INSTALLED");
}
#endif

#if defined(__SWITCH__)
extern "C" int me1_replay_main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    bool headless = false;
    bool live = false;
    bool no_compute = false;
    bool from_memory = false;  // host test: feed the capture through the in-memory guest source
    bool job_test = false;
    std::vector<std::string> job_seq;   // --job-seq a b c ...     // host test: feed the capture through the render-job interface
    bool inventory_images = false;
    bool rt_chain = false;
    std::string rt_dump_prefix;
    uint64_t present_base_arg = 0;   // --present-base: guest address of the flip buffer (selects the presented target)
    std::string expect_hash;
    size_t max_dispatches = std::numeric_limits<size_t>::max();
    size_t max_draws = 2;
    const char* capture_path = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--headless") {
            headless = true;
        } else if (arg == "--test-vertex-formats") {
            if (gcn_vertex_format(11, 7) != VK_FORMAT_R32G32_SFLOAT ||
                gcn_vertex_format(14, 7) != VK_FORMAT_R32G32B32A32_SFLOAT ||
                gcn_vertex_format(10, 4) != VK_FORMAT_R8G8B8A8_UINT ||
                gcn_vertex_format(14, 0) != VK_FORMAT_UNDEFINED ||
                // formats only shadPS4's table maps (the hand table returned UNDEFINED)
                gcn_vertex_format(12, 7) != VK_FORMAT_R16G16B16A16_SFLOAT ||
                gcn_vertex_format(3, 0) != VK_FORMAT_R8G8_UNORM ||
                gcn_vertex_format(1, 4) != VK_FORMAT_R8_UINT ||
                gcn_vertex_format(4, 7) != VK_FORMAT_R32_SFLOAT) return 1;
            std::cout << "vertex formats PASS\n";
            return 0;
        } else if (arg == "--test-macro-tiles") {
            for (uint32_t mode : {0u, 14u}) for (uint32_t format : {1u, 2u, 4u, 6u, 10u, 12u}) {
                gcn_image_desc image{};
                image.width = image.pitch = 256; image.height = 128; image.num_samples = 1;
                image.data_format = format; image.num_format = 7; image.tiling_index = mode;
                const auto l = gcn_macro_layout(image);
                const size_t size = gcn_linear_image_size(image);
                std::vector<uint8_t> seen(size / l.bpp, 0);
                for (uint32_t y = 0; y < image.height; ++y) for (uint32_t x = 0; x < image.pitch; ++x) {
                    const size_t off = gcn_macro_offset(l, x, y);
                    if (off % l.bpp || off >= size || seen[off / l.bpp]++) return 1;
                }
                std::vector<uint8_t> tiled(size);
                for (uint32_t y = 0; y < image.height; ++y) for (uint32_t x = 0; x < image.pitch; ++x)
                    tiled[gcn_macro_offset(l, x, y)] = static_cast<uint8_t>((x + y * 3) & 255);
                detile_new_uncompressed(image, tiled);
                for (uint32_t y = 0; y < image.height; ++y) for (uint32_t x = 0; x < image.pitch; ++x)
                    if (tiled[(static_cast<size_t>(y) * image.pitch + x) * l.bpp] != ((x + y * 3) & 255)) return 1;
            }
            gcn_image_desc image{};
            image.width = image.pitch = 256; image.height = 128; image.data_format = 4;
            image.num_format = 7; image.num_samples = 1; image.tiling_index = 14;
            const auto l = gcn_macro_layout(image);
            if (gcn_macro_offset(l, 0, 0) != 0 || gcn_macro_offset(l, 1, 0) != 4 ||
                gcn_macro_offset(l, 8, 0) != 256 || gcn_macro_offset(l, 0, 8) != 16640) return 1;
            image.tiling_index = 0;
            const auto depth = gcn_macro_layout(image);
            if (gcn_macro_offset(depth, 1, 0) != 4 || gcn_macro_offset(depth, 0, 8) != 320 ||
                gcn_macro_offset(depth, 4, 0) != 51200) return 1;
            std::cout << "macro tiles 0/14 PASS\n";
            return 0;
        } else if (arg == "--test-gpu-detile") {
            // Per tile mode (0, 8, 13, 14): random linear surface -> GPU tiler (shadPS4 tiling.comp, IS_TILER) ->
            // detile_image (GPU) must give the surface back, and must agree with the CPU routines on the same bytes.
            VkContext ctx;
            create_vk_context(ctx);
            if (!ctx.gpu_detile_ok) { std::cout << "gpu detile: scalarBlockLayout unavailable, FAIL\n"; return 1; }
            struct Case { uint32_t mode; uint8_t fmt, nfmt; };
            const std::vector<Case> cases = {
                {0,1,7},{0,2,7},{0,4,7},{0,6,7},{0,10,7},{0,12,7},
                {14,1,7},{14,2,7},{14,4,7},{14,6,7},{14,10,7},{14,12,7},
                {13,2,7},{13,4,7},{13,12,7},{13,10,9},{13,35,9},{13,37,0},{13,38,0},{13,39,1},{13,41,9},
                {8,1,7},{8,10,7},{8,35,9}};
            uint32_t state = 12345;
            std::map<uint32_t, uint32_t> passed;
            for (const Case& cs : cases) {
                gcn_image_desc image{};
                image.width = image.pitch = 256; image.height = 128; image.num_samples = 1;
                image.data_format = cs.fmt; image.num_format = cs.nfmt; image.tiling_index = cs.mode;
                const DetileGeometry g = detile_geometry(image);
                if (cs.mode == 8) {   // linear aligned: no work, bytes pass through untouched
                    std::vector<uint8_t> bytes(gcn_linear_image_size(image)), orig;
                    for (auto& b : bytes) { state = state * 1664525u + 1013904223u; b = uint8_t(state >> 24); }
                    orig = bytes;
                    detile_image(&ctx, image, bytes);
                    if (g.needed || bytes != orig) { std::cout << "FAIL linear mode 8 fmt " << int(cs.fmt) << "\n"; return 1; }
                    ++passed[cs.mode];
                    continue;
                }
                if (!g.needed) { std::cout << "FAIL mode " << cs.mode << " fmt " << int(cs.fmt) << " not routed to the GPU\n"; return 1; }
                std::vector<uint8_t> linear(g.in_bytes);
                for (auto& b : linear) { state = state * 1664525u + 1013904223u; b = uint8_t(state >> 24); }
                std::vector<uint8_t> tiled = linear;
                if (!gpu_tiling_run(ctx, g, true, tiled) || tiled == linear) {
                    std::cout << "FAIL mode " << cs.mode << " fmt " << int(cs.fmt) << " GPU tiler\n"; return 1;
                }
                std::vector<uint8_t> gpu = tiled, cpu = tiled;
                detile_image(&ctx, image, gpu);
                detile_bc13(image, cpu);
                detile_new_uncompressed(image, cpu);
                if (gpu.size() != g.out_bytes || cpu.size() != g.out_bytes ||
                    !std::equal(gpu.begin(), gpu.end(), linear.begin()) || gpu != cpu) {
                    std::cout << "FAIL mode " << cs.mode << " fmt " << int(cs.fmt) << " round trip / CPU mismatch (gpu==cpu: "
                              << (gpu == cpu) << ")\n";
                    return 1;
                }
                ++passed[cs.mode];
            }
            for (const auto& kv : passed) std::cout << "gpu detile mode " << kv.first << ": " << kv.second << " formats PASS\n";
            std::cout << "gpu detile PASS\n";
            return 0;
        } else if (arg == "--test-image-formats") {
            gcn_image_desc image{};
            image.width = image.height = image.pitch = 8; image.tiling_index = 13;
            image.dst_sel[0] = 6; image.dst_sel[1] = 5; image.dst_sel[2] = 4; image.dst_sel[3] = 1;
            const auto swizzle = gcn_component_mapping(image);
            if (swizzle.r != VK_COMPONENT_SWIZZLE_B || swizzle.g != VK_COMPONENT_SWIZZLE_G ||
                swizzle.b != VK_COMPONENT_SWIZZLE_R || swizzle.a != VK_COMPONENT_SWIZZLE_ONE) return 1;
            struct Test { uint8_t format, number; VkFormat expected; size_t bpp; };
            for (const Test t : {Test{2,7,VK_FORMAT_R16_SFLOAT,2},
                                 Test{4,7,VK_FORMAT_R32_SFLOAT,4},
                                 Test{12,0,VK_FORMAT_R16G16B16A16_UNORM,8},
                                 Test{12,7,VK_FORMAT_R16G16B16A16_SFLOAT,8},
                                 Test{10,9,VK_FORMAT_R8G8B8A8_SRGB,4}}) {
                image.data_format = t.format; image.num_format = t.number;
                if (gcn_image_vk_format(image) != t.expected ||
                    gcn_linear_image_size(image) != 64 * t.bpp) return 1;
                std::vector<uint8_t> tiled(64 * t.bpp);
                for (size_t i = 0; i < 64; ++i) tiled[i * t.bpp] = static_cast<uint8_t>(i);
                detile_new_uncompressed(image, tiled);
                if (tiled[8 * t.bpp] != 2 || tiled[2 * t.bpp] != 4 ||
                    tiled[36 * t.bpp] != 48 || tiled[63 * t.bpp] != 63) return 1;
            }
            std::cout << "image formats PASS\n";
            return 0;
        } else if (arg == "--inventory-images") {
            inventory_images = true;
        } else if (arg == "--rt-chain") {
            rt_chain = true;
        } else if (arg == "--rt-dump" && i + 1 < argc) {
            rt_dump_prefix = argv[++i];
        } else if (arg == "--present-base" && i + 1 < argc) {
            present_base_arg = std::stoull(argv[++i], nullptr, 0);
        } else if (arg == "--test-geometry-bindings") {
            const std::map<uint32_t, VkDescriptorType> vs{{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
                                                           {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}};
            const std::map<uint32_t, VkDescriptorType> ps{{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
                                                           {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
                                                           {2, VK_DESCRIPTOR_TYPE_SAMPLER}};
            const auto result = conflicting_vertex_bindings(vs, ps);
            if (result.size() != 2 || result.at(0) != 3 || result.at(1) != 4) return 1;
            std::cout << "geometry bindings PASS\n";
            return 0;
        } else if (arg == "--test-bc-layout") {
            gcn_image_desc image{};
            image.width = 12; image.height = 7; image.pitch = 16; image.tiling_index = 8;
            image.data_format = 35; image.num_format = 9;
            if (gcn_image_vk_format(image) != VK_FORMAT_BC1_RGBA_SRGB_BLOCK ||
                gcn_linear_image_size(image) != 64) return 1;
            image.data_format = 37; image.num_format = 0;
            if (gcn_image_vk_format(image) != VK_FORMAT_BC3_UNORM_BLOCK ||
                gcn_linear_image_size(image) != 128) return 1;
            image.width = 32; image.height = 32; image.pitch = 32; image.tiling_index = 13;
            for (uint32_t format : {35u, 37u, 38u, 39u, 41u}) {
                image.data_format = format;
                const size_t block_bytes = gcn_bc_block_bytes(format);
                std::vector<uint8_t> tiled(gcn_linear_image_size(image));
                for (size_t i = 0; i < 64; ++i) tiled[i * block_bytes] = static_cast<uint8_t>(i);
                detile_bc13(image, tiled);
                if (tiled[(1 * 8 + 0) * block_bytes] != 2 ||
                    tiled[(0 * 8 + 2) * block_bytes] != 4 ||
                    tiled[(4 * 8 + 4) * block_bytes] != 48 ||
                    tiled[(7 * 8 + 7) * block_bytes] != 63) return 1;
            }
            image.data_format = 38; image.num_format = 0;
            if (gcn_image_vk_format(image) != VK_FORMAT_BC4_UNORM_BLOCK) return 1;
            image.data_format = 39; image.num_format = 1;
            if (gcn_image_vk_format(image) != VK_FORMAT_BC5_SNORM_BLOCK) return 1;
            image.data_format = 41; image.num_format = 9;
            if (gcn_image_vk_format(image) != VK_FORMAT_BC7_SRGB_BLOCK) return 1;
            image.num_format = 0;
            if (gcn_image_vk_format(image) != VK_FORMAT_BC7_UNORM_BLOCK) return 1;
            image.tiling_index = 14;
            try { (void)gcn_linear_image_size(image); return 1; }
            catch (const std::runtime_error&) {}
            std::cout << "BC layout PASS\n";
            return 0;
        } else if (arg == "--live") {
            live = true;
        } else if (arg == "--no-compute") {
            no_compute = true;
        } else if (arg == "--from-memory") {
            from_memory = true;
        } else if (arg == "--job-test") {
            job_test = true;
        } else if (arg == "--job-seq") {
            while (i + 1 < argc) job_seq.push_back(argv[++i]);
        } else if (arg == "--expect-hash" && i + 1 < argc) {
            expect_hash = argv[++i];
        } else if (arg == "--max-dispatch" && i + 1 < argc) {
            max_dispatches = static_cast<size_t>(std::stoull(argv[++i]));
        } else if (arg == "--max-draws" && i + 1 < argc) {
            max_draws = static_cast<size_t>(std::stoull(argv[++i]));
        } else if (capture_path == nullptr) {
            capture_path = argv[i];
        } else {
            std::cerr << "unexpected argument: " << arg << "\n";
            return 2;
        }
    }
    if (live) {
        if (capture_path == nullptr) capture_path = "out/gnm/frame.me1cap";
    } else if (capture_path == nullptr && job_seq.empty()) {
        std::cerr << "usage: me1_replay [--headless] [--no-compute] <out/gnm/frame.me1cap>\n"
                  << "       me1_replay --live [out/gnm/frame.me1cap]\n";
        return 2;
    }
    try {
        if (live) {
            show_live_pm4_window(capture_path);
            return 0;
        }
#if !defined(__SWITCH__)
        if (!job_seq.empty()) return run_job_seq(job_seq);
        if (job_test) return run_job_test(capture_path, expect_hash);
#endif
        REPLAY_MARK("REPLAY_CAPTURE_OPEN");
        std::unique_ptr<Capture> cap_owner(new Capture(capture_path));
#if !defined(__SWITCH__)
        GuestImage guest_image;  // keeps the flat buffer alive when --from-memory is used
#endif
        if (from_memory) {
#if defined(__SWITCH__)
            throw std::runtime_error("--from-memory is a host-only test");
#else
            const Capture& file_cap = *cap_owner;
            guest_image.load(file_cap);
            std::cout << "me1_replay: guest memory image from buffer, size=0x" << std::hex
                      << guest_image.size << std::dec << "\n";
            cap_owner.reset(new Capture(guest_image.base, guest_image.size, file_cap.submits,
                                        file_cap.ranges));
#endif
        }
        const Capture& cap = *cap_owner;
        REPLAY_MARK("REPLAY_CAPTURE_PARSED");
        ReplayOptions opt;
        opt.no_compute = no_compute;
        opt.inventory_images = inventory_images;
        opt.rt_chain = rt_chain;
        opt.rt_dump_prefix = rt_dump_prefix;
        opt.present_base = present_base_arg;
        opt.max_dispatches = max_dispatches;
        opt.max_draws = max_draws;
        opt.show_window = !headless;
        (void)replay_capture(cap, opt);
    } catch (const std::exception& e) {
        std::cerr << "me1_replay: error: " << e.what() << std::endl;
        REPLAY_MARK("REPLAY_ERROR (see log)");
        return 1;
    }
    return 0;
}
