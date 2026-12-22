#ifdef __SWITCH__
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shader_recompiler/info.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_hle.h"

extern std::unique_ptr<AmdGpu::Liverpool> liverpool;

#include "commands116.h"
namespace Vulkan {

static constexpr u64 COPY_SHADER_HASH = 0xfefebf9f;

static bool ExecuteCopyShaderHLE(const Shader::Info& info, const AmdGpu::ComputeProgram& cs_program,
                                 Rasterizer& rasterizer) {
    auto& scheduler = rasterizer.GetScheduler();
    auto& buffer_cache = rasterizer.GetBufferCache();

    // Copy shader defines three formatted buffers as inputs: control, source, and destination.
    const auto ctl_buf_sharp = info.buffers[0].GetSharp(info);
    const auto src_buf_sharp = info.buffers[1].GetSharp(info);
    const auto dst_buf_sharp = info.buffers[2].GetSharp(info);
    const auto buf_stride = src_buf_sharp.GetStride();
    ASSERT(buf_stride == dst_buf_sharp.GetStride());

    struct CopyShaderControl {
        u32 dst_idx;
        u32 src_idx;
        u32 end;
    };
    static_assert(sizeof(CopyShaderControl) == 12);
    ASSERT(ctl_buf_sharp.GetStride() == sizeof(CopyShaderControl));
    const auto ctl_buf = T8::GuestCast<const CopyShaderControl*>(ctl_buf_sharp.base_address);

    static std::vector<vk::BufferCopy> copies;
    copies.clear();
    copies.reserve(cs_program.dim_x);

    for (u32 i = 0; i < cs_program.dim_x; i++) {
        const auto& [dst_idx, src_idx, end] = ctl_buf[i];
        const u32 local_dst_offset = dst_idx * buf_stride;
        const u32 local_src_offset = src_idx * buf_stride;
        const u32 local_size = (end + 1) * buf_stride;
        copies.emplace_back(local_src_offset, local_dst_offset, local_size);
    }

    scheduler.EndRendering();

    static constexpr vk::MemoryBarrier READ_BARRIER{
        .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead | vk::AccessFlagBits::eTransferWrite,
    };
    static constexpr vk::MemoryBarrier WRITE_BARRIER{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
    };
    scheduler.CommandBuffer().pipelineBarrier(
        vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer,
        vk::DependencyFlagBits::eByRegion, READ_BARRIER, {}, {});

    static constexpr vk::DeviceSize MaxDistanceForMerge = 64_MB;
    u32 batch_start = 0;
    u32 batch_end = 0;

    while (batch_end < copies.size()) {
        // Place first copy into the current batch
        const auto& copy = copies[batch_start];
        auto src_offset_min = copy.srcOffset;
        auto src_offset_max = copy.srcOffset + copy.size;
        auto dst_offset_min = copy.dstOffset;
        auto dst_offset_max = copy.dstOffset + copy.size;

        for (++batch_end; batch_end < copies.size(); batch_end++) {
            // Compute new src and dst bounds if we were to batch this copy
            const auto& [src_offset, dst_offset, size] = copies[batch_end];
            auto new_src_offset_min = std::min(src_offset_min, src_offset);
            auto new_src_offset_max = std::max(src_offset_max, src_offset + size);
            if (new_src_offset_max - new_src_offset_min > MaxDistanceForMerge) {
                break;
            }

            auto new_dst_offset_min = std::min(dst_offset_min, dst_offset);
            auto new_dst_offset_max = std::max(dst_offset_max, dst_offset + size);
            if (new_dst_offset_max - new_dst_offset_min > MaxDistanceForMerge) {
                break;
            }

            // We can batch this copy
            src_offset_min = new_src_offset_min;
            src_offset_max = new_src_offset_max;
            dst_offset_min = new_dst_offset_min;
            dst_offset_max = new_dst_offset_max;
        }

        // Obtain buffers for the total source and destination ranges.
        const auto [src_buf, src_buf_offset] = buffer_cache.ObtainBuffer(
            src_buf_sharp.base_address + src_offset_min, src_offset_max - src_offset_min, false);
        const auto [dst_buf, dst_buf_offset] = buffer_cache.ObtainBuffer(
            dst_buf_sharp.base_address + dst_offset_min, dst_offset_max - dst_offset_min, true);

        // Apply found buffer base.
        const auto vk_copies = std::span{copies}.subspan(batch_start, batch_end - batch_start);
        for (auto& copy : vk_copies) {
            copy.srcOffset = copy.srcOffset - src_offset_min + src_buf_offset;
            copy.dstOffset = copy.dstOffset - dst_offset_min + dst_buf_offset;
        }

        // Execute buffer copies.
        LOG_TRACE(Render_Vulkan, "HLE buffer copy: src_size = {}, dst_size = {}",
                  src_offset_max - src_offset_min, dst_offset_max - dst_offset_min);
        Blackbox116::Command(scheduler.CommandBuffer()).copyBuffer(src_buf->Handle(), dst_buf->Handle(), vk_copies);
        batch_start = batch_end;
    }

    scheduler.CommandBuffer().pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eAllCommands,
        vk::DependencyFlagBits::eByRegion, WRITE_BARRIER, {}, {});

    return true;
}

bool ExecuteShaderHLE(const Shader::Info& info, const AmdGpu::Regs& regs,
                      const AmdGpu::ComputeProgram& cs_program, Rasterizer& rasterizer) {
    switch (info.pgm_hash) {
    case COPY_SHADER_HASH:
        return ExecuteCopyShaderHLE(info, cs_program, rasterizer);
    default:
        return false;
    }
}

} // namespace Vulkan

#else
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shader_recompiler/info.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_hle.h"

extern std::unique_ptr<AmdGpu::Liverpool> liverpool;

