"""General resource lifetime and wave/LDS portability fixes, validated by T106."""
from pathlib import Path


def patch_rasterizer(text):
    old = """    // Bind resource buffers and textures.
    Shader::Backend::Bindings binding{};
    push_data = MakeUserData(liverpool->regs);
    for (const auto* stage : pipeline->GetStages()) {"""
    new = """    // Texture uploads can merge cached buffers. Resolve every stage's textures
    // before taking the buffer handles that the draw/dispatch will consume.
    Shader::Backend::Bindings binding{};
    std::vector<std::pair<const Shader::Info*, Shader::Backend::Bindings>> buffer_stages;
    push_data = MakeUserData(liverpool->regs);
    for (const auto* stage : pipeline->GetStages()) {"""
    assert old in text
    text = text.replace(old, new)
    old = """        stage->PushUd(binding, push_data);
        BindBuffers(*stage, binding, push_data);
        BindTextures(*stage, binding);
        uses_dma |= stage->uses_dma;
    }

    if (uses_dma) {"""
    new = """        stage->PushUd(binding, push_data);
        buffer_stages.emplace_back(stage, binding);
        binding.unified += stage->buffers.size();
        binding.buffer += stage->buffers.size();
        BindTextures(*stage, binding);
        uses_dma |= stage->uses_dma;
    }
    for (auto& [stage, buffer_binding] : buffer_stages) {
        BindBuffers(*stage, buffer_binding, push_data);
    }

    if (uses_dma) {"""
    assert old in text
    text = text.replace(old, new)
    old = """        auto ssharp = sampler.GetSharp(stage);
        if (sampler.disable_aniso) {"""
    new = """        auto ssharp = sampler.GetSharp(stage);
        const auto sampled_image = stage.images[sampler.associated_image].GetSharp(stage);
        const auto sampled_format = sampled_image.GetNumberFmt();
        // Integer image formats cannot be filtered linearly in Vulkan. GCN
        // gather/load operations still consume integer texels from these images.
        if (sampled_format == AmdGpu::NumberFormat::Uint ||
            sampled_format == AmdGpu::NumberFormat::Sint) {
            ssharp.xy_mag_filter.Assign(AmdGpu::Filter::Point);
            ssharp.xy_min_filter.Assign(AmdGpu::Filter::Point);
            ssharp.mip_filter.Assign(AmdGpu::MipFilter::Point);
            ssharp.max_aniso.Assign(AmdGpu::AnisoRatio::One);
        }
        if (sampler.disable_aniso) {"""
    assert old in text
    return text.replace(old, new)


def patch_profile(text):
    old = """.needs_lds_barriers = instance.GetDriverID() == vk::DriverId::eNvidiaProprietary ||
                              instance.GetDriverID() == vk::DriverId::eMesaKosmicKrisp,"""
    # Accommodate the upstream spelling without changing unrelated profile fields.
    import re
    pattern = r'\.needs_lds_barriers = (.*?),(?=\n        \.needs_buffer_offsets)'
    def replace(m):
        return '.needs_lds_barriers = (' + m[1] + ') ||\n                              !instance.IsSubgroupSize64Supported(),'
    text, n = re.subn(pattern, replace, text, flags=re.S)
    assert n, 'missing LDS profile policy'
    return text


def patch_integer(text):
    for signed in ['S', 'U']:
        old = f'    const Id result{{ctx.OpBitField{signed}Extract(ctx.U32[1], base, offset, count)}};'
        new = f"""    // GCN truncates a field at the end of the source register. SPIR-V
    // requires offset+count to stay within the operand's bit width.
    const Id remaining{{ctx.OpISub(ctx.U32[1], ctx.ConstU32(32U), offset)}};
    const Id safe_count{{ctx.OpUMin(ctx.U32[1], count, remaining)}};
    const Id result{{ctx.OpBitField{signed}Extract(ctx.U32[1], base, offset, safe_count)}};"""
        assert old in text
        text = text.replace(old, new)
    return text


def generate(root, upstream, project):
    root, upstream, project = map(Path, [root, upstream, project])
    for rel, patch in [('video_core/renderer_vulkan/vk_rasterizer.cpp', patch_rasterizer),
                       ('video_core/renderer_vulkan/vk_pipeline_cache.cpp', patch_profile)]:
        p = root / 'src' / rel
        p.write_text(patch(p.read_text()))
    rel = 'shader_recompiler/backend/spirv/emit_spirv_integer.cpp'
    p = root / 'src' / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(patch_integer((upstream / 'src' / rel).read_text()))
    rel = 'shader_recompiler/ir/passes/shared_memory_barrier_pass.cpp'
    p = root / 'src' / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text((project / 'renderer/switch_videocore/patches/t106_shared_memory_barrier_pass.cpp').read_text())
