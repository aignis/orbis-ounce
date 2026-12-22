#ifdef __SWITCH__
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/assert.h"
#include "shader_recompiler/frontend/decode.h"
#include "shader_recompiler/frontend/fetch_shader.h"

namespace Shader::Gcn {

/**
 * s_load_dwordx4 s[8:11], s[2:3], 0x00
 * s_load_dwordx4 s[12:15], s[2:3], 0x04
 * s_load_dwordx4 s[16:19], s[2:3], 0x08
 * s_waitcnt     lgkmcnt(0)
 * buffer_load_format_xyzw v[4:7], v0, s[8:11], 0 idxen
 * buffer_load_format_xyz v[8:10], v0, s[12:15], 0 idxen
 * buffer_load_format_xy v[12:13], v0, s[16:19], 0 idxen
 * s_waitcnt     0
 * s_setpc_b64   s[0:1]

 * s_load_dwordx4  s[4:7], s[2:3], 0x0
 * s_waitcnt       lgkmcnt(0)
 * buffer_load_format_xyzw v[4:7], v0, s[4:7], 0 idxen
 * s_load_dwordx4  s[4:7], s[2:3], 0x8
 * s_waitcnt       lgkmcnt(0)
 * buffer_load_format_xyzw v[8:11], v0, s[4:7], 0 idxen
 * s_waitcnt       vmcnt(0) & expcnt(0) & lgkmcnt(0)
 * s_setpc_b64     s[0:1]

 * A normal fetch shader looks like the above, the instructions are generated
 * using input semantics on cpu side. Load instructions can either be separate or interleaved
 * We take the reverse way, extract the original input semantics from these instructions.
 **/

static bool IsTypedBufferLoad(const Gcn::GcnInst& inst) {
    return inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_X ||
           inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_XY ||
           inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_XYZ ||
           inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_XYZW;
}

const u32* GetFetchShaderCode(const Info& info, u32 sgpr_base) {
    if (sgpr_base >= info.user_data.size() || info.user_data.size() - sgpr_base < 2)
        throw std::runtime_error("fetch shader SGPR pair outside user data");
    u64 address{};
    std::memcpy(&address, &info.user_data[sgpr_base], sizeof(address));
    if (!address || (address & 3) || !T8::Mapped(address, sizeof(u32)))
        throw std::runtime_error("fetch shader address is null, unaligned or unmapped");
    return reinterpret_cast<const u32*>(T8::GuestToHost(address, sizeof(u32)));
}

std::optional<FetchShaderData> ParseFetchShader(const Shader::Info& info) {
    if (!info.has_fetch_shader) return std::nullopt;
    // #5112 direct parser, with the bounded guest-memory contract of this port.
    const u32* code;
    try {
        code = GetFetchShaderCode(info, info.fetch_shader_sgpr_base);
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
    const auto address = T8::GuestOffset(code);
    u64 end = address;
    for (const auto range : T8::mapped)
        if (range.begin <= address && address < range.end) end = std::max(end, range.end);
    end = std::min(end, T8::guest_size);
    const u32* ptr = code;
    const u32* limit = code + (end - address) / sizeof(u32);
    struct VsharpLoad { u32 dword_offset{}; u32 base_sgpr{}; bool valid{}; };
    std::array<VsharpLoad, 104> loads{};
    FetchShaderData data{};
    while (ptr < limit) {
        const u32 word0 = *ptr++;
        const auto encoding = GetInstructionEncoding(word0);
        if (encoding == InstEncoding::SOP1) {
            if (OpcodeSOP1((word0 >> 8) & 0xff) != OpcodeSOP1::S_SETPC_B64)
                return std::nullopt;
            data.size = (ptr - code) * sizeof(u32);
            return data;
        } else if (encoding == InstEncoding::SMRD) {
            const u32 sdst = (word0 >> 15) & 0x7f;
            const u32 sbase = ((word0 >> 9) & 0x3f) * 2;
            if (OpcodeSMRD((word0 >> 22) & 0x1f) != OpcodeSMRD::S_LOAD_DWORDX4 ||
                !(word0 & 0x100) || sdst >= loads.size() ||
                sbase + 1 >= info.user_data.size()) return std::nullopt;
            loads[sdst] = {word0 & 0xff, sbase, true};
        } else if (encoding == InstEncoding::VOP2) {
            const u32 src0 = word0 & 0x1ff;
            const u32 vsrc1 = (word0 >> 9) & 0xff;
            const u32 vdst = (word0 >> 17) & 0xff;
            if (OpcodeVOP2((word0 >> 25) & 0x3f) != OpcodeVOP2::V_ADD_I32 ||
                src0 >= 16 || src0 >= info.user_data.size() || vsrc1 != vdst)
                return std::nullopt;
            if (vdst == 0) data.vertex_offset_sgpr = src0;
            else if (vdst == 3) data.instance_offset_sgpr = src0;
            else return std::nullopt;
        } else if (encoding == InstEncoding::MUBUF || encoding == InstEncoding::MTBUF) {
            if (ptr == limit) return std::nullopt;
            const u32 word1 = *ptr++;
            const u32 srsrc = ((word1 >> 16) & 0x1f) * 4;
            if (srsrc >= loads.size() || !loads[srsrc].valid ||
                data.attributes.size() >= 256) return std::nullopt;
            auto& attrib = data.attributes.emplace_back();
            attrib.semantic = data.attributes.size() - 1;
            attrib.dest_vgpr = (word1 >> 8) & 0xff;
            if (encoding == InstEncoding::MUBUF) {
                const u32 opcode = (word0 >> 18) & 0x7f;
                if (opcode > u32(OpcodeMUBUF::BUFFER_LOAD_FORMAT_XYZW)) return std::nullopt;
                attrib.num_elements = opcode + 1;
            } else {
                const u32 opcode = (word0 >> 16) & 0x7;
                if (opcode > u32(OpcodeMTBUF::TBUFFER_LOAD_FORMAT_XYZW)) return std::nullopt;
                attrib.num_elements = opcode + 1;
                attrib.data_format = (word0 >> 19) & 0xf;
                attrib.num_format = (word0 >> 23) & 0x7;
            }
            attrib.sgpr_base = loads[srsrc].base_sgpr;
            attrib.dword_offset = loads[srsrc].dword_offset;
            // Preserve the existing serialized attribute representation (upstream also uses u8).
            attrib.inst_offset = word0 & 0xfff;
            attrib.instance_data = word1 & 0xff;
            if (attrib.instance_data > VertexAttribute::Plain ||
                u32(attrib.dest_vgpr) + attrib.num_elements > 256) return std::nullopt;
        } else if (encoding == InstEncoding::SOPP) {
            if (OpcodeSOPP((word0 >> 16) & 0x7f) != OpcodeSOPP::S_WAITCNT)
                return std::nullopt;
        } else if (encoding == InstEncoding::VOP1) {
            if (OpcodeVOP1((word0 >> 9) & 0xff) != OpcodeVOP1::V_MOV_B32 ||
                (word0 & 0x1ff) != 242) return std::nullopt;
            // Same upstream policy: generated V_MOV_B32 vN, 1.0 is ignored.
        } else return std::nullopt;
    }
    return std::nullopt; // Missing S_SETPC_B64 or truncated instruction.
}

} // namespace Shader::Gcn

#else
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/assert.h"
#include "shader_recompiler/frontend/decode.h"
#include "shader_recompiler/frontend/fetch_shader.h"

namespace Shader::Gcn {

/**
 * s_load_dwordx4 s[8:11], s[2:3], 0x00
 * s_load_dwordx4 s[12:15], s[2:3], 0x04
 * s_load_dwordx4 s[16:19], s[2:3], 0x08
 * s_waitcnt     lgkmcnt(0)
 * buffer_load_format_xyzw v[4:7], v0, s[8:11], 0 idxen
 * buffer_load_format_xyz v[8:10], v0, s[12:15], 0 idxen
 * buffer_load_format_xy v[12:13], v0, s[16:19], 0 idxen
 * s_waitcnt     0
 * s_setpc_b64   s[0:1]

 * s_load_dwordx4  s[4:7], s[2:3], 0x0
 * s_waitcnt       lgkmcnt(0)
 * buffer_load_format_xyzw v[4:7], v0, s[4:7], 0 idxen
 * s_load_dwordx4  s[4:7], s[2:3], 0x8
 * s_waitcnt       lgkmcnt(0)
 * buffer_load_format_xyzw v[8:11], v0, s[4:7], 0 idxen
 * s_waitcnt       vmcnt(0) & expcnt(0) & lgkmcnt(0)
 * s_setpc_b64     s[0:1]

 * A normal fetch shader looks like the above, the instructions are generated
 * using input semantics on cpu side. Load instructions can either be separate or interleaved
 * We take the reverse way, extract the original input semantics from these instructions.
 **/

static bool IsTypedBufferLoad(const Gcn::GcnInst& inst) {
    return inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_X ||
           inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_XY ||
           inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_XYZ ||
           inst.opcode == Opcode::TBUFFER_LOAD_FORMAT_XYZW;
}

const u32* GetFetchShaderCode(const Info& info, u32 sgpr_base) {
    const u32* code;
    std::memcpy(&code, &info.user_data[sgpr_base], sizeof(code));
    return code;
}

std::optional<FetchShaderData> ParseFetchShader(const Shader::Info& info) {
    if (!info.has_fetch_shader) {
        return std::nullopt;
    }

    const auto* code = GetFetchShaderCode(info, info.fetch_shader_sgpr_base);
    FetchShaderData data{};
    GcnCodeSlice code_slice(code, code + std::numeric_limits<u32>::max());
    GcnDecodeContext decoder;

    struct VsharpLoad {
        u32 dword_offset{};
        u32 base_sgpr{};
    };
    std::array<VsharpLoad, 104> loads{};

    u32 semantic_index = 0;
    while (!code_slice.atEnd()) {
        const auto inst = decoder.decodeInstruction(code_slice);
        data.size += inst.length;

        if (inst.opcode == Opcode::S_SETPC_B64) {
            break;
        }

        if (inst.inst_class == InstClass::ScalarMemRd) {
            loads[inst.dst[0].code] = VsharpLoad{inst.control.smrd.offset, inst.src[0].code * 2};
            continue;
        }

        if (inst.opcode == Opcode::V_ADD_I32) {
            const auto vgpr = inst.dst[0].code;
            const auto sgpr = s8(inst.src[0].code);
            switch (vgpr) {
            case 0: // V0 is always the vertex offset
                data.vertex_offset_sgpr = sgpr;
                break;
            case 3: // V3 is always the instance offset
                data.instance_offset_sgpr = sgpr;
                break;
            default:
                UNREACHABLE();
            }
        }

        if (inst.inst_class == InstClass::VectorMemBufFmt) {
            // SRSRC is in units of 4 SPGRs while SBASE is in pairs of SGPRs
            const u32 base_sgpr = inst.src[2].code * 4;
            auto& attrib = data.attributes.emplace_back();
            attrib.semantic = semantic_index++;
            attrib.dest_vgpr = inst.src[1].code;
            attrib.num_elements = inst.control.mubuf.count;
            attrib.sgpr_base = loads[base_sgpr].base_sgpr;
            attrib.dword_offset = loads[base_sgpr].dword_offset;
            attrib.inst_offset = inst.control.mtbuf.offset;
            attrib.instance_data = inst.src[0].code;
            if (IsTypedBufferLoad(inst)) {
                attrib.data_format = inst.control.mtbuf.dfmt;
                attrib.num_format = inst.control.mtbuf.nfmt;
            }
        }
    }

    return data;
}

} // namespace Shader::Gcn

#endif