namespace Vulkan {

static constexpr u64 COPY_SHADER_HASH = 0xfefebf9f;

static bool ExecuteCopyShaderHLE(const Shader::Info& info, const AmdGpu::ComputeProgram& cs_program,
                                 Rasterizer& rasterizer) {
    auto& scheduler = rasterizer.GetScheduler();
    auto& buffer_cache = rasterizer.GetBufferCache();

    // Copy shader defines three formatted buffers as inputs: control, source, and destination.
    const auto ctl_buf_sharp = info.buffers[0].GetSharp(info);
    const auto src_buf_sharp = info.buffers[1].GetSharp(info);
    const auto dst_buf_sharp = info.buffers[2].GetSharp(info);
    const auto buf_stride = src_buf_sharp.GetStride();
    ASSERT(buf_stride == dst_buf_sharp.GetStride());

    struct CopyShaderControl {
        u32 dst_idx;
        u32 src_idx;
        u32 end;
    };
    static_assert(sizeof(CopyShaderControl) == 12);
    ASSERT(ctl_buf_sharp.GetStride() == sizeof(CopyShaderControl));
    const auto ctl_buf = reinterpret_cast<const CopyShaderControl*>(ctl_buf_sharp.base_address);

    static std::vector<vk::BufferCopy> copies;
    copies.clear();
    copies.reserve(cs_program.dim_x);

    for (u32 i = 0; i < cs_program.dim_x; i++) {
        const auto& [dst_idx, src_idx, end] = ctl_buf[i];
        const u32 local_dst_offset = dst_idx * buf_stride;
        const u32 local_src_offset = src_idx * buf_stride;
        const u32 local_size = (end + 1) * buf_stride;
        copies.emplace_back(local_src_offset, local_dst_offset, local_size);
    }

    scheduler.EndRendering();

    static constexpr vk::MemoryBarrier READ_BARRIER{
        .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead | vk::AccessFlagBits::eTransferWrite,
    };
    static constexpr vk::MemoryBarrier WRITE_BARRIER{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
    };
    scheduler.CommandBuffer().pipelineBarrier(
        vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer,
        vk::DependencyFlagBits::eByRegion, READ_BARRIER, {}, {});

    static constexpr vk::DeviceSize MaxDistanceForMerge = 64_MB;
    u32 batch_start = 0;
    u32 batch_end = 0;

    while (batch_end < copies.size()) {
        // Place first copy into the current batch
        const auto& copy = copies[batch_start];
        auto src_offset_min = copy.srcOffset;
        auto src_offset_max = copy.srcOffset + copy.size;
        auto dst_offset_min = copy.dstOffset;
        auto dst_offset_max = copy.dstOffset + copy.size;

        for (++batch_end; batch_end < copies.size(); batch_end++) {
            // Compute new src and dst bounds if we were to batch this copy
            const auto& [src_offset, dst_offset, size] = copies[batch_end];
            auto new_src_offset_min = std::min(src_offset_min, src_offset);
            auto new_src_offset_max = std::max(src_offset_max, src_offset + size);
            if (new_src_offset_max - new_src_offset_min > MaxDistanceForMerge) {
                break;
            }

            auto new_dst_offset_min = std::min(dst_offset_min, dst_offset);
            auto new_dst_offset_max = std::max(dst_offset_max, dst_offset + size);
            if (new_dst_offset_max - new_dst_offset_min > MaxDistanceForMerge) {
                break;
            }

            // We can batch this copy
            src_offset_min = new_src_offset_min;
            src_offset_max = new_src_offset_max;
            dst_offset_min = new_dst_offset_min;
            dst_offset_max = new_dst_offset_max;
        }

        // Obtain buffers for the total source and destination ranges.
        const auto [src_buf, src_buf_offset] = buffer_cache.ObtainBuffer(
            src_buf_sharp.base_address + src_offset_min, src_offset_max - src_offset_min, false);
        const auto [dst_buf, dst_buf_offset] = buffer_cache.ObtainBuffer(
            dst_buf_sharp.base_address + dst_offset_min, dst_offset_max - dst_offset_min, true);

        // Apply found buffer base.
        const auto vk_copies = std::span{copies}.subspan(batch_start, batch_end - batch_start);
        for (auto& copy : vk_copies) {
            copy.srcOffset = copy.srcOffset - src_offset_min + src_buf_offset;
            copy.dstOffset = copy.dstOffset - dst_offset_min + dst_buf_offset;
        }

        // Execute buffer copies.
        LOG_TRACE(Render_Vulkan, "HLE buffer copy: src_size = {}, dst_size = {}",
                  src_offset_max - src_offset_min, dst_offset_max - dst_offset_min);
        Blackbox116::Command(scheduler.CommandBuffer()).copyBuffer(src_buf->Handle(), dst_buf->Handle(), vk_copies);
        batch_start = batch_end;
    }

    scheduler.CommandBuffer().pipelineBarrier(
        vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eAllCommands,
        vk::DependencyFlagBits::eByRegion, WRITE_BARRIER, {}, {});

    return true;
}

bool ExecuteShaderHLE(const Shader::Info& info, const AmdGpu::Regs& regs,
                      const AmdGpu::ComputeProgram& cs_program, Rasterizer& rasterizer) {
    switch (info.pgm_hash) {
    case COPY_SHADER_HASH:
        return ExecuteCopyShaderHLE(info, cs_program, rasterizer);
    default:
        return false;
    }
}

} // namespace Vulkan

#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core/memory.h"
#include "shader_recompiler/frontend/decode.h"

namespace Vulkan {
namespace {

constexpr u32 kNumSgprs = 104;
constexpr u32 kNumVgprs = 256;
constexpr u32 kUnknownNode = 0;
constexpr u32 kUnvisitedNode = 0xFFFF'FFFFu;
constexpr u32 kMaxInsts = 1024;
constexpr u32 kSqSrcLiteral = 0xFF;
constexpr u64 kAddrMask48 = 0xFFFF'FFFF'FFFFULL;

enum class NodeOp : u8 {
    Unknown = 0,
    Imm,
    UserData,
    ReadConst,
    ReadConstBuffer,
    And,
    Or,
    Shl,
    Shr,
    Mul,
    BfeU32,
};

struct ValueNode {
    NodeOp op = NodeOp::Unknown;
    u32 imm = 0;
    u32 a = 0;
    u32 b = 0;
    u32 c = 0;
    u32 d = 0;
    u32 e = 0;
};

struct StoreRecord {
    u32 width_bits = 32;
    u32 count = 1;
    std::array<u32, 4> data_nodes{};
    std::array<u32, 4> srsrc_nodes{};
};

struct UniformFillPlan {
    bool valid = false;
    std::vector<ValueNode> nodes;
    std::vector<StoreRecord> stores;
};

struct RegState {
    std::array<u32, kNumSgprs> sgpr{};
    std::array<u32, kNumVgprs> vgpr{};

