// Offline Vulkan headless replay of UE3S v2 static scene capture (Normandy).
// Reads ue3-scene-v2.bin produced by runtime/switch/source/ue3_scene_snapshot.c,
// uploads deduplicated IB/VB0 blobs to real VkBuffers, renders static draws
// (vb0_stride == 12, ib_fmt == 0) into 1280x720 R8G8B8A8_UNORM + D32_SFLOAT,
// and writes normandy_shaded.ppm and normandy_depth.ppm.

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr uint32_t kSnapMagic = 0x53334555u; // "UE3S" LE
constexpr uint32_t kSnapVersion = 2u;
constexpr uint32_t kWidth = 1280u;
constexpr uint32_t kHeight = 720u;
constexpr float kPi = 3.14159265358979323846f;

#pragma pack(push, 1)
struct Ue3VbDesc {
    uint64_t addr;
    uint32_t size;
    uint32_t stride;
};

struct Ue3SnapV2Header {
    uint32_t magic;
    uint32_t version;
    uint32_t header_size;
    uint32_t record_size;
    uint64_t start_call;
    uint32_t record_count;
    uint32_t blob_count;
    uint64_t capture_ticks;
    uint64_t cntfrq_hz;
    uint64_t records_offset;
    uint64_t blobs_table_off;
    uint64_t blobs_data_off;
    uint64_t blobs_data_bytes;
    uint64_t ctx_offset;
    uint32_t ctx_bytes;
    uint32_t dcb_bytes;
    uint64_t dcb_offset;
    uint64_t ctx_guest_addr;
    uint64_t dcb_guest_addr;
    uint64_t dcb_begin_guest;
};

struct Ue3SnapV2Record {
    uint64_t call_idx;
    uint64_t ticks;
    uint64_t rdi_ptr;
    uint64_t rsi_ptr;
    uint64_t caller_ret0;
    uint64_t caller_ret1;
    uint64_t caller_ret2;
    uint64_t rt0_ptr;
    uint64_t ds_ptr;
    uint64_t ib_rhi;
    uint64_t dcb_begin;
    uint32_t cmdptr_dw;
    uint32_t delta_pm4_dw;
    uint64_t ib_addr;
    uint32_t ib_fmt;
    uint32_t vf_num_streams;
    uint64_t vf_ptr;
    uint64_t valid_flags;
    Ue3VbDesc vb[4];
    uint64_t rsi_raw[32];
};

struct Ue3BlobDesc {
    uint64_t guest_addr;
    uint64_t file_off;
    uint32_t size_bytes;
    uint32_t kind;   // bit0 = IB, bit1 = VB0
    uint32_t stride;
    uint32_t ref_count;
};
#pragma pack(pop)

static_assert(sizeof(Ue3SnapV2Header) == 128, "Header size mismatch");
static_assert(sizeof(Ue3SnapV2Record) == 448, "Record size mismatch");
static_assert(sizeof(Ue3BlobDesc) == 32, "Blob desc size mismatch");

struct Vec3 {
    float x, y, z;
};

struct Mat4 {
    float m[16]; // column-major: col c, row r => m[c * 4 + r]
};

struct CameraUBO {
    Mat4 viewProj;
};

struct DrawPush {
    float localToWorld[16];
    float params[4];
};

static_assert(sizeof(DrawPush) == 80, "Push constant size must be <= 128");

struct ValidDraw {
    uint32_t rec_idx;
    uint32_t ib_blob_idx;
    uint32_t vb_blob_idx;
    uint32_t first_index;
    uint32_t num_primitives;
    uint32_t min_vtx;
    uint32_t max_vtx;
    uint64_t rt0_ptr;
    uint64_t caller_ret0;
    bool is_depth_prepass;
    float local_to_world[16];
};

struct GpuBuffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
};

void vkCheck(VkResult res, const char* what) {
    if (res != VK_SUCCESS) {
        std::cerr << "Vulkan error (" << res << ") at: " << what << "\n";
        std::exit(1);
    }
}

Vec3 sub3(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot3(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross3(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 normalize3(Vec3 v) {
    float l = std::sqrt(dot3(v, v));
    return (l > 1e-8f) ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0.0f, 1.0f, 0.0f};
}

Mat4 mulMat4(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) {
                s += a.m[k * 4 + row] * b.m[c * 4 + k];
            }
            r.m[c * 4 + row] = s;
        }
    }
    return r;
}

Mat4 lookAtRH(Vec3 eye, Vec3 target, Vec3 up) {
    Vec3 f = normalize3(sub3(target, eye));
    Vec3 s = normalize3(cross3(f, up));
    Vec3 u = cross3(s, f);
    Mat4 v{};
    v.m[0] = s.x;  v.m[4] = s.y;  v.m[8]  = s.z;  v.m[12] = -dot3(s, eye);
    v.m[1] = u.x;  v.m[5] = u.y;  v.m[9]  = u.z;  v.m[13] = -dot3(u, eye);
    v.m[2] = -f.x; v.m[6] = -f.y; v.m[10] = -f.z; v.m[14] = dot3(f, eye);
    v.m[3] = 0.0f; v.m[7] = 0.0f; v.m[11] = 0.0f; v.m[15] = 1.0f;
    return v;
}

