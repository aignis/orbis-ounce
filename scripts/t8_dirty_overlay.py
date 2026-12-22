# Overlay XXH3 per-4KiB-page dirty scanner (R1-R4); upstream inputs remain unchanged.
from pathlib import Path


def _replace_all(text, old, new, expected_count, label):
    count = text.count(old)
    assert count == expected_count, (label, f"expected {expected_count}, got {count}", old[:120])
    return text.replace(old, new)


def generate(root, u):
    # 1. liverpool.h: GPU thread readiness + AdvanceDirtyGen()
    p = root / 'include/video_core/amdgpu/liverpool.h'
    s = p.read_text()
    s = _replace_all(
        s,
        '    void BindRasterizer(Vulkan::Rasterizer* rasterizer_) {\n        rasterizer = rasterizer_;\n    }',
        '''    void BindRasterizer(Vulkan::Rasterizer* rasterizer_) {
        rasterizer = rasterizer_;
    }

    bool IsOnGpuThread() const noexcept {
        return gpu_id_ready.load(std::memory_order_acquire) &&
               std::this_thread::get_id() == gpu_id;
    }

    void AdvanceDirtyGen();''',
        1,
        'liverpool.h BindRasterizer',
    )
    s = _replace_all(
        s,
        '    bool cp_processing{}, cp_stopped{};',
        '    bool cp_processing{}, cp_stopped{};\n    std::atomic<bool> gpu_id_ready{false};',
        1,
        'liverpool.h gpu_id_ready',
    )
    p.write_text(s)

    # 2. liverpool.cpp: set gpu_id_ready, implement AdvanceDirtyGen, advance g_gen at every PM4 boundary
    p = root / 'src/video_core/amdgpu/liverpool.cpp'
    s = p.read_text()
    s = _replace_all(
        s,
        '    gpu_id = std::this_thread::get_id();',
        '    gpu_id = std::this_thread::get_id();\n    gpu_id_ready.store(true, std::memory_order_release);',
        2,
        'liverpool.cpp gpu_id_ready',
    )
    s = _replace_all(
        s,
        '#define YIELD_GFX() YIELD(dcb_task_name)\n#define YIELD_ASC(id) YIELD(acb_task_name[id])',
        '#define YIELD_GFX() do { YIELD(dcb_task_name); AdvanceDirtyGen(); } while (0)\n#define YIELD_ASC(id) do { YIELD(acb_task_name[id]); AdvanceDirtyGen(); } while (0)',
        2,
        'liverpool.cpp YIELD macros',
    )
    s = _replace_all(
        s,
        'void Liverpool::Process(std::stop_token stoken) {',
        'void Liverpool::AdvanceDirtyGen() {\n    if (rasterizer) {\n        rasterizer->GetDirtyScanner().AdvanceGen();\n    }\n}\n\nvoid Liverpool::Process(std::stop_token stoken) {',
        2,
        'liverpool.cpp AdvanceDirtyGen def',
    )
    s = _replace_all(
        s,
        'Liverpool::Task Liverpool::ProcessGraphics(std::span<const u32> dcb, std::span<const u32> ccb) {\n    FIBER_ENTER(dcb_task_name);',
        'Liverpool::Task Liverpool::ProcessGraphics(std::span<const u32> dcb, std::span<const u32> ccb) {\n    FIBER_ENTER(dcb_task_name);\n    AdvanceDirtyGen();',
        2,
        'liverpool.cpp ProcessGraphics entry',
    )
    s = _replace_all(
        s,
        'Liverpool::Task Liverpool::ProcessCompute(std::span<const u32> acb, u32 vqid) {\n    FIBER_ENTER(acb_task_name[vqid]);',
        'Liverpool::Task Liverpool::ProcessCompute(std::span<const u32> acb, u32 vqid) {\n    FIBER_ENTER(acb_task_name[vqid]);\n    AdvanceDirtyGen();',
        2,
        'liverpool.cpp ProcessCompute entry',
    )
    s = _replace_all(
        s,
        '''                if (vo_port->IsVoLabel(wait_addr) &&
                    num_submits == mapped_queues[GfxQueueId].submits.size()) {
                    vo_port->WaitVoLabel([&] { return wait_reg_mem->Test(regs.reg_array); });
                    break;
                }
                while (!wait_reg_mem->Test(regs.reg_array)) {
                    YIELD_GFX();
                }
                break;''',
        '''                if (vo_port->IsVoLabel(wait_addr) &&
                    num_submits == mapped_queues[GfxQueueId].submits.size()) {
                    vo_port->WaitVoLabel([&] { return wait_reg_mem->Test(regs.reg_array); });
                    AdvanceDirtyGen();
                    break;
                }
                while (!wait_reg_mem->Test(regs.reg_array)) {
                    YIELD_GFX();
                }
                AdvanceDirtyGen();
                break;''',
        2,
        'liverpool.cpp gfx WaitRegMem',
    )
    s = _replace_all(
        s,
        '''        case PM4ItOpcode::WaitRegMem: {
            const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
            ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
            while (!wait_reg_mem->Test(regs.reg_array)) {
                YIELD_ASC(vqid);
            }
            break;
        }''',
        '''        case PM4ItOpcode::WaitRegMem: {
            const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
            ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
            while (!wait_reg_mem->Test(regs.reg_array)) {
                YIELD_ASC(vqid);
            }
            AdvanceDirtyGen();
            break;
        }''',
        2,
        'liverpool.cpp compute WaitRegMem',
    )
    s = _replace_all(
        s,
        '                const auto skip = *cond_exec->Address() == false;',
        '                const auto skip = *cond_exec->Address() == false;\n                AdvanceDirtyGen();',
        2,
        'liverpool.cpp CondExec',
    )
    p.write_text(s)

    # 3. vk_rasterizer.h: declare DirtyScanner BEFORE PageManager, BufferCache, TextureCache
    p = root / 'include/video_core/renderer_vulkan/vk_rasterizer.h'
    p.parent.mkdir(parents=True, exist_ok=True)
    s = (u / 'src/video_core/renderer_vulkan/vk_rasterizer.h').read_text()
    s = _replace_all(
        s,
        '#include "video_core/buffer_cache/buffer_cache.h"',
        '#include "t8_dirty_scanner.h"\n#include "video_core/buffer_cache/buffer_cache.h"',
        1,
        'vk_rasterizer.h include',
    )
    s = _replace_all(
        s,
        '    [[nodiscard]] VideoCore::TextureCache& GetTextureCache() noexcept {\n        return texture_cache;\n    }',
        '''    [[nodiscard]] VideoCore::TextureCache& GetTextureCache() noexcept {
        return texture_cache;
    }

    [[nodiscard]] VideoCore::DirtyScanner& GetDirtyScanner() noexcept {
        return dirty_scanner;
    }

    [[nodiscard]] const VideoCore::DirtyScanner& GetDirtyScanner() const noexcept {
        return dirty_scanner;
    }''',
        1,
        'vk_rasterizer.h getter',
    )
    s = _replace_all(
        s,
        '    VideoCore::PageManager page_manager;\n    VideoCore::BufferCache buffer_cache;\n    VideoCore::TextureCache texture_cache;',
        '    VideoCore::DirtyScanner dirty_scanner;\n    VideoCore::PageManager page_manager;\n    VideoCore::BufferCache buffer_cache;\n    VideoCore::TextureCache texture_cache;',
        1,
        'vk_rasterizer.h member order',
    )
    p.write_text(s)

    # 4. vk_rasterizer.cpp: bind DirtyScanner + forward UnmapMemory
    p = root / 'src/video_core/renderer_vulkan/vk_rasterizer.cpp'
    s = p.read_text()
    bind_snippet = '''    dirty_scanner.Bind(
        this,
        [](Rasterizer* r, VAddr a, u64 n) { return r->InvalidateMemory(a, n); },
        [](Rasterizer* r, VAddr a, u64 n) {
            return r->GetBufferCache().IsRegionGpuModified(a, n) ||
                   r->GetTextureCache().HasGpuModifiedImageInRegion(a, n);
        },
        liverpool_,
        [](const void* ctx) { return static_cast<const AmdGpu::Liverpool*>(ctx)->IsOnGpuThread(); });
    buffer_cache.SetDirtyScanner(&dirty_scanner);
    texture_cache.SetDirtyScanner(&dirty_scanner);'''
    s = _replace_all(
        s,
        '    if (!EmulatorSettings.IsNullGPU()) {\n        liverpool->BindRasterizer(this);\n    }',
        bind_snippet + '\n    if (!EmulatorSettings.IsNullGPU()) {\n        liverpool->BindRasterizer(this);\n    }',
        2,
        'vk_rasterizer.cpp ctor bind',
    )
    s = _replace_all(
        s,
        'void Rasterizer::UnmapMemory(VAddr addr, u64 size) {\n    buffer_cache.InvalidateMemory(addr, size);',
        'void Rasterizer::UnmapMemory(VAddr addr, u64 size) {\n    dirty_scanner.OnUnmap(addr, size);\n    buffer_cache.InvalidateMemory(addr, size);',
        2,
        'vk_rasterizer.cpp UnmapMemory',
    )
    p.write_text(s)

    # 5. page_manager.cpp (Switch no-op bridge): forward OnGpuUnmap to dirty_scanner.OnUnmap
    p = root / 'src/video_core/page_manager.cpp'
    s = p.read_text()
    s = _replace_all(
        s,
        '#include "video_core/page_manager.h"\nnamespace VideoCore {\nstruct PageManager::Impl{};',
        '#include "video_core/page_manager.h"\n#include "video_core/renderer_vulkan/vk_rasterizer.h"\nnamespace VideoCore {\nstruct PageManager::Impl{ Vulkan::Rasterizer* rasterizer{}; };',
        1,
        'page_manager.cpp Impl',
    )
    s = _replace_all(
        s,
        'PageManager::PageManager(Vulkan::Rasterizer*):impl(std::make_unique<Impl>()){explicit_tracking();}',
        'PageManager::PageManager(Vulkan::Rasterizer* r):impl(std::make_unique<Impl>(Impl{r})){explicit_tracking();}',
        1,
        'page_manager.cpp ctor',
    )
    s = _replace_all(
        s,
        'void PageManager::OnGpuUnmap(VAddr,size_t){}',
        'void PageManager::OnGpuUnmap(VAddr addr,size_t size){if(impl && impl->rasterizer)impl->rasterizer->GetDirtyScanner().OnUnmap(addr,size);}',
        1,
        'page_manager.cpp OnGpuUnmap',
    )
    p.write_text(s)

    # 6. buffer_cache.h: DirtyScanner pointer
    p = root / 'include/video_core/buffer_cache/buffer_cache.h'
    p.parent.mkdir(parents=True, exist_ok=True)
    s = (u / 'src/video_core/buffer_cache/buffer_cache.h').read_text()
    s = _replace_all(
        s,
        'class PageManager;',
        'class PageManager;\nclass DirtyScanner;',
        1,
        'buffer_cache.h fwd',
    )
    s = _replace_all(
        s,
        '    /// Runs the garbage collector.\n    void RunGarbageCollector();',
        '    /// Runs the garbage collector.\n    void RunGarbageCollector();\n\n    void SetDirtyScanner(DirtyScanner* scanner) noexcept {\n        dirty_scanner = scanner;\n    }',
        1,
        'buffer_cache.h setter',
    )
    s = _replace_all(
        s,
        '    PageTable page_table;\n};',
        '    PageTable page_table;\n    DirtyScanner* dirty_scanner{};\n};',
        1,
        'buffer_cache.h member',
    )
    p.write_text(s)

    # 7. buffer_cache.cpp: SynchronizeBuffer first statement + UploadCopies staged hash (both branches)
    p = root / 'src/video_core/buffer_cache/buffer_cache.cpp'
    s = p.read_text()
    s = _replace_all(
        s,
        '#include "video_core/buffer_cache/buffer_cache.h"',
        '#include "t8_dirty_scanner.h"\n#include "video_core/buffer_cache/buffer_cache.h"',
        2,
        'buffer_cache.cpp include',
    )
    s = _replace_all(
        s,
        '''bool BufferCache::SynchronizeBuffer(Buffer& buffer, VAddr device_addr, u32 size, bool is_written,
                                    bool is_texel_buffer) {''',
        '''bool BufferCache::SynchronizeBuffer(Buffer& buffer, VAddr device_addr, u32 size, bool is_written,
                                    bool is_texel_buffer) {
    if (dirty_scanner) {
        dirty_scanner->Scan(device_addr, size);
    }''',
        2,
        'buffer_cache.cpp SynchronizeBuffer',
    )
    upload_hook = '''            memory->CopySparseMemory(device_addr, src_pointer, copy.size);
#ifdef T8_DIRTY_SCANNER_TEST
            if (dirty_scanner && dirty_scanner->after_copy_sparse_hook) {
                dirty_scanner->after_copy_sparse_hook(device_addr, copy.size);
            }
#endif
            if (dirty_scanner) {
                dirty_scanner->OnUploadStaged(device_addr, src_pointer, copy.size);
            }'''
    s = _replace_all(
        s,
        '            memory->CopySparseMemory(device_addr, src_pointer, copy.size);',
        upload_hook,
        4,  # 2 branches (staging + temp_buffer) x 2 (#ifdef __SWITCH__ + #else)
        'buffer_cache.cpp UploadCopies',
    )
    p.write_text(s)

    # 8. texture_cache.h: recursive_mutex (R1) + DirtyScanner pointer + HasGpuModifiedImageInRegion
    p = root / 'include/video_core/texture_cache/texture_cache.h'
    p.parent.mkdir(parents=True, exist_ok=True)
    s = (u / 'src/video_core/texture_cache/texture_cache.h').read_text()
    s = _replace_all(
        s,
        'class PageManager;',
        'class PageManager;\nclass DirtyScanner;',
        1,
        'texture_cache.h fwd',
    )
    s = _replace_all(
        s,
        '    /// Evicts any images that overlap the unmapped range.\n    void UnmapMemory(VAddr cpu_addr, size_t size);',
        '''    /// Evicts any images that overlap the unmapped range.
    void UnmapMemory(VAddr cpu_addr, size_t size);

    void SetDirtyScanner(DirtyScanner* scanner) noexcept {
        dirty_scanner = scanner;
    }

    [[nodiscard]] bool HasGpuModifiedImageInRegion(VAddr addr, size_t size);''',
        1,
        'texture_cache.h methods',
    )
    s = _replace_all(
        s,
        '    std::mutex mutex;',
        '    std::recursive_mutex mutex;',
        1,
        'texture_cache.h recursive_mutex',
    )
    s = _replace_all(
        s,
        '    tsl::robin_map<VAddr, MetaDataInfo> surface_metas;\n};',
        '    tsl::robin_map<VAddr, MetaDataInfo> surface_metas;\n    DirtyScanner* dirty_scanner{};\n};',
        1,
        'texture_cache.h member',
    )
    p.write_text(s)

    # Exercise the production expansion path without exposing it in production builds.
    p = root / 'include/video_core/texture_cache/texture_cache.h'
    s = p.read_text()
    needle = '    [[nodiscard]] bool HasGpuModifiedImageInRegion(VAddr addr, size_t size);'
    replacement = needle + '\n#ifdef T8_DIRTY_SCANNER_TEST\n    ImageId TestExpandImage(const ImageInfo& info, ImageId id) { return ExpandImage(info, id); }\n#endif'
    s = _replace_all(s, needle, replacement, 1, 'test expansion entry')
    p.write_text(s)

    # 9. texture_cache.cpp: RefreshImage first statement (before line 702 early return, R2) + HasGpuModifiedImageInRegion
    p = root / 'src/video_core/texture_cache/texture_cache.cpp'
    s = p.read_text()
    s = _replace_all(
        s,
        '#include "video_core/texture_cache/texture_cache.h"',
        '#include "t8_dirty_scanner.h"\n#include "video_core/texture_cache/texture_cache.h"',
        2,
        'texture_cache.cpp include',
    )
    s = _replace_all(
        s,
        'void TextureCache::RefreshImage(Image& image) {\n    if (False(image.flags & ImageFlagBits::Dirty) || image.info.num_samples > 1) {',
        '''bool TextureCache::HasGpuModifiedImageInRegion(VAddr addr, size_t size) {
    std::scoped_lock lock{mutex};
    bool found = false;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& img) {
        if (True(img.flags & ImageFlagBits::GpuModified) &&
            True(img.flags & ImageFlagBits::GpuContentWritten) && img.Overlaps(addr, size)) {
            found = true;
            return true;
        }
        return false;
    });
    return found;
}

void TextureCache::RefreshImage(Image& image) {
#ifdef T8_DIRTY_SCANNER_TEST
    if (t8_test_fresh_image_addr && t8_test_fresh_image_addr == image.info.guest_address) {
        ASSERT(True(image.flags & ImageFlagBits::GpuModified));
        ASSERT(False(image.flags & ImageFlagBits::GpuContentWritten));
        ASSERT(!HasGpuModifiedImageInRegion(image.info.guest_address, image.info.guest_size));
        ++t8_test_fresh_image_checks;
        t8_test_fresh_image_addr = 0;
    }
#endif
    if (dirty_scanner && image.info.guest_size > 0) {
        dirty_scanner->Scan(image.info.guest_address, image.info.guest_size);
    }
    if (False(image.flags & ImageFlagBits::Dirty) || image.info.num_samples > 1) {''',
        2,
        'texture_cache.cpp RefreshImage',
    )
    p.write_text(s)

    # Keep the provenance bit in the existing flags word, preserving Image ABI.
    p = root / 'include/video_core/texture_cache/image.h'
    s = (u / 'src/video_core/texture_cache/image.h').read_text()
    s = _replace_all(s, '    Registered = 1 << 6,', '    GpuContentWritten = 1 << 4, ///< GPU content may exist independently of guest memory\n    Registered = 1 << 6,', 1, 'image provenance flag')
    p.write_text(s)

    # A binding alone does not imply a GPU write: mark potentially written
    # resources only after a draw/dispatch was recorded, before bindings reset.
    p = root / 'include/video_core/renderer_vulkan/vk_rasterizer.h'
    s = p.read_text()
    old = '        for (auto& image_id : bound_images) {\n            texture_cache.GetImage(image_id).binding = {};'
    new = '        for (auto& image_id : bound_images) {\n            auto& image = texture_cache.GetImage(image_id);\n            if (True(image.flags & VideoCore::ImageFlagBits::GpuModified)) image.flags |= VideoCore::ImageFlagBits::GpuContentWritten;\n            image.binding = {};'
    s = _replace_all(s, old, new, 1, 'recorded GPU write provenance')
    p.write_text(s)

    # Copies and clears operate on already allocated images; retain provenance across copies.
    p = root / 'src/video_core/texture_cache/image.cpp'
    p.parent.mkdir(parents=True, exist_ok=True)
    s = (u / 'src/video_core/texture_cache/image.cpp').read_text()
    for sig in ['void Image::CopyImage(Image& src_image) {', 'void Image::CopyMip(Image& src_image, u32 mip, u32 slice) {', 'void Image::CopyImageWithBuffer(Image& src_image, vk::Buffer buffer, u64 offset) {']:
        s = _replace_all(s, sig, sig + '\n    flags |= ImageFlagBits::GpuContentWritten;\n    if (True(src_image.flags & ImageFlagBits::GpuModified)) flags |= ImageFlagBits::GpuModified;', 1, sig)
    sig = 'void Image::Clear(const vk::ClearValue& clear_value, const VideoCore::SubresourceRange& range) {'
    s = _replace_all(s, sig, sig + '\n    flags |= ImageFlagBits::GpuContentWritten;', 1, 'clear provenance')
    s = _replace_all(s,
        '    flags |= VideoCore::ImageFlagBits::GpuModified;\n    flags &= ~VideoCore::ImageFlagBits::Dirty;',
        '    flags |= VideoCore::ImageFlagBits::GpuModified | VideoCore::ImageFlagBits::GpuContentWritten;\n    flags &= ~VideoCore::ImageFlagBits::Dirty;', 1, 'resolve provenance')
    p.write_text(s)

    # Depth/stencil copy records a direct image write outside ResetBindings.
    p = root / 'src/video_core/renderer_vulkan/vk_rasterizer.cpp'
    s = p.read_text()
    old = '                                        vk::ImageLayout::eTransferDstOptimal, region);\n\n    ScopeMarkerEnd();'
    new = '                                        vk::ImageLayout::eTransferDstOptimal, region);\n    write_image.flags |= VideoCore::ImageFlagBits::GpuModified | VideoCore::ImageFlagBits::GpuContentWritten;\n\n    ScopeMarkerEnd();'
    s = _replace_all(s, old, new, 2, 'depth stencil copy provenance')
    p.write_text(s)

    # Multisample reinterpretation writes real GPU content into the replacement image.
    p = root / 'src/video_core/texture_cache/texture_cache.cpp'
    s = p.read_text()
    old = '            blit_helper.ReinterpretColorAsMsDepth(\n'
    s = _replace_all(s, old, '            new_image.flags |= ImageFlagBits::GpuContentWritten;\n            if (True(cache_image.flags & ImageFlagBits::GpuModified)) new_image.flags |= ImageFlagBits::GpuModified;\n' + old, 2, 'multisample reinterpretation provenance')
    p.write_text(s)