    void Fill(u32 v) {
        sgpr.fill(v);
        vgpr.fill(v);
    }
};

u32 MakeNode(std::vector<ValueNode>& nodes, const ValueNode& node) {
    if (nodes.empty()) {
        nodes.push_back(ValueNode{}); // index 0 = kUnknownNode
    }
    const u32 id = static_cast<u32>(nodes.size());
    nodes.push_back(node);
    return id;
}

u32 MakeImm(std::vector<ValueNode>& nodes, u32 imm) {
    ValueNode n{};
    n.op = NodeOp::Imm;
    n.imm = imm;
    return MakeNode(nodes, n);
}

u32 MakeBinary(std::vector<ValueNode>& nodes, NodeOp op, u32 a, u32 b) {
    if (a == kUnknownNode || b == kUnknownNode) {
        return kUnknownNode;
    }
    ValueNode n{};
    n.op = op;
    n.a = a;
    n.b = b;
    return MakeNode(nodes, n);
}

bool IsNeutralSrcOperand(const Shader::Gcn::InstOperand& op) {
    return !op.input_modifier.neg && !op.input_modifier.neg_hi && !op.input_modifier.abs &&
           !op.input_modifier.sext && op.sdwa_sel == Shader::Gcn::SdwaSelector::Invalid &&
           !op.dpp.has_value();
}

bool IsNeutralDstOperand(const Shader::Gcn::InstOperand& op) {
    return !op.output_modifier.clamp && op.output_modifier.multiplier == 0.f &&
           op.sdwa_sel == Shader::Gcn::SdwaSelector::Invalid &&
           op.sdwa_dst == Shader::Gcn::SdwaDstUnused::Invalid;
}

u32 ReadOperand(const RegState& state, std::vector<ValueNode>& nodes,
                const Shader::Gcn::InstOperand& op) {
    using Shader::Gcn::OperandField;
    if (!IsNeutralSrcOperand(op)) {
        return kUnknownNode;
    }
    switch (op.field) {
    case OperandField::ScalarGPR:
        return op.code < kNumSgprs ? state.sgpr[op.code] : kUnknownNode;
    case OperandField::VectorGPR:
        return op.code < kNumVgprs ? state.vgpr[op.code] : kUnknownNode;
    case OperandField::ConstZero:
        return MakeImm(nodes, 0u);
    case OperandField::SignedConstIntPos:
        return MakeImm(nodes, op.code - 128u);
    case OperandField::SignedConstIntNeg:
        return MakeImm(nodes, static_cast<u32>(-static_cast<s32>(op.code - 192u)));
    case OperandField::ConstFloatPos_0_5:
        return MakeImm(nodes, 0x3F000000u);
    case OperandField::ConstFloatNeg_0_5:
        return MakeImm(nodes, 0xBF000000u);
    case OperandField::ConstFloatPos_1_0:
        return MakeImm(nodes, 0x3F800000u);
    case OperandField::ConstFloatNeg_1_0:
        return MakeImm(nodes, 0xBF800000u);
    case OperandField::ConstFloatPos_2_0:
        return MakeImm(nodes, 0x40000000u);
    case OperandField::ConstFloatNeg_2_0:
        return MakeImm(nodes, 0xC0000000u);
    case OperandField::ConstFloatPos_4_0:
        return MakeImm(nodes, 0x40800000u);
    case OperandField::ConstFloatNeg_4_0:
        return MakeImm(nodes, 0xC0800000u);
    case OperandField::Inv2Pi:
        return MakeImm(nodes, 0x3E22F983u);
    case OperandField::LiteralConst:
        return MakeImm(nodes, op.code);
    default:
        return kUnknownNode;
    }
}

void WriteDstReg(RegState& state, const Shader::Gcn::InstOperand& dst, u32 node_id) {
    using Shader::Gcn::OperandField;
    const u32 val = IsNeutralDstOperand(dst) ? node_id : kUnknownNode;
    if (dst.field == OperandField::ScalarGPR && dst.code < kNumSgprs) {
        state.sgpr[dst.code] = val;
    } else if (dst.field == OperandField::VectorGPR && dst.code < kNumVgprs) {
        state.vgpr[dst.code] = val;
    }
}

void KillRange(std::array<u32, kNumSgprs>& regs, u32 start, u32 count) {
    for (u32 i = 0; i < count && (start + i) < kNumSgprs; ++i) {
        regs[start + i] = kUnknownNode;
    }
}

void KillRange(std::array<u32, kNumVgprs>& regs, u32 start, u32 count) {
    for (u32 i = 0; i < count && (start + i) < kNumVgprs; ++i) {
        regs[start + i] = kUnknownNode;
    }
}

void KillInstOutputs(RegState& state, const Shader::Gcn::GcnInst& inst) {
    using Shader::Gcn::InstCategory;
    using Shader::Gcn::OperandField;
    using Shader::Gcn::ScalarType;

    for (u32 i = 0; i < inst.dst_count && i < Shader::Gcn::GcnMaxDstCount; ++i) {
        const auto& d = inst.dst[i];
        const u32 width = (d.type == ScalarType::Uint64 || d.type == ScalarType::Sint64 ||
                           d.type == ScalarType::Any)
                              ? 2u
                              : 1u;
        if (d.field == OperandField::ScalarGPR) {
            KillRange(state.sgpr, d.code, width);
        } else if (d.field == OperandField::VectorGPR) {
            KillRange(state.vgpr, d.code, width);
        }
    }

    // Loads/atomics on vector memory write `src[1]` VGPRs rather than `dst[0]`.
    if (inst.category == InstCategory::VectorMemory && inst.src_count >= 2 &&
        inst.src[1].field == OperandField::VectorGPR) {
        KillRange(state.vgpr, inst.src[1].code, 4u);
    } else if ((inst.category == InstCategory::DataShare || inst.encoding == Shader::Gcn::InstEncoding::MIMG) &&
               inst.dst_count >= 1 && inst.dst[0].field == OperandField::VectorGPR) {
        KillRange(state.vgpr, inst.dst[0].code, 4u);
    }
}

bool TryGetStoreShape(Shader::Gcn::Opcode op, u32& out_width_bits, u32& out_count) {
    using Shader::Gcn::Opcode;
    switch (op) {
    case Opcode::BUFFER_STORE_BYTE:
        out_width_bits = 8;
        out_count = 1;
        return true;
    case Opcode::BUFFER_STORE_SHORT:
        out_width_bits = 16;
        out_count = 1;
        return true;
    case Opcode::BUFFER_STORE_DWORD:
    case Opcode::BUFFER_STORE_FORMAT_X:
        out_width_bits = 32;
        out_count = 1;
        return true;
    case Opcode::BUFFER_STORE_DWORDX2:
    case Opcode::BUFFER_STORE_FORMAT_XY:
        out_width_bits = 32;
        out_count = 2;
        return true;
    case Opcode::BUFFER_STORE_DWORDX3:
    case Opcode::BUFFER_STORE_FORMAT_XYZ:
        out_width_bits = 32;
        out_count = 3;
        return true;
    case Opcode::BUFFER_STORE_DWORDX4:
    case Opcode::BUFFER_STORE_FORMAT_XYZW:
        out_width_bits = 32;
        out_count = 4;
        return true;
    default:
        return false;
    }
}

bool IsUnsafeOrUnknownWrite(const Shader::Gcn::GcnInst& inst) {
    using Shader::Gcn::Opcode;
    if (inst.IsFork() || inst.opcode == Opcode::S_SETPC_B64 ||
        inst.opcode == Opcode::S_SWAPPC_B64) {
        return true;
    }
    const u32 raw = static_cast<u32>(inst.opcode);
    // Reject TBUFFER stores, IMAGE stores/atomics, and BUFFER atomics.
    if (raw >= static_cast<u32>(Opcode::BUFFER_ATOMIC_SWAP) &&
        raw <= static_cast<u32>(Opcode::BUFFER_ATOMIC_FMAX_X2)) {
        return true;
    }
    if (raw >= static_cast<u32>(Opcode::TBUFFER_STORE_FORMAT_X) &&
        raw <= static_cast<u32>(Opcode::TBUFFER_STORE_FORMAT_XYZW)) {
        return true;
    }
    if ((raw >= static_cast<u32>(Opcode::IMAGE_STORE) &&
         raw <= static_cast<u32>(Opcode::IMAGE_STORE_MIP_PCK)) ||
        (raw >= static_cast<u32>(Opcode::IMAGE_ATOMIC_SWAP) &&
         raw <= static_cast<u32>(Opcode::IMAGE_ATOMIC_FMAX))) {
        return true;
    }
    return false;
}

bool TryGetSmrdShape(Shader::Gcn::Opcode op, bool& out_is_buffer, u32& out_count) {
    using Shader::Gcn::Opcode;
    switch (op) {
    case Opcode::S_LOAD_DWORD:
        out_is_buffer = false;
        out_count = 1;
        return true;
    case Opcode::S_LOAD_DWORDX2:
        out_is_buffer = false;
        out_count = 2;
        return true;
    case Opcode::S_LOAD_DWORDX4:
        out_is_buffer = false;
        out_count = 4;
        return true;
    case Opcode::S_LOAD_DWORDX8:
        out_is_buffer = false;
        out_count = 8;
        return true;
    case Opcode::S_LOAD_DWORDX16:
        out_is_buffer = false;
        out_count = 16;
        return true;
    case Opcode::S_BUFFER_LOAD_DWORD:
        out_is_buffer = true;
        out_count = 1;
        return true;
    case Opcode::S_BUFFER_LOAD_DWORDX2:
        out_is_buffer = true;
        out_count = 2;
        return true;
    case Opcode::S_BUFFER_LOAD_DWORDX4:
        out_is_buffer = true;
        out_count = 4;
        return true;
    case Opcode::S_BUFFER_LOAD_DWORDX8:
        out_is_buffer = true;
        out_count = 8;
        return true;
    case Opcode::S_BUFFER_LOAD_DWORDX16:
        out_is_buffer = true;
        out_count = 16;
        return true;
    default:
        return false;
    }
}

void HandleSmrdLoad(RegState& state, std::vector<ValueNode>& nodes, const Shader::Gcn::GcnInst& inst,
                    bool is_buffer, u32 count) {
    const auto& smrd = inst.control.smrd;
    const u32 sbase = inst.src[0].code * 2u;
    const u32 dst_reg = inst.dst[0].code;
    if (inst.dst[0].field != Shader::Gcn::OperandField::ScalarGPR || dst_reg + count > kNumSgprs) {
        return;
    }

    u32 idx_node = kUnknownNode;
    if (smrd.imm) {
        idx_node = MakeImm(nodes, smrd.offset);
    } else if (smrd.offset == kSqSrcLiteral) {
        idx_node = MakeImm(nodes, inst.src[1].code);
    } else if (smrd.offset < kNumSgprs) {
        idx_node = MakeBinary(nodes, NodeOp::Shr, state.sgpr[smrd.offset], MakeImm(nodes, 2u));
    }

    const u32 needed_base_regs = is_buffer ? 4u : 2u;
    bool base_ok = (idx_node != kUnknownNode) && (sbase + needed_base_regs <= kNumSgprs);
    if (base_ok) {
        for (u32 i = 0; i < needed_base_regs; ++i) {
            if (state.sgpr[sbase + i] == kUnknownNode) {
                base_ok = false;
                break;
            }
        }
    }
    if (!base_ok) {
        KillRange(state.sgpr, dst_reg, count);
        return;
    }

    for (u32 i = 0; i < count; ++i) {
        ValueNode n{};
        n.op = is_buffer ? NodeOp::ReadConstBuffer : NodeOp::ReadConst;
        n.a = state.sgpr[sbase];
        n.b = state.sgpr[sbase + 1];
        if (is_buffer) {
            n.c = state.sgpr[sbase + 2];
            n.d = state.sgpr[sbase + 3];
        }
        n.e = idx_node;
        n.imm = i;
        state.sgpr[dst_reg + i] = MakeNode(nodes, n);
    }
}

void StepInstruction(RegState& state, std::vector<ValueNode>& nodes,
                     const Shader::Gcn::GcnInst& inst) {
    using Shader::Gcn::Opcode;
    using Shader::Gcn::OperandField;

    bool is_buffer = false;
    u32 smrd_count = 0;
    if (TryGetSmrdShape(inst.opcode, is_buffer, smrd_count)) {
        HandleSmrdLoad(state, nodes, inst, is_buffer, smrd_count);
        return;
    }

    switch (inst.opcode) {
    case Opcode::S_MOV_B32:
    case Opcode::V_MOV_B32:
    case Opcode::V_READFIRSTLANE_B32:
    case Opcode::V_READLANE_B32: {
        const u32 src0 = ReadOperand(state, nodes, inst.src[0]);
        WriteDstReg(state, inst.dst[0], src0);
        return;
    }
    case Opcode::S_MOVK_I32: {
        const u32 simm = static_cast<u32>(static_cast<s32>(static_cast<s16>(inst.control.sopk.simm)));
        WriteDstReg(state, inst.dst[0], MakeImm(nodes, simm));
        return;
    }
    case Opcode::S_MOV_B64: {
        if (inst.dst[0].field != OperandField::ScalarGPR || inst.dst[0].code + 1 >= kNumSgprs) {
            return;
        }
        const u32 dst_reg = inst.dst[0].code;
        if (!IsNeutralSrcOperand(inst.src[0]) || !IsNeutralDstOperand(inst.dst[0])) {
            KillRange(state.sgpr, dst_reg, 2u);
            return;
        }
        const auto& s0 = inst.src[0];
        if (s0.field == OperandField::ScalarGPR && s0.code + 1 < kNumSgprs) {
            const u32 lo = state.sgpr[s0.code];
            const u32 hi = state.sgpr[s0.code + 1];
            state.sgpr[dst_reg] = lo;
            state.sgpr[dst_reg + 1] = hi;
        } else if (s0.field == OperandField::ConstZero ||
                   s0.field == OperandField::SignedConstIntPos ||
                   s0.field == OperandField::SignedConstIntNeg ||
                   s0.field == OperandField::LiteralConst) {
            const u32 lo_imm = [&] {
                if (s0.field == OperandField::ConstZero) {
                    return 0u;
                }
                if (s0.field == OperandField::SignedConstIntPos) {
                    return s0.code - 128u;
                }
                if (s0.field == OperandField::SignedConstIntNeg) {
                    return static_cast<u32>(-static_cast<s32>(s0.code - 192u));
                }
                return s0.code;
            }();
            const u32 hi_imm = (static_cast<s32>(lo_imm) < 0) ? 0xFFFF'FFFFu : 0u;
            state.sgpr[dst_reg] = MakeImm(nodes, lo_imm);
            state.sgpr[dst_reg + 1] = MakeImm(nodes, hi_imm);
        } else {
            KillRange(state.sgpr, dst_reg, 2u);
        }
        return;
    }
    case Opcode::S_AND_B32:
    case Opcode::V_AND_B32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::And, a, b));
        return;
    }
    case Opcode::S_OR_B32:
    case Opcode::V_OR_B32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::Or, a, b));
        return;
    }
    case Opcode::S_LSHL_B32:
    case Opcode::V_LSHL_B32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::Shl, a, b));
        return;
    }
    case Opcode::V_LSHLREV_B32: {
        const u32 shift = ReadOperand(state, nodes, inst.src[0]);
        const u32 val = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::Shl, val, shift));
        return;
    }
    case Opcode::S_LSHR_B32:
    case Opcode::V_LSHR_B32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::Shr, a, b));
        return;
    }
    case Opcode::V_LSHRREV_B32: {
        const u32 shift = ReadOperand(state, nodes, inst.src[0]);
        const u32 val = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::Shr, val, shift));
        return;
    }
    case Opcode::S_MUL_I32:
    case Opcode::V_MUL_LO_U32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::Mul, a, b));
        return;
    }
    case Opcode::S_BFE_U32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        WriteDstReg(state, inst.dst[0], MakeBinary(nodes, NodeOp::BfeU32, a, b));
        return;
    }
    case Opcode::V_BFE_U32: {
        const u32 a = ReadOperand(state, nodes, inst.src[0]);
        const u32 b = ReadOperand(state, nodes, inst.src[1]);
        const u32 c = ReadOperand(state, nodes, inst.src[2]);
        if (a == kUnknownNode || b == kUnknownNode || c == kUnknownNode) {
            WriteDstReg(state, inst.dst[0], kUnknownNode);
        } else {
            ValueNode n{};
            n.op = NodeOp::BfeU32;
            n.a = a;
            n.b = b;
            n.c = c;
            WriteDstReg(state, inst.dst[0], MakeNode(nodes, n));
        }
        return;
    }
    default:
        KillInstOutputs(state, inst);
        return;
    }
}