Mat4 perspectiveVulkanRH(float fovYDeg, float aspect, float zNear, float zFar) {
    float t = 1.0f / std::tan(fovYDeg * 0.5f * kPi / 180.0f);
    Mat4 p{};
    p.m[0] = t / aspect;
    p.m[5] = -t; // Vulkan clip-space Y flip
    p.m[10] = -zFar / (zFar - zNear);
    p.m[11] = -1.0f;
    p.m[14] = -(zFar * zNear) / (zFar - zNear);
    return p;
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    std::streamsize sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

bool parseCsvFloats(const std::string& s, std::vector<float>& out) {
    out.clear();
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        if (tok.empty()) continue;
        try {
            out.push_back(std::stof(tok));
        } catch (...) {
            return false;
        }
    }
    return !out.empty();
}

// Inspects raw bytes (ctx or dcb) for a plausible 4x4 float ViewProjection
// transforming the Normandy CIC median point into NDC [-1.2, 1.2]^2 x [0, 1].
bool scanForViewProj(const uint8_t* buf, size_t len, Vec3 refPt, Mat4& outVp) {
    if (!buf || len < 64) return false;
    for (size_t off = 0; off + 64 <= len; off += 4) {
        float m[16];
        std::memcpy(m, buf + off, 64);
        bool ok = true;
        int nonzero = 0;
        for (int i = 0; i < 16; ++i) {
            if (!std::isfinite(m[i]) || std::fabs(m[i]) > 1e6f) {
                ok = false;
                break;
            }
            if (m[i] != 0.0f) {
                if (std::fabs(m[i]) < 1e-6f) {
                    ok = false;
                    break;
                }
                ++nonzero;
            }
        }
        if (!ok || nonzero < 8) continue;
        float max3x3 = 0.0f;
        for (int idx : {0, 1, 2, 4, 5, 6, 8, 9, 10}) {
            max3x3 = std::max(max3x3, std::fabs(m[idx]));
        }
        if (max3x3 > 20.0f || std::fabs(m[0]) < 1e-4f || std::fabs(m[5]) < 1e-4f ||
            std::fabs(m[10]) < 1e-4f) {
            continue;
        }
        for (int mode = 0; mode < 2; ++mode) {
            float c[4];
            for (int k = 0; k < 4; ++k) {
                if (mode == 0) {
                    c[k] = refPt.x * m[0 + k] + refPt.y * m[4 + k] + refPt.z * m[8 + k] + m[12 + k];
                } else {
                    c[k] = m[k * 4 + 0] * refPt.x + m[k * 4 + 1] * refPt.y +
                           m[k * 4 + 2] * refPt.z + m[k * 4 + 3];
                }
            }
            if (c[3] > 10.0f && c[3] < 50000.0f) {
                float nx = c[0] / c[3];
                float ny = c[1] / c[3];
                float nz = c[2] / c[3];
                if (std::fabs(nx) < 1.2f && std::fabs(ny) < 1.2f && nz > 0.0f && nz < 1.0f) {
                    if (mode == 0) {
                        std::memcpy(outVp.m, m, 64);
                    } else {
                        for (int r = 0; r < 4; ++r)
                            for (int col = 0; col < 4; ++col)
                                outVp.m[col * 4 + r] = m[r * 4 + col];
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

uint32_t findMemoryType(VkPhysicalDevice phys, uint32_t typeBits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && ((mp.memoryTypes[i].propertyFlags & props) == props)) {
            return i;
        }
    }
    std::cerr << "Failed to find suitable Vulkan memory type\n";
    std::exit(1);
}

GpuBuffer createBuffer(VkPhysicalDevice phys, VkDevice dev, VkDeviceSize size,
                       VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                       const void* initialData = nullptr) {
    GpuBuffer gb{};
    gb.size = size;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vkCheck(vkCreateBuffer(dev, &bci, nullptr, &gb.buf), "vkCreateBuffer");

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(dev, gb.buf, &req);

    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(phys, req.memoryTypeBits, props);
    vkCheck(vkAllocateMemory(dev, &mai, nullptr, &gb.mem), "vkAllocateMemory(buffer)");
    vkCheck(vkBindBufferMemory(dev, gb.buf, gb.mem, 0), "vkBindBufferMemory");

    if (initialData && size > 0) {
        void* mapped = nullptr;
        vkCheck(vkMapMemory(dev, gb.mem, 0, size, 0, &mapped), "vkMapMemory");
        std::memcpy(mapped, initialData, static_cast<size_t>(size));
        vkUnmapMemory(dev, gb.mem);
    }
    return gb;
}

void destroyBuffer(VkDevice dev, GpuBuffer& gb) {
    if (gb.buf) vkDestroyBuffer(dev, gb.buf, nullptr);
    if (gb.mem) vkFreeMemory(dev, gb.mem, nullptr);
    gb = {};
}

VkShaderModule createShaderModule(VkDevice dev, const std::string& path) {
    std::vector<uint8_t> code;
    if (!readFileBytes(path, code) || (code.size() % 4) != 0) {
        std::cerr << "Failed to load SPIR-V shader: " << path << "\n";
        std::exit(1);
    }
    VkShaderModuleCreateInfo sci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    sci.codeSize = code.size();
    sci.pCode = reinterpret_cast<const uint32_t*>(code.data());
    VkShaderModule mod = VK_NULL_HANDLE;
    vkCheck(vkCreateShaderModule(dev, &sci, nullptr, &mod), "vkCreateShaderModule");
    return mod;
}

void writePpm(const std::string& path, uint32_t w, uint32_t h, const std::vector<uint8_t>& rgb) {
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        std::cerr << "Failed to open output PPM: " << path << "\n";
        std::exit(1);
    }
    f << "P6\n" << w << " " << h << "\n255\n";
    f.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
}

} // namespace

int main(int argc, char** argv) {
    std::string inputPath;
    std::string outDir = ".";
    std::string shaderDir;
    std::string passFilter = "all"; // all | depth | base
    bool enableValidation = true;
    bool hasCustomVp = false;
    Mat4 customVp{};
    bool hasCustomEye = false;
    Vec3 customEye{0, 0, 0};
    bool hasCustomTarget = false;
    Vec3 customTarget{0, 0, 0};

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--input" || arg == "-i") && i + 1 < argc) {
            inputPath = argv[++i];
        } else if ((arg == "--outdir" || arg == "-o") && i + 1 < argc) {
            outDir = argv[++i];
        } else if (arg == "--shader-dir" && i + 1 < argc) {
            shaderDir = argv[++i];
        } else if (arg == "--pass" && i + 1 < argc) {
            passFilter = argv[++i];
        } else if (arg == "--no-validation") {
            enableValidation = false;
        } else if (arg == "--viewproj" && i + 1 < argc) {
            std::vector<float> vals;
            if (!parseCsvFloats(argv[++i], vals) || vals.size() != 16) {
                std::cerr << "--viewproj requires 16 comma-separated floats\n";
                return 1;
            }
            std::memcpy(customVp.m, vals.data(), 64);
            hasCustomVp = true;
        } else if (arg == "--eye" && i + 1 < argc) {
            std::vector<float> vals;
            if (!parseCsvFloats(argv[++i], vals) || vals.size() != 3) {
                std::cerr << "--eye requires 3 comma-separated floats\n";
                return 1;
            }
            customEye = {vals[0], vals[1], vals[2]};
            hasCustomEye = true;
        } else if (arg == "--target" && i + 1 < argc) {
            std::vector<float> vals;
            if (!parseCsvFloats(argv[++i], vals) || vals.size() != 3) {
                std::cerr << "--target requires 3 comma-separated floats\n";
                return 1;
            }
            customTarget = {vals[0], vals[1], vals[2]};
            hasCustomTarget = true;
        } else if (inputPath.empty() && arg[0] != '-') {
            inputPath = arg;
        }
    }

    if (inputPath.empty()) {
        std::cerr << "Usage: ue3_scene_vk_replay <ue3-scene-v2.bin> [--outdir DIR] "
                     "[--shader-dir DIR] [--pass all|depth|base] [--viewproj 16floats] "
                     "[--eye x,y,z] [--target x,y,z] [--no-validation]\n";
        return 1;
    }
    if (shaderDir.empty()) {
        shaderDir = std::filesystem::path(argv[0]).parent_path().string();
        if (shaderDir.empty()) shaderDir = ".";
    }
    std::filesystem::create_directories(outDir);

    // 1. Load ue3-scene-v2.bin
    std::vector<uint8_t> bin;
    if (!readFileBytes(inputPath, bin) || bin.size() < sizeof(Ue3SnapV2Header)) {
        std::cerr << "Failed to read snapshot: " << inputPath << "\n";
        return 1;
    }
    Ue3SnapV2Header hdr{};
    std::memcpy(&hdr, bin.data(), sizeof(hdr));
    if (hdr.magic != kSnapMagic || hdr.version != kSnapVersion) {
        std::cerr << "Invalid UE3S v2 header\n";
        return 1;
    }

    const auto* records = reinterpret_cast<const Ue3SnapV2Record*>(bin.data() + hdr.records_offset);
    const auto* blobs = reinterpret_cast<const Ue3BlobDesc*>(bin.data() + hdr.blobs_table_off);

    std::unordered_map<uint64_t, uint32_t> ibBlobMap;
    std::unordered_map<uint64_t, uint32_t> vbBlobMap;
    for (uint32_t i = 0; i < hdr.blob_count; ++i) {
        if (blobs[i].file_off + blobs[i].size_bytes > bin.size()) continue;
        if (blobs[i].kind & 1u) ibBlobMap[blobs[i].guest_addr] = i;
        if (blobs[i].kind & 2u) vbBlobMap[blobs[i].guest_addr] = i;
    }

    // 2. Filter and validate static draws (stride == 12, ib_fmt == 0)
    std::vector<ValidDraw> draws;
    draws.reserve(hdr.record_count);
    uint32_t totalStatic = 0;
    uint32_t skippedMissingBlob = 0;
    uint32_t skippedBadRange = 0;
    uint32_t depthPrepassCount = 0;
    uint32_t basePassCount = 0;
    uint32_t otherPassCount = 0;
    std::map<uint64_t, uint32_t> rtCounts;

    std::vector<float> cicX, cicY, cicZ;
    cicX.reserve(hdr.record_count);
    cicY.reserve(hdr.record_count);
    cicZ.reserve(hdr.record_count);

    for (uint32_t i = 0; i < hdr.record_count; ++i) {
        const auto& r = records[i];
        if (r.vb[0].stride != 12u || r.ib_fmt != 0u) continue;
        ++totalStatic;

        const uint8_t* rsi = reinterpret_cast<const uint8_t*>(r.rsi_raw);
        uint32_t firstIdx = 0, nprim = 0, minVtx = 0, maxVtx = 0;
        std::memcpy(&firstIdx, rsi + 0xd0, 4);
        std::memcpy(&nprim, rsi + 0xd4, 4);
        std::memcpy(&minVtx, rsi + 0xd8, 4);
        std::memcpy(&maxVtx, rsi + 0xdc, 4);
        if (nprim == 0u || nprim > 500000u) {
            ++skippedBadRange;
            continue;
        }

        auto itIb = ibBlobMap.find(r.ib_addr);
        auto itVb = vbBlobMap.find(r.vb[0].addr);
        if (itIb == ibBlobMap.end() || itVb == vbBlobMap.end()) {
            ++skippedMissingBlob;
            continue;
        }

        const auto& ibDesc = blobs[itIb->second];
        const auto& vbDesc = blobs[itVb->second];
        uint64_t idxBytesNeeded = (static_cast<uint64_t>(firstIdx) + static_cast<uint64_t>(nprim) * 3ull) * 2ull;
        uint32_t vbVertexCount = vbDesc.size_bytes / 12u;
        if (idxBytesNeeded > ibDesc.size_bytes || maxVtx >= vbVertexCount || minVtx > maxVtx) {
            ++skippedBadRange;
            continue;
        }

        // Verify all indices lie within [minVtx, maxVtx] and VB0 bounds
        const uint16_t* idxPtr = reinterpret_cast<const uint16_t*>(bin.data() + ibDesc.file_off) + firstIdx;
        bool idxOk = true;
        uint32_t idxCount = nprim * 3u;
        for (uint32_t k = 0; k < idxCount; ++k) {
            if (idxPtr[k] < minVtx || idxPtr[k] > maxVtx || idxPtr[k] >= vbVertexCount) {
                idxOk = false;
                break;
            }
        }
        if (!idxOk) {
            ++skippedBadRange;
            continue;
        }

        float l2w[16];
        std::memcpy(l2w, rsi + 0x50, 64);
        bool matOk = true;
        for (int k = 0; k < 16; ++k) {
            if (!std::isfinite(l2w[k])) {
                matOk = false;
                break;
            }
        }
        if (!matOk) {
            ++skippedBadRange;
            continue;
        }

        // Classify Depth Pre-Pass vs BasePass (supports both documented and live heap rt0 pointers)
        bool isDepth = (r.rt0_ptr == 0x2d465e00ull || r.rt0_ptr == 0x179a7b80ull ||
                        r.caller_ret0 == 0x123ee70ull);
        bool isBase = (r.rt0_ptr == 0x2ed26da0ull || r.rt0_ptr == 0x2ed31260ull);
        if (isDepth) ++depthPrepassCount;
        else if (isBase) ++basePassCount;
        else ++otherPassCount;
        rtCounts[r.rt0_ptr]++;

        if (passFilter == "depth" && !isDepth) continue;
        if (passFilter == "base" && !isBase) continue;

        ValidDraw d{};
        d.rec_idx = i;
        d.ib_blob_idx = itIb->second;
        d.vb_blob_idx = itVb->second;
        d.first_index = firstIdx;
        d.num_primitives = nprim;
        d.min_vtx = minVtx;
        d.max_vtx = maxVtx;
        d.rt0_ptr = r.rt0_ptr;
        d.caller_ret0 = r.caller_ret0;
        d.is_depth_prepass = isDepth;
        std::memcpy(d.local_to_world, l2w, 64);
        draws.push_back(d);

        // Collect in-cluster CIC positions (exclude skybox/outliers > 50,000 units)
        if (std::fabs(l2w[12]) < 50000.0f && std::fabs(l2w[13]) < 50000.0f &&
            std::fabs(l2w[14]) < 50000.0f) {
            cicX.push_back(l2w[12]);
            cicY.push_back(l2w[13]);
            cicZ.push_back(l2w[14]);
        }
    }

    // 3. Compute CIC cluster median & percentiles, and inspect ctx/dcb for ViewProj
    Vec3 cicMed{-5168.0f, 12788.0f, -36082.0f};
    Vec3 cicP10{-5500.0f, 11150.0f, -36250.0f};
    Vec3 cicP90{-4827.0f, 14965.0f, -35955.0f};
    if (!cicX.empty()) {
        std::sort(cicX.begin(), cicX.end());
        std::sort(cicY.begin(), cicY.end());
        std::sort(cicZ.begin(), cicZ.end());
        size_t n = cicX.size();
        cicMed = {cicX[n / 2], cicY[n / 2], cicZ[n / 2]};
        cicP10 = {cicX[n / 10], cicY[n / 10], cicZ[n / 10]};
        cicP90 = {cicX[(9 * n) / 10], cicY[(9 * n) / 10], cicZ[(9 * n) / 10]};
    }

    Mat4 foundVp{};
    bool vpInCtx = (hdr.ctx_bytes >= 64 && hdr.ctx_offset + hdr.ctx_bytes <= bin.size()) &&
                   scanForViewProj(bin.data() + hdr.ctx_offset, hdr.ctx_bytes, cicMed, foundVp);
    bool vpInDcb = (!vpInCtx && hdr.dcb_bytes >= 64 && hdr.dcb_offset + hdr.dcb_bytes <= bin.size()) &&
                   scanForViewProj(bin.data() + hdr.dcb_offset, hdr.dcb_bytes, cicMed, foundVp);

    Mat4 viewProj{};
    std::string cameraMode;
    Vec3 eye = hasCustomEye
                   ? customEye
                   : Vec3{cicMed.x,
                          cicP10.y + 0.12f * (cicP90.y - cicP10.y),
                          cicMed.z + 0.25f * (cicP90.z - cicP10.z)};
    Vec3 target = hasCustomTarget
                      ? customTarget
                      : Vec3{cicMed.x, cicP90.y, cicMed.z};

    if (hasCustomVp) {
        viewProj = customVp;
        cameraMode = "custom_viewproj";
    } else if (vpInCtx) {
        viewProj = foundVp;
        cameraMode = "ctx_viewproj";
    } else if (vpInDcb) {
        viewProj = foundVp;
        cameraMode = "dcb_viewproj";
    } else {
        Mat4 view = lookAtRH(eye, target, {0.0f, 0.0f, 1.0f});
        Mat4 proj = perspectiveVulkanRH(65.0f, static_cast<float>(kWidth) / static_cast<float>(kHeight),
                                        10.0f, 25000.0f);
        viewProj = mulMat4(proj, view);
        cameraMode = "auto_cic_perspective";
    }

    // 4. Initialize headless Vulkan
    VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.pApplicationName = "ue3_scene_vk_replay";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "me1_native_pass";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    std::vector<const char*> enabledLayers;
    if (enableValidation) {
        uint32_t layerCount = 0;
        vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
        std::vector<VkLayerProperties> avail(layerCount);
        vkEnumerateInstanceLayerProperties(&layerCount, avail.data());
        for (const auto& lp : avail) {
            if (std::strcmp(lp.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                enabledLayers.push_back("VK_LAYER_KHRONOS_validation");
                break;
            }
        }
    }

    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &appInfo;
    ici.enabledLayerCount = static_cast<uint32_t>(enabledLayers.size());
    ici.ppEnabledLayerNames = enabledLayers.empty() ? nullptr : enabledLayers.data();
    VkInstance instance = VK_NULL_HANDLE;
    vkCheck(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance");

    uint32_t gpuCount = 0;
    vkCheck(vkEnumeratePhysicalDevices(instance, &gpuCount, nullptr), "vkEnumeratePhysicalDevices");
    if (gpuCount == 0) {
        std::cerr << "No Vulkan physical devices found\n";
        return 1;
    }
    std::vector<VkPhysicalDevice> gpus(gpuCount);
    vkCheck(vkEnumeratePhysicalDevices(instance, &gpuCount, gpus.data()), "vkEnumeratePhysicalDevices(list)");

    VkPhysicalDevice phys = gpus[0];
    VkPhysicalDeviceProperties physProps{};
    uint32_t gfxQueueFamily = UINT32_MAX;
    for (auto g : gpus) {
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(g, &p);
        uint32_t qCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(g, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qProps(qCount);
        vkGetPhysicalDeviceQueueFamilyProperties(g, &qCount, qProps.data());
        for (uint32_t q = 0; q < qCount; ++q) {
            if (qProps[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                if (gfxQueueFamily == UINT32_MAX ||
                    p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                    phys = g;
                    physProps = p;
                    gfxQueueFamily = q;
                }
                break;
            }
        }
    }
    if (gfxQueueFamily == UINT32_MAX) {
        std::cerr << "No graphics queue family found\n";
        return 1;
    }

    float queuePrio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = gfxQueueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &queuePrio;

    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    VkDevice dev = VK_NULL_HANDLE;
    vkCheck(vkCreateDevice(phys, &dci, nullptr, &dev), "vkCreateDevice");

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(dev, gfxQueueFamily, 0, &queue);

    // 5. Upload deduplicated IB/VB0 blobs to VkBuffers
    std::vector<GpuBuffer> blobBuffers(hdr.blob_count);
    uint32_t uploadedBlobs = 0;
    for (uint32_t i = 0; i < hdr.blob_count; ++i) {
        const auto& b = blobs[i];
        if (b.size_bytes == 0 || b.file_off + b.size_bytes > bin.size()) continue;
        VkBufferUsageFlags usage = 0;
        if (b.kind & 1u) usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        if (b.kind & 2u) usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        if (usage == 0) continue;
        blobBuffers[i] = createBuffer(
            phys, dev, b.size_bytes, usage,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            bin.data() + b.file_off);
        ++uploadedBlobs;
    }

    // 6. Camera UBO + descriptor set
    CameraUBO uboData{viewProj};
    GpuBuffer uboBuf = createBuffer(
        phys, dev, sizeof(CameraUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &uboData);

    VkDescriptorSetLayoutBinding uboBinding{};
    uboBinding.binding = 0;
    uboBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboBinding.descriptorCount = 1;
    uboBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 1;
    dslci.pBindings = &uboBinding;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    vkCheck(vkCreateDescriptorSetLayout(dev, &dslci, nullptr, &dsl), "vkCreateDescriptorSetLayout");

    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 1;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &poolSize;
    VkDescriptorPool dpool = VK_NULL_HANDLE;
    vkCheck(vkCreateDescriptorPool(dev, &dpci, nullptr, &dpool), "vkCreateDescriptorPool");

    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = dpool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &dsl;
    VkDescriptorSet dset = VK_NULL_HANDLE;
    vkCheck(vkAllocateDescriptorSets(dev, &dsai, &dset), "vkAllocateDescriptorSets");

    VkDescriptorBufferInfo dbi{uboBuf.buf, 0, sizeof(CameraUBO)};
    VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wds.dstSet = dset;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    wds.pBufferInfo = &dbi;
    vkUpdateDescriptorSets(dev, 1, &wds, 0, nullptr);

    // 7. Create offscreen Color (R8G8B8A8_UNORM) and Depth (D32_SFLOAT) images
    auto makeImage = [&](VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                         VkImage& img, VkDeviceMemory& mem, VkImageView& view) {
        VkImageCreateInfo imgCi{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imgCi.imageType = VK_IMAGE_TYPE_2D;
        imgCi.format = fmt;
        imgCi.extent = {kWidth, kHeight, 1};
        imgCi.mipLevels = 1;
        imgCi.arrayLayers = 1;
        imgCi.samples = VK_SAMPLE_COUNT_1_BIT;
        imgCi.tiling = VK_IMAGE_TILING_OPTIMAL;
        imgCi.usage = usage;
        imgCi.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        vkCheck(vkCreateImage(dev, &imgCi, nullptr, &img), "vkCreateImage");

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(dev, img, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = findMemoryType(phys, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkCheck(vkAllocateMemory(dev, &mai, nullptr, &mem), "vkAllocateMemory(image)");
        vkCheck(vkBindImageMemory(dev, img, mem, 0), "vkBindImageMemory");

        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = fmt;
        vci.subresourceRange = {aspect, 0, 1, 0, 1};
        vkCheck(vkCreateImageView(dev, &vci, nullptr, &view), "vkCreateImageView");
    };

    VkImage colorImg = VK_NULL_HANDLE, depthImg = VK_NULL_HANDLE;
    VkDeviceMemory colorMem = VK_NULL_HANDLE, depthMem = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE, depthView = VK_NULL_HANDLE;
    makeImage(VK_FORMAT_R8G8B8A8_UNORM,
              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
              VK_IMAGE_ASPECT_COLOR_BIT, colorImg, colorMem, colorView);
    makeImage(VK_FORMAT_D32_SFLOAT,
              VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
              VK_IMAGE_ASPECT_DEPTH_BIT, depthImg, depthMem, depthView);

    // 8. RenderPass & Framebuffer
    VkAttachmentDescription atts[2]{};
    atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

    atts[1].format = VK_FORMAT_D32_SFLOAT;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[1].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    subpass.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency dep{};
    dep.srcSubpass = 0;
    dep.dstSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 2;
    rpci.pAttachments = atts;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    vkCheck(vkCreateRenderPass(dev, &rpci, nullptr, &renderPass), "vkCreateRenderPass");

    VkImageView fbViews[2] = {colorView, depthView};
    VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbci.renderPass = renderPass;
    fbci.attachmentCount = 2;
    fbci.pAttachments = fbViews;
    fbci.width = kWidth;
    fbci.height = kHeight;
    fbci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    vkCheck(vkCreateFramebuffer(dev, &fbci, nullptr, &fb), "vkCreateFramebuffer");

    // 9. Graphics pipeline
    VkShaderModule vertMod = createShaderModule(dev, shaderDir + "/ue3_scene_vk_replay.vert.spv");
    VkShaderModule fragMod = createShaderModule(dev, shaderDir + "/ue3_scene_vk_replay.frag.spv");

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertMod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragMod;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vBind{0, 12, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription vAttr{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vBind;
    vi.vertexAttributeDescriptionCount = 1;
    vi.pVertexAttributeDescriptions = &vAttr;

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {kWidth, kHeight}};
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1;
    vps.pViewports = &vp;
    vps.scissorCount = 1;
    vps.pScissors = &scissor;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;

    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pcr.offset = 0;
    pcr.size = sizeof(DrawPush);

    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &dsl;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    vkCheck(vkCreatePipelineLayout(dev, &plci, nullptr, &pipeLayout), "vkCreatePipelineLayout");

    VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vps;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = &ds;
    gpci.pColorBlendState = &cb;
    gpci.layout = pipeLayout;
    gpci.renderPass = renderPass;
    gpci.subpass = 0;
    VkPipeline pipeline = VK_NULL_HANDLE;
    vkCheck(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline),
            "vkCreateGraphicsPipelines");

    // 10. Readback staging buffers
    VkDeviceSize colorBytes = static_cast<VkDeviceSize>(kWidth) * kHeight * 4u;
    VkDeviceSize depthBytes = static_cast<VkDeviceSize>(kWidth) * kHeight * 4u;
    GpuBuffer colorReadback = createBuffer(
        phys, dev, colorBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    GpuBuffer depthReadback = createBuffer(
        phys, dev, depthBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    // 11. Command pool & buffer
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.queueFamilyIndex = gfxQueueFamily;
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    vkCheck(vkCreateCommandPool(dev, &cpci, nullptr, &cmdPool), "vkCreateCommandPool");

    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = cmdPool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkCheck(vkAllocateCommandBuffers(dev, &cbai, &cmd), "vkAllocateCommandBuffers");

    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vkBeginCommandBuffer(cmd, &cbbi), "vkBeginCommandBuffer");

    VkClearValue clears[2]{};
    clears[0].color = {{0.04f, 0.05f, 0.07f, 1.0f}};
    clears[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = renderPass;
    rpbi.framebuffer = fb;
    rpbi.renderArea = {{0, 0}, {kWidth, kHeight}};
    rpbi.clearValueCount = 2;
    rpbi.pClearValues = clears;

    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &dset, 0, nullptr);

    uint32_t curVb = UINT32_MAX;
    uint32_t curIb = UINT32_MAX;
    uint64_t trianglesRendered = 0;
    uint32_t drawsRendered = 0;

    for (const auto& d : draws) {
        if (d.vb_blob_idx != curVb) {
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &blobBuffers[d.vb_blob_idx].buf, &off);
            curVb = d.vb_blob_idx;
        }
        if (d.ib_blob_idx != curIb) {
            vkCmdBindIndexBuffer(cmd, blobBuffers[d.ib_blob_idx].buf, 0, VK_INDEX_TYPE_UINT16);
            curIb = d.ib_blob_idx;
        }
        DrawPush push{};
        std::memcpy(push.localToWorld, d.local_to_world, 64);
        push.params[0] = d.is_depth_prepass ? 0.0f : 1.0f;
        vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(DrawPush), &push);
        vkCmdDrawIndexed(cmd, d.num_primitives * 3u, 1, d.first_index, 0, 0);
        trianglesRendered += d.num_primitives;
        ++drawsRendered;
    }

    vkCmdEndRenderPass(cmd);

    VkBufferImageCopy colorCopy{};
    colorCopy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    colorCopy.imageExtent = {kWidth, kHeight, 1};
    vkCmdCopyImageToBuffer(cmd, colorImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           colorReadback.buf, 1, &colorCopy);

    VkBufferImageCopy depthCopy{};
    depthCopy.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    depthCopy.imageExtent = {kWidth, kHeight, 1};
    vkCmdCopyImageToBuffer(cmd, depthImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           depthReadback.buf, 1, &depthCopy);

    vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkCheck(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
    vkCheck(vkQueueWaitIdle(queue), "vkQueueWaitIdle");

    // 12. Readback and write PPMs
    std::vector<uint8_t> rgba(static_cast<size_t>(colorBytes));
    std::vector<float> depth(static_cast<size_t>(kWidth) * kHeight);
    {
        void* p = nullptr;
        vkCheck(vkMapMemory(dev, colorReadback.mem, 0, colorBytes, 0, &p), "map color");
        std::memcpy(rgba.data(), p, rgba.size());
        vkUnmapMemory(dev, colorReadback.mem);

        vkCheck(vkMapMemory(dev, depthReadback.mem, 0, depthBytes, 0, &p), "map depth");
        std::memcpy(depth.data(), p, depthBytes);
        vkUnmapMemory(dev, depthReadback.mem);
    }

    const size_t pixelCount = static_cast<size_t>(kWidth) * kHeight;
    size_t covered = 0;
    float minD = 1.0f, maxD = 0.0f;
    for (size_t i = 0; i < pixelCount; ++i) {
        if (depth[i] < 1.0f) {
            ++covered;
            minD = std::min(minD, depth[i]);
            maxD = std::max(maxD, depth[i]);
        }
    }
    double coveragePct = 100.0 * static_cast<double>(covered) / static_cast<double>(pixelCount);

    std::vector<uint8_t> shadedRgb(pixelCount * 3u);
    std::vector<uint8_t> depthRgb(pixelCount * 3u);
    // Linearize depth for readable contrast: z_lin = (near * far) / (far - d * (far - near))
    constexpr float zNear = 10.0f;
    constexpr float zFar = 25000.0f;
    float minLin = zFar, maxLin = zNear;
    for (size_t i = 0; i < pixelCount; ++i) {
        if (depth[i] < 1.0f) {
            float z = (zNear * zFar) / std::max(1e-4f, zFar - depth[i] * (zFar - zNear));
            minLin = std::min(minLin, z);
            maxLin = std::max(maxLin, z);
        }
    }
    float logMin = std::log(std::max(1.0f, minLin));
    float logMax = std::log(std::max(minLin + 1.0f, maxLin));
    for (size_t i = 0; i < pixelCount; ++i) {
        shadedRgb[i * 3 + 0] = rgba[i * 4 + 0];
        shadedRgb[i * 3 + 1] = rgba[i * 4 + 1];
        shadedRgb[i * 3 + 2] = rgba[i * 4 + 2];

        uint8_t dv = 0;
        if (depth[i] < 1.0f) {
            float z = (zNear * zFar) / std::max(1e-4f, zFar - depth[i] * (zFar - zNear));
            float t = (std::log(std::max(1.0f, z)) - logMin) / std::max(1e-4f, logMax - logMin);
            t = std::clamp(1.0f - t, 0.05f, 1.0f); // brighter = closer
            dv = static_cast<uint8_t>(t * 255.0f);
        }
        depthRgb[i * 3 + 0] = dv;
        depthRgb[i * 3 + 1] = dv;
        depthRgb[i * 3 + 2] = dv;
    }

    std::string shadedPath = outDir + "/normandy_shaded.ppm";
    std::string depthPath = outDir + "/normandy_depth.ppm";
    writePpm(shadedPath, kWidth, kHeight, shadedRgb);
    writePpm(depthPath, kWidth, kHeight, depthRgb);

    std::cout << "=== UE3 Scene Vulkan Replay ===\n";
    std::cout << "device=" << physProps.deviceName
              << " validation=" << (enabledLayers.empty() ? "OFF" : "ON") << "\n";
    std::cout << "records=" << hdr.record_count << " blobs_uploaded=" << uploadedBlobs
              << " static_stride12=" << totalStatic << " skipped_blob=" << skippedMissingBlob
              << " skipped_range=" << skippedBadRange << "\n";
    std::cout << "pass_counts: depth_prepass=" << depthPrepassCount
              << " basepass=" << basePassCount << " other=" << otherPassCount << "\n";
    std::cout << "vp_in_ctx=" << (vpInCtx ? 1 : 0) << " vp_in_dcb=" << (vpInDcb ? 1 : 0)
              << " camera=" << cameraMode << "\n";
    std::cout << "cic_med=(" << cicMed.x << "," << cicMed.y << "," << cicMed.z << ") "
              << "eye=(" << eye.x << "," << eye.y << "," << eye.z << ") "
              << "target=(" << target.x << "," << target.y << "," << target.z << ")\n";
    std::cout << "draws_rendered=" << drawsRendered
              << " triangles_rendered=" << trianglesRendered
              << " covered_pixels=" << covered << "/" << pixelCount
              << " coverage_pct=" << coveragePct << "%\n";
    std::cout << "outputs: " << shadedPath << " , " << depthPath << "\n";

    // Cleanup
    vkDestroyCommandPool(dev, cmdPool, nullptr);
    destroyBuffer(dev, colorReadback);
    destroyBuffer(dev, depthReadback);
    vkDestroyPipeline(dev, pipeline, nullptr);
    vkDestroyPipelineLayout(dev, pipeLayout, nullptr);
    vkDestroyShaderModule(dev, vertMod, nullptr);
    vkDestroyShaderModule(dev, fragMod, nullptr);
    vkDestroyFramebuffer(dev, fb, nullptr);
    vkDestroyRenderPass(dev, renderPass, nullptr);
    vkDestroyImageView(dev, colorView, nullptr);
    vkDestroyImage(dev, colorImg, nullptr);
    vkFreeMemory(dev, colorMem, nullptr);
    vkDestroyImageView(dev, depthView, nullptr);
    vkDestroyImage(dev, depthImg, nullptr);
    vkFreeMemory(dev, depthMem, nullptr);
    vkDestroyDescriptorPool(dev, dpool, nullptr);
    vkDestroyDescriptorSetLayout(dev, dsl, nullptr);
    destroyBuffer(dev, uboBuf);
    for (auto& gb : blobBuffers) destroyBuffer(dev, gb);
    vkDestroyDevice(dev, nullptr);
    vkDestroyInstance(instance, nullptr);
    return 0;
}