bool MeetState(RegState& dst, const RegState& src) {
    bool changed = false;
    for (u32 i = 0; i < kNumSgprs; ++i) {
        if (src.sgpr[i] == kUnvisitedNode) {
            continue;
        }
        if (dst.sgpr[i] == kUnvisitedNode) {
            dst.sgpr[i] = src.sgpr[i];
            changed = true;
        } else if (dst.sgpr[i] != src.sgpr[i] && dst.sgpr[i] != kUnknownNode) {
            dst.sgpr[i] = kUnknownNode;
            changed = true;
        }
    }
    for (u32 i = 0; i < kNumVgprs; ++i) {
        if (src.vgpr[i] == kUnvisitedNode) {
            continue;
        }
        if (dst.vgpr[i] == kUnvisitedNode) {
            dst.vgpr[i] = src.vgpr[i];
            changed = true;
        } else if (dst.vgpr[i] != src.vgpr[i] && dst.vgpr[i] != kUnknownNode) {
            dst.vgpr[i] = kUnknownNode;
            changed = true;
        }
    }
    return changed;
}

/// Returns the fixed instruction encoding length in bytes, or 0 for illegal encodings.
/// decode.h declares Shader::Gcn::GetEncodingLength without a definition in decode.cpp.
u32 MinEncodingLength(Shader::Gcn::InstEncoding encoding) {
    using Shader::Gcn::InstEncoding;
    switch (encoding) {
    case InstEncoding::SOP1:
    case InstEncoding::SOPP:
    case InstEncoding::SOPC:
    case InstEncoding::SOPK:
    case InstEncoding::SOP2:
    case InstEncoding::VOP1:
    case InstEncoding::VOPC:
    case InstEncoding::VOP2:
    case InstEncoding::SMRD:
    case InstEncoding::VINTRP:
        return sizeof(u32);
    case InstEncoding::VOP3:
    case InstEncoding::VOP3P:
    case InstEncoding::MUBUF:
    case InstEncoding::MTBUF:
    case InstEncoding::MIMG:
    case InstEncoding::DS:
    case InstEncoding::EXP:
        return sizeof(u64);
    default:
        return 0;
    }
}

UniformFillPlan AnalyzeUniformFillPlan(const AmdGpu::ComputeProgram& cs_program) {
    UniformFillPlan plan;
    const auto params = AmdGpu::GetParams(cs_program);
    if (params.code.empty()) {
        return plan;
    }

    const u32 code_bytes = static_cast<u32>(params.code.size_bytes());
    std::vector<Shader::Gcn::GcnInst> insts;
    std::vector<u32> inst_pcs;
    insts.reserve(std::min<u32>(code_bytes / 4u, kMaxInsts));
    inst_pcs.reserve(insts.capacity());

    Shader::Gcn::GcnCodeSlice slice{params.code.data(), params.code.data() + params.code.size()};
    Shader::Gcn::GcnDecodeContext decoder;
    u32 pc_bytes = 0;
    while (!slice.atEnd()) {
        if (insts.size() >= kMaxInsts || pc_bytes + 4u > code_bytes) {
            return plan;
        }
        const auto enc = Shader::Gcn::GetInstructionEncoding(slice.at(0));
        const u32 min_len = MinEncodingLength(enc);
        if (min_len == 0 || pc_bytes + min_len > code_bytes) {
            return plan;
        }
        const auto inst = decoder.decodeInstruction(slice);
        if (inst.length == 0 || pc_bytes + inst.length > code_bytes) {
            return plan;
        }
        if (IsUnsafeOrUnknownWrite(inst)) {
            return plan;
        }
        insts.push_back(inst);
        inst_pcs.push_back(pc_bytes);
        pc_bytes += inst.length;
    }
    if (insts.empty()) {
        return plan;
    }

    auto pc_to_inst = [&](u32 target_pc) -> s32 {
        const auto it = std::lower_bound(inst_pcs.begin(), inst_pcs.end(), target_pc);
        if (it == inst_pcs.end() || *it != target_pc) {
            return -1;
        }
        return static_cast<s32>(it - inst_pcs.begin());
    };

    std::vector<u32> leaders{0u};
    for (u32 idx = 0; idx < insts.size(); ++idx) {
        const auto& inst = insts[idx];
        if (inst.IsUnconditionalBranch() || inst.IsConditionalBranch()) {
            const s32 target_idx = pc_to_inst(inst.BranchTarget(inst_pcs[idx]));
            if (target_idx < 0) {
                return plan;
            }
            leaders.push_back(static_cast<u32>(target_idx));
            if (idx + 1u < insts.size()) {
                leaders.push_back(idx + 1u);
            }
        } else if (inst.opcode == Shader::Gcn::Opcode::S_ENDPGM && idx + 1u < insts.size()) {
            leaders.push_back(idx + 1u);
        }
    }
    std::sort(leaders.begin(), leaders.end());
    leaders.erase(std::unique(leaders.begin(), leaders.end()), leaders.end());

    struct Block {
        u32 start = 0;
        u32 end = 0;
        std::array<s32, 2> succ{-1, -1};
        RegState in_state{};
        bool visited = false;
    };

    auto inst_to_block = [&](u32 inst_idx) -> s32 {
        const auto it = std::lower_bound(leaders.begin(), leaders.end(), inst_idx);
        if (it == leaders.end() || *it != inst_idx) {
            return -1;
        }
        return static_cast<s32>(it - leaders.begin());
    };

    std::vector<Block> blocks(leaders.size());
    for (u32 b = 0; b < blocks.size(); ++b) {
        blocks[b].start = leaders[b];
        blocks[b].end = (b + 1u < blocks.size()) ? leaders[b + 1u] : static_cast<u32>(insts.size());
        blocks[b].in_state.Fill(kUnvisitedNode);
        const u32 last_idx = blocks[b].end - 1u;
        const auto& last = insts[last_idx];
        if (last.opcode == Shader::Gcn::Opcode::S_ENDPGM) {
            continue;
        }
        if (last.IsUnconditionalBranch()) {
            const s32 tgt = pc_to_inst(last.BranchTarget(inst_pcs[last_idx]));
            blocks[b].succ[0] = tgt >= 0 ? inst_to_block(static_cast<u32>(tgt)) : -1;
        } else if (last.IsConditionalBranch()) {
            const s32 tgt = pc_to_inst(last.BranchTarget(inst_pcs[last_idx]));
            blocks[b].succ[0] = tgt >= 0 ? inst_to_block(static_cast<u32>(tgt)) : -1;
            if (b + 1u < blocks.size()) {
                blocks[b].succ[1] = static_cast<s32>(b + 1u);
            }
        } else if (b + 1u < blocks.size()) {
            blocks[b].succ[0] = static_cast<s32>(b + 1u);
        }
    }

    // Seed UserData SGPRs at shader entry; uninitialized GPRs start as Unknown.
    blocks[0].in_state.Fill(kUnknownNode);
    const u32 num_user_regs = std::min<u32>(cs_program.settings.num_user_regs, 16u);
    for (u32 i = 0; i < num_user_regs; ++i) {
        ValueNode ud{};
        ud.op = NodeOp::UserData;
        ud.a = i;
        blocks[0].in_state.sgpr[i] = MakeNode(plan.nodes, ud);
    }

    std::vector<u32> worklist{0u};
    std::vector<bool> in_queue(blocks.size(), false);
    in_queue[0] = true;
    const u32 max_steps = static_cast<u32>(blocks.size()) * 32u + 16u;
    u32 steps = 0;

    while (!worklist.empty()) {
        if (++steps > max_steps) {
            return plan;
        }
        const u32 b = worklist.back();
        worklist.pop_back();
        in_queue[b] = false;
        blocks[b].visited = true;

        RegState cur = blocks[b].in_state;
        for (u32 idx = blocks[b].start; idx < blocks[b].end; ++idx) {
            StepInstruction(cur, plan.nodes, insts[idx]);
        }
        for (s32 s : blocks[b].succ) {
            if (s < 0) {
                continue;
            }
            const u32 sb = static_cast<u32>(s);
            const bool first_visit = !blocks[sb].visited;
            if (MeetState(blocks[sb].in_state, cur) || first_visit) {
                if (!in_queue[sb]) {
                    worklist.push_back(sb);
                    in_queue[sb] = true;
                }
            }
        }
    }

    // Collect every reachable BUFFER_STORE_* using converged entry states so loop-invariant
    // clear values and V# descriptors stay intact while loop-variant values are Unknown.
    for (const auto& blk : blocks) {
        if (!blk.visited) {
            continue;
        }
        RegState cur = blk.in_state;
        for (u32 idx = blk.start; idx < blk.end; ++idx) {
            const auto& inst = insts[idx];
            u32 width_bits = 0;
            u32 count = 0;
            if (TryGetStoreShape(inst.opcode, width_bits, count)) {
                const auto& mubuf = inst.control.mubuf;
                if ((!mubuf.offen && !mubuf.idxen) || mubuf.lds || mubuf.tfe) {
                    return plan;
                }
                if (inst.src_count < 3 || inst.src[1].field != Shader::Gcn::OperandField::VectorGPR ||
                    inst.src[2].field != Shader::Gcn::OperandField::ScalarGPR) {
                    return plan;
                }
                const u32 vdata = inst.src[1].code;
                const u32 sharp = inst.src[2].code * 4u;
                if (vdata + count > kNumVgprs || sharp + 4u > kNumSgprs) {
                    return plan;
                }
                StoreRecord rec{};
                rec.width_bits = width_bits;
                rec.count = count;
                for (u32 i = 0; i < count; ++i) {
                    const u32 n = cur.vgpr[vdata + i];
                    if (n == kUnknownNode || n == kUnvisitedNode) {
                        return plan;
                    }
                    rec.data_nodes[i] = n;
                }
                for (u32 i = 0; i < 4u; ++i) {
                    const u32 n = cur.sgpr[sharp + i];
                    if (n == kUnknownNode || n == kUnvisitedNode) {
                        return plan;
                    }
                    rec.srsrc_nodes[i] = n;
                }
                plan.stores.push_back(rec);
            }
            StepInstruction(cur, plan.nodes, inst);
        }
    }

    plan.valid = !plan.stores.empty();
    return plan;
}

bool TryReadGuestDword(VAddr addr, u32& out) {
    if (!Core::Memory::Instance()->IsValidMapping(addr, sizeof(u32))) {
        return false;
    }
    std::memcpy(&out, T8::GuestToHost(addr, sizeof(u32)), sizeof(u32));
    return true;
}

bool EvalNode(const UniformFillPlan& plan, const AmdGpu::ComputeProgram& cs_program,
              u32 node_id, std::vector<u8>& memo_state, std::vector<u32>& memo_val, u32& out) {
    if (node_id == kUnknownNode || node_id >= plan.nodes.size()) {
        return false;
    }
    if (memo_state[node_id] == 2u) {
        out = memo_val[node_id];
        return true;
    }
    if (memo_state[node_id] == 1u) {
        return false;
    }
    memo_state[node_id] = 1u;

    const auto& n = plan.nodes[node_id];
    bool ok = false;
    u32 val = 0;

    auto eval = [&](u32 id, u32& dst) {
        return EvalNode(plan, cs_program, id, memo_state, memo_val, dst);
    };

    switch (n.op) {
    case NodeOp::Imm:
        val = n.imm;
        ok = true;
        break;
    case NodeOp::UserData:
        if (n.a < cs_program.user_data.size()) {
            val = cs_program.user_data[n.a];
            ok = true;
        }
        break;
    case NodeOp::ReadConst: {
        u32 lo = 0;
        u32 hi = 0;
        u32 idx = 0;
        if (eval(n.a, lo) && eval(n.b, hi) && eval(n.e, idx)) {
            const VAddr base = ((static_cast<VAddr>(hi) << 32) | lo) & kAddrMask48;
            const u64 byte_off = (static_cast<u64>(idx) + n.imm) * 4ULL;
            if (base != 0) {
                ok = TryReadGuestDword(base + byte_off, val);
            }
        }
        break;
    }
    case NodeOp::ReadConstBuffer: {
        std::array<u32, 4> raw{};
        u32 idx = 0;
        if (eval(n.a, raw[0]) && eval(n.b, raw[1]) && eval(n.c, raw[2]) && eval(n.d, raw[3]) &&
            eval(n.e, idx)) {
            const auto sharp = std::bit_cast<AmdGpu::Buffer>(raw);
            const u64 byte_off = (static_cast<u64>(idx) + n.imm) * 4ULL;
            if (sharp.Valid() && sharp.base_address != 0 && byte_off + sizeof(u32) <= sharp.GetSize()) {
                ok = TryReadGuestDword(sharp.base_address + byte_off, val);
            }
        }
        break;
    }
    case NodeOp::And: {
        u32 a = 0;
        u32 b = 0;
        if (eval(n.a, a) && eval(n.b, b)) {
            val = a & b;
            ok = true;
        }
        break;
    }
    case NodeOp::Or: {
        u32 a = 0;
        u32 b = 0;
        if (eval(n.a, a) && eval(n.b, b)) {
            val = a | b;
            ok = true;
        }
        break;
    }
    case NodeOp::Shl: {
        u32 a = 0;
        u32 b = 0;
        if (eval(n.a, a) && eval(n.b, b)) {
            val = a << (b & 31u);
            ok = true;
        }
        break;
    }
    case NodeOp::Shr: {
        u32 a = 0;
        u32 b = 0;
        if (eval(n.a, a) && eval(n.b, b)) {
            val = a >> (b & 31u);
            ok = true;
        }
        break;
    }
    case NodeOp::Mul: {
        u32 a = 0;
        u32 b = 0;
        if (eval(n.a, a) && eval(n.b, b)) {
            val = a * b;
            ok = true;
        }
        break;
    }
    case NodeOp::BfeU32: {
        u32 src0 = 0;
        u32 src1 = 0;
        if (eval(n.a, src0) && eval(n.b, src1)) {
            u32 offset = src1 & 31u;
            u32 width = 0;
            if (n.c != kUnknownNode) {
                u32 src2 = 0;
                if (!eval(n.c, src2)) {
                    break;
                }
                width = src2 & 31u;
            } else {
                width = (src1 >> 16) & 0x7Fu;
            }
            if (width == 0) {
                val = 0;
            } else if (offset + width >= 32u) {
                val = src0 >> offset;
            } else {
                val = (src0 >> offset) & ((1u << width) - 1u);
            }
            ok = true;
        }
        break;
    }
    default:
        break;
    }

    if (!ok) {
        memo_state[node_id] = 0u;
        return false;
    }
    memo_state[node_id] = 2u;
    memo_val[node_id] = val;
    out = val;
    return true;
}

bool ExtractUniformByte(u32 width_bits, u32 val, u8& out_byte) {
    const u8 b = static_cast<u8>(val & 0xFFu);
    switch (width_bits) {
    case 8:
        out_byte = b;
        return true;
    case 16:
        if ((val & 0xFFFFu) != (static_cast<u32>(b) * 0x0101u)) {
            return false;
        }
        out_byte = b;
        return true;
    case 32:
        if ((static_cast<u32>(b) * 0x01010101u) != val) {
            return false;
        }
        out_byte = b;
        return true;
    default:
        return false;
    }
}

bool EvalUniformFill(const UniformFillPlan& plan, const AmdGpu::ComputeProgram& cs_program,
                     const AmdGpu::Buffer& target_vsharp, u8& out_byte) {
    if (!plan.valid || plan.stores.empty()) {
        return false;
    }
    std::vector<u8> memo_state(plan.nodes.size(), 0u);
    std::vector<u32> memo_val(plan.nodes.size(), 0u);

    bool has_byte = false;
    u8 uniform_byte = 0;
    for (const auto& store : plan.stores) {
        std::array<u32, 4> sharp_raw{};
        for (u32 i = 0; i < 4u; ++i) {
            if (!EvalNode(plan, cs_program, store.srsrc_nodes[i], memo_state, memo_val, sharp_raw[i])) {
                return false;
            }
        }
        const auto store_sharp = std::bit_cast<AmdGpu::Buffer>(sharp_raw);
        if (!store_sharp.Valid() || store_sharp.base_address != target_vsharp.base_address ||
            store_sharp.GetSize() != target_vsharp.GetSize()) {
            return false;
        }
        for (u32 i = 0; i < store.count; ++i) {
            u32 dword_val = 0;
            if (!EvalNode(plan, cs_program, store.data_nodes[i], memo_state, memo_val, dword_val)) {
                return false;
            }
            u8 b = 0;
            if (!ExtractUniformByte(store.width_bits, dword_val, b)) {
                return false;
            }
            if (!has_byte) {
                uniform_byte = b;
                has_byte = true;
            } else if (uniform_byte != b) {
                return false;
            }
        }
    }

    if (!has_byte) {
        return false;
    }
    out_byte = uniform_byte;
    return true;
}

} // namespace

bool DetectUniformStencilFill(const Shader::Info& info, const AmdGpu::ComputeProgram& cs_program,
                              VAddr& out_addr, u64& out_size, u8& out_byte) {
    if (info.stage != Shader::Stage::Compute || info.uses_dma || info.pgm_hash == 0) {
        return false;
    }
    if (cs_program.dim_x == 0 || cs_program.dim_y == 0 || cs_program.dim_z == 0) {
        return false;
    }
    for (const auto& img : info.images) {
        if (img.is_written) {
            return false;
        }
    }

    s32 written_buf_idx = -1;
    for (s32 i = 0; i < static_cast<s32>(info.buffers.size()); ++i) {
        const auto& buf = info.buffers[i];
        if (buf.is_written) {
            if (buf.buffer_type != Shader::BufferType::Guest || written_buf_idx >= 0) {
                return false;
            }
            written_buf_idx = i;
        }
    }
    if (written_buf_idx < 0) {
        return false;
    }

    const AmdGpu::Buffer target_vsharp = info.buffers[written_buf_idx].GetSharp(info);
    if (!target_vsharp.Valid() || target_vsharp.base_address == 0 || target_vsharp.GetSize() == 0) {
        return false;
    }

    static std::mutex plan_cache_mutex;
    static std::unordered_map<u64, std::shared_ptr<const UniformFillPlan>> plan_cache;

    std::shared_ptr<const UniformFillPlan> plan_ptr;
    {
        std::scoped_lock lock{plan_cache_mutex};
        if (auto it = plan_cache.find(info.pgm_hash); it != plan_cache.end()) {
            plan_ptr = it->second;
        }
    }
    if (!plan_ptr) {
        auto analyzed = std::make_shared<UniformFillPlan>(AnalyzeUniformFillPlan(cs_program));
        std::scoped_lock lock{plan_cache_mutex};
        auto [it, _] = plan_cache.emplace(info.pgm_hash, std::move(analyzed));
        plan_ptr = it->second;
    }

    u8 fill_byte = 0;
    if (!EvalUniformFill(*plan_ptr, cs_program, target_vsharp, fill_byte)) {
        return false;
    }

    out_addr = target_vsharp.base_address;
    out_size = target_vsharp.GetSize();
    out_byte = fill_byte;
    return true;
}

} // namespace Vulkan
