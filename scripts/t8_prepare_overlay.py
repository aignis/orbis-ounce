"""Generate explicit Switch-only host bridges from pristine f952; do not edit T5."""
from pathlib import Path
import difflib,json,shutil,re,os
root=Path(os.environ.get('T8_OVERLAY_ROOT', str(Path.home()/'e3-t8-videocore-20261123')));u=Path.home()/'e3-t5-f952-20261123/upstream';inc=root/'include';src=root/'src';patch=[]
def save(rel,text):
 if rel=='video_core/renderer_vulkan/vk_rasterizer.h':
  helper='''inline vk::AccessFlags2 SelectForceGeneralAccessMask(bool is_target) {
    return vk::AccessFlagBits2::eShaderRead |
           (is_target ? vk::AccessFlagBits2::eColorAttachmentWrite |
                            vk::AccessFlagBits2::eColorAttachmentRead
                      : vk::AccessFlagBits2::eShaderWrite);
}
'''
  text=text.replace('namespace Vulkan {','namespace Vulkan {\n'+helper,1)
 dest=(src/rel if rel.endswith('.cpp') else inc/rel);dest.parent.mkdir(parents=True,exist_ok=True);dest.write_text(text)
 original=u/'src'/rel
 if original.exists():patch.extend(difflib.unified_diff(original.read_text().splitlines(True),text.splitlines(True),fromfile='a/src/'+rel,tofile='b/src/'+rel))
def switch(rel,text):
 original=(u/'src'/rel).read_text()
 if rel=='video_core/renderer_vulkan/vk_rasterizer.h':
  helper='''namespace Vulkan {
inline vk::AccessFlags2 SelectForceGeneralAccessMask(bool is_target) {
    return vk::AccessFlagBits2::eShaderRead |
           (is_target ? vk::AccessFlagBits2::eColorAttachmentWrite |
                            vk::AccessFlagBits2::eColorAttachmentRead
                      : vk::AccessFlagBits2::eShaderWrite);
}
} // namespace Vulkan
'''
  text=text.replace('namespace Vulkan {',helper+'\nnamespace Vulkan {',1)
  original=original.replace('namespace Vulkan {',helper+'\nnamespace Vulkan {',1)
 if rel=='video_core/renderer_vulkan/vk_rasterizer.cpp':
  access_old='''vk::AccessFlagBits2::eShaderRead |
                                  (image.info.props.is_depth
                                       ? vk::AccessFlagBits2::eDepthStencilAttachmentWrite
                                       : vk::AccessFlagBits2::eColorAttachmentWrite |
                                             vk::AccessFlagBits2::eColorAttachmentRead)'''
  access_new='''SelectForceGeneralAccessMask(image.binding.is_target)'''
  assert original.count(access_old)==1
  original=original.replace(access_old,access_new)
 save(rel,'#ifdef __SWITCH__\n'+text+'\n#else\n'+original+'\n#endif\n')
# Plain captured VideoOut ABI declarations; no PC Asio event-loop backend.
x=(u/'src/core/libraries/kernel/equeue.h').read_text();a=x.index('namespace Libraries::Kernel {');b=x.index('struct EqueueEvent {',a)
switch('core/libraries/kernel/equeue.h','#pragma once\n#include "common/types.h"\n'+x[a:b]+'\n}\n')
x=(u/'src/common/rdtsc.h').read_text();x=x.replace('mrs %0, cntvct_el0','mrs %0, cntpct_el0');switch('common/rdtsc.h',x)
switch('video_core/renderer_vulkan/vk_rasterizer.h',(u/'src/video_core/renderer_vulkan/vk_rasterizer.h').read_text())
switch('sdl_window.h','''#pragma once
#include "common/types.h"
struct NWindow;
extern "C" NWindow* nwindowGetDefault(void);
namespace Frontend {
enum class WindowSystemType:u8 {Headless,Switch,Windows,X11,Wayland,Metal};
// Compatibility spelling only: no SDL implementation or ImGui dependency.
struct WindowSDL {
 u32 width=1920,height=1080;NWindow* nwindow=nwindowGetDefault();
 struct Info {WindowSystemType type=WindowSystemType::Switch;};
 Info GetWindowInfo()const{return {};}
 u32 GetWidth()const{return width;}u32 GetHeight()const{return height;}
};
}
''')
switch('video_core/page_manager.cpp','''#include <cstdio>
#include "video_core/page_manager.h"
namespace VideoCore {
struct PageManager::Impl{};
static void explicit_tracking(){static const bool once=[]{std::fprintf(stderr,"T8 PageManager explicit tracking: no recoverable traps\\n");return true;}();(void)once;}
PageManager::PageManager(Vulkan::Rasterizer*):impl(std::make_unique<Impl>()){explicit_tracking();}
PageManager::~PageManager()=default;
void PageManager::OnGpuMap(VAddr,size_t){}
void PageManager::OnGpuUnmap(VAddr,size_t){}
template<bool track>void PageManager::UpdatePageWatchers(VAddr,u64)const{}
template<bool track,bool read>void PageManager::UpdatePageWatchersForRegion(VAddr,RegionBits&)const{}
template void PageManager::UpdatePageWatchers<true>(VAddr,u64)const;
template void PageManager::UpdatePageWatchers<false>(VAddr,u64)const;
template void PageManager::UpdatePageWatchersForRegion<true,true>(VAddr,RegionBits&)const;
template void PageManager::UpdatePageWatchersForRegion<true,false>(VAddr,RegionBits&)const;
template void PageManager::UpdatePageWatchersForRegion<false,true>(VAddr,RegionBits&)const;
template void PageManager::UpdatePageWatchersForRegion<false,false>(VAddr,RegionBits&)const;
}
''')
for rel in ['video_core/renderer_vulkan/vk_instance.cpp','video_core/renderer_vulkan/vk_scheduler.cpp','video_core/renderer_vulkan/vk_swapchain.cpp']:
 x=(u/'src'/rel).read_text();x=re.sub(r'#include "imgui/[^"\n]+"','',x)
 # Remove only standalone frontend lifecycle callbacks; no GCN/render state changes.
 x=x.replace('    ImGui::Core::Shutdown(GetDevice());','').replace('    ImGui::Core::TextureManager::Submit();','').replace('    ImGui::Core::Initialize(instance, window, image_count, surface_format.format);','')
 x=re.sub(r'    ImGui::Core::OnSurfaceFormatChange\([^;]+;','',x,flags=re.S)
 switch(rel,x)
rel='video_core/renderer_vulkan/vk_platform.cpp';x=(u/'src'/rel).read_text();a=x.index('// Include the vulkan platform specific header');b=x.index('#include <vector>',a);x=x[:a]+'#define VK_USE_PLATFORM_VI_NN\n'+x[b:]
a=x.index('    const auto& window_info =');b=x.index('\n}',a);x=x[:a]+'''    const VkViSurfaceCreateInfoNN info{VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN,nullptr,0,emu_window.nwindow};
    const auto create=reinterpret_cast<PFN_vkCreateViSurfaceNN>(vkGetInstanceProcAddr(VkInstance(instance),"vkCreateViSurfaceNN"));
    ASSERT_MSG(create,"VK_NN_vi_surface unavailable");VkSurfaceKHR surface{};
    const auto rc=create(VkInstance(instance),&info,nullptr,&surface);
    ASSERT_MSG(rc==VK_SUCCESS,"VI surface failed {}",int(rc));return vk::SurfaceKHR(surface);'''+x[b:]
x=x.replace('    switch (window_type) {','    switch (window_type) {\n    case Frontend::WindowSystemType::Switch: extensions.push_back(VK_NN_VI_SURFACE_EXTENSION_NAME);break;',1)
x=x.replace('namespace Vulkan {','extern \"C\" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance,const char*);\nnamespace Vulkan {',1)
x=x.replace('    static vk::detail::DynamicLoader dl;\n    VULKAN_HPP_DEFAULT_DISPATCHER.init(\n        dl.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr"));','    VULKAN_HPP_DEFAULT_DISPATCHER.init(&vkGetInstanceProcAddr);')
switch(rel,x)

project=Path(__file__).resolve().parents[1]
for f in (project/'renderer/switch_videocore/include').rglob('*.h'):
 text=f.read_text()
 if f.name=='vk_rasterizer.h':
  helper='''\nnamespace Vulkan {\ninline vk::AccessFlags2 SelectForceGeneralAccessMask(bool is_target) {\n    return vk::AccessFlagBits2::eShaderRead |\n           (is_target ? vk::AccessFlagBits2::eColorAttachmentWrite |\n                            vk::AccessFlagBits2::eColorAttachmentRead\n                      : vk::AccessFlagBits2::eShaderWrite);\n}\n} // namespace Vulkan\n'''
  text=text.replace('namespace Vulkan {',helper+'\nnamespace Vulkan {',1)
 dest=inc/f.relative_to(project/'renderer/switch_videocore/include');dest.parent.mkdir(parents=True,exist_ok=True);dest.write_text(text)
# Only guest address APIs, never command-header/mapped GPU host pointer casts.
for rel in ['video_core/amdgpu/pm4_cmds.h','video_core/amdgpu/regs_shader.h']:
 x=(u/'src'/rel).read_text()
 if rel.endswith('pm4_cmds.h'):
  x=x.replace('std::bit_cast<T>(', 'T8::GuestCast<T>(').replace('reinterpret_cast<T>(', 'T8::GuestCast<T>(').replace('reinterpret_cast<T*>(', 'T8::GuestCast<T*>(').replace('std::bit_cast<bool*>(', 'T8::GuestCast<bool*>(')
 else:x=x.replace('std::bit_cast<T>(address << 8)','T8::GuestCast<T>(address << 8)')
 switch(rel,x)
changes={
 'shader_recompiler/params.h': [('return reinterpret_cast<VAddr>(code.data());','return T8::GuestOffset(code.data());')],
 'video_core/buffer_cache/buffer_cache.cpp': [('std::bit_cast<u32*>(address)','T8::GuestCast<u32*>(address)'),('std::bit_cast<void*>(dst)','T8::GuestCast<void*>(dst)'),('std::bit_cast<void*>(src)','T8::GuestCast<void*>(src)')],
 'video_core/texture_cache/texture_cache.cpp': [('std::bit_cast<u8*>(image.info.guest_address)','T8::GuestCast<u8*>(image.info.guest_address)')],
 'video_core/renderer_vulkan/vk_rasterizer.cpp': [
  ('reinterpret_cast<float*>(buf0.base_address)','T8::GuestCast<float*>(buf0.base_address)'),
  ('''vk::AccessFlagBits2::eShaderRead |
                                  (image.info.props.is_depth
                                       ? vk::AccessFlagBits2::eDepthStencilAttachmentWrite
                                       : vk::AccessFlagBits2::eColorAttachmentWrite |
                                             vk::AccessFlagBits2::eColorAttachmentRead)''',
   '''SelectForceGeneralAccessMask(image.binding.is_target)'''),
],
 'video_core/renderer_vulkan/vk_shader_hle.cpp': [('reinterpret_cast<const CopyShaderControl*>(ctl_buf_sharp.base_address)','T8::GuestCast<const CopyShaderControl*>(ctl_buf_sharp.base_address)')],
 'shader_recompiler/info.h': [('reinterpret_cast<const u32*>(VAddr(base) & 0xFFFFFFFFFFFFULL)','T8::GuestCast<const u32*>(VAddr(base) & 0xFFFFFFFFFFFFULL)'),('reinterpret_cast<TessellationDataConstantBuffer*>(tess_constants_addr)','T8::GuestCast<TessellationDataConstantBuffer*>(tess_constants_addr)')],
}
for rel,pairs in changes.items():
 x=(u/'src'/rel).read_text()
 for old,new in pairs:
  assert old in x,(rel,old);x=x.replace(old,new)
 switch(rel,x)
x=(u/'externals/sirit/include/sirit/sirit.h').read_text().replace('#include <unordered_set>','#include <set>').replace('std::unordered_set<std::string> extensions;','std::set<std::string> extensions;').replace('std::unordered_set<spv::Capability> capabilities;','std::set<spv::Capability> capabilities;')
dest=inc/'sirit/sirit.h';dest.parent.mkdir(parents=True,exist_ok=True);dest.write_text(x)
rel='shader_recompiler/backend/spirv/spirv_emit_context.cpp';x=(u/'src'/rel).read_text()
pairs=[('''            const Id ptr{OpAccessChain(TypePointer(spv::StorageClass::PushConstant, U32[1]),
                                       push_data_block, ConstU32(PushData::BufSizeIndex),
                                       ConstU32(buffer.binding))};''','''            const Id ptr_type{TypePointer(spv::StorageClass::PushConstant, U32[1])};
            const Id size_index{ConstU32(PushData::BufSizeIndex)};
            const Id binding_index{ConstU32(buffer.binding)};
            const Id ptr{OpAccessChain(ptr_type, push_data_block, size_index, binding_index)};'''),('''        const Id ptr{OpAccessChain(TypePointer(spv::StorageClass::PushConstant, U32[1]),
                                   push_data_block, ConstU32(half), ConstU32(comp))};''','''        const Id ptr_type{TypePointer(spv::StorageClass::PushConstant, U32[1])};
        const Id half_index{ConstU32(half)};
        const Id comp_index{ConstU32(comp)};
        const Id ptr{OpAccessChain(ptr_type, push_data_block, half_index, comp_index)};''')]
for index,(old,new) in enumerate(pairs):
 if index==0 and old not in x:
  assert 'ConstU32(PushData::BufSizeIndex)' not in x  # f952 has no later buffer-size path
  continue
 assert old in x,'deterministic expression missing';x=x.replace(old,new)
switch(rel,x)

# Explicit CPU-write invalidation replaces page-fault notifications for PM4 writes.
rel='video_core/amdgpu/liverpool.cpp';x=(u/'src'/rel).read_text()
old='                    std::memcpy(address, write_data->data, data_size);'
assert old in x
x=x.replace(old,old+'\n                    if(rasterizer)rasterizer->InvalidateMemory(write_data->Address<VAddr>(),data_size);')
old='[](void* address, u64 data, u32 num_bytes) {'
assert x.count(old)==2
x=x.replace(old,'[this](void* address, u64 data, u32 num_bytes) {')
old='                        memcpy(address, &data, num_bytes);\n                    }'
assert x.count(old)==1
x=x.replace(old,old+'\n                    if(rasterizer)rasterizer->InvalidateMemory(T8::GuestOffset(address),num_bytes);')
old='                            memcpy(address, &data, num_bytes);\n                        }'
assert x.count(old)==1
x=x.replace(old,old+'\n                        if(rasterizer)rasterizer->InvalidateMemory(T8::GuestOffset(address),num_bytes);')
switch(rel,x)

# Optional debug naming must not call a null device dispatch entry on OunceVK.
rel='video_core/renderer_vulkan/vk_platform.h';x=(u/'src'/rel).read_text()
old='    const vk::DebugUtilsObjectNameInfoEXT name_info = {'
assert x.count(old)==1
x=x.replace(old,'    if(!VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT)return;\n'+old)
switch(rel,x)
(root/'switch-host-bridges.patch').write_text(''.join(patch));print('overlay generated',len(patch),'diff lines')

# Full SRT analysis and interpreter shared with diagnostic PC builds.
from t8_srt_overlay import generate
generate(u,save)
(root/'switch-host-bridges.patch').write_text(''.join(patch))

# Fetch shader pointers are guest offsets, including when the arena is relocated.
rel='shader_recompiler/frontend/fetch_shader.cpp';x=(u/'src'/rel).read_text()
x=x.replace('    const u32* code;\n    std::memcpy(&code, &info.user_data[sgpr_base], sizeof(code));\n    return code;', '    if (sgpr_base >= info.user_data.size() || info.user_data.size() - sgpr_base < 2)\n        throw std::runtime_error("fetch shader SGPR pair outside user data");\n    u64 address{};\n    std::memcpy(&address, &info.user_data[sgpr_base], sizeof(address));\n    if (!address || (address & 3) || !T8::Mapped(address, sizeof(u32)))\n        throw std::runtime_error("fetch shader address is null, unaligned or unmapped");\n    return reinterpret_cast<const u32*>(T8::GuestToHost(address, sizeof(u32)));')
x=x.replace('    GcnCodeSlice code_slice(code, code + std::numeric_limits<u32>::max());', '    const auto address = T8::GuestOffset(code);\n    u64 end = address;\n    for (const auto range : T8::mapped)\n        if (range.begin <= address && address < range.end) end = std::max(end, range.end);\n    end = std::min(end, T8::guest_size);\n    GcnCodeSlice code_slice(code, code + (end - address) / sizeof(u32));')
switch(rel,x)
(root/'switch-host-bridges.patch').write_text(''.join(patch))

def switch_or_pc_cache(rel,text):
 save(rel,'#if defined(__SWITCH__) || defined(ME1_PC_PIPELINE_CACHE_OVERLAY)\n'+text+'\n#else\n'+(u/'src'/rel).read_text()+'\n#endif\n')

# Resilient deserialization: throw std::runtime_error instead of ASSERT/OOM on truncated/corrupted cache blobs.
rel='common/serdes.h';x=(u/'src'/rel).read_text()
x=x.replace('#include <vector>','#include <stdexcept>\n#include <vector>')
x=x.replace('''        ASSERT_MSG(offset + size <= container.size(),
                   "Invalid or corrupted deserialization container/shader cache");''',
'''        if (size > container.size() - offset) {
            throw std::runtime_error("Invalid or corrupted deserialization container/shader cache");
        }''')
x=x.replace('''        ASSERT_MSG(ar.offset + size <= ar.container.size(),
                   "Invalid or corrupted deserialization container/shader cache");''',
'''        if (size > ar.container.size() - ar.offset) {
            throw std::runtime_error("Invalid or corrupted deserialization container/shader cache");
        }''')
x=x.replace('''        size_t num_elements{};
        Read(num_elements);
        for (int i = 0; i < num_elements; ++i) {''',
'''        size_t num_elements{};
        Read(num_elements);
        if (num_elements > ar.container.size() - ar.offset) {
            throw std::runtime_error("Corrupted vector length in shader cache");
        }
        for (size_t i = 0; i < num_elements; ++i) {''')
x=x.replace('''        size_t length{};
        Read(length);
        s.resize(length);''',
'''        size_t length{};
        Read(length);
        if (length > ar.container.size() - ar.offset) {
            throw std::runtime_error("Corrupted string length in shader cache");
        }
        s.resize(length);''')
switch_or_pc_cache(rel,x)

# cache_storage.cpp: atomic num_requests, drain queue in Close(), atomic WriteVector, resilient LoadVector/ForEachBlob.
rel='video_core/cache_storage.cpp';x=(u/'src'/rel).read_text()
x=x.replace('#include <condition_variable>','#include <atomic>\n#include <chrono>\n#include <condition_variable>\n#include <cstdlib>\n#include <thread>')
x=x.replace('u32 num_requests{};','std::atomic<u32> num_requests{};\nbool t8_use_archive() {\n#ifndef __SWITCH__\n    if (const char* env = std::getenv("ME1_T8_CACHE_DIR"); env && *env) return false;\n#endif\n    return EmulatorSettings.IsPipelineCacheArchived();\n}')
x=x.replace('EmulatorSettings.IsPipelineCacheArchived()','t8_use_archive()')
x=x.replace('return t8_use_archive();','return EmulatorSettings.IsPipelineCacheArchived();')
assert 'return t8_use_archive();' not in x
x=x.replace('Common::CondvarWait(request_cv, lk, stoken, [&] { return num_requests; });','Common::CondvarWait(request_cv, lk, stoken, [&] { return num_requests.load() != 0; });')
x=x.replace('while (num_requests) {','while (num_requests.load() != 0) {')
x=x.replace('''        cache_path = GetUserPath(PathType::CacheDir) / game_info.GameSerial();''',
'''        std::filesystem::path base_dir = GetUserPath(PathType::CacheDir);
#ifndef __SWITCH__
        if (const char* env = std::getenv("ME1_T8_CACHE_DIR"); env && *env) {
            base_dir = std::filesystem::path(env);
        }
#endif
        cache_path = base_dir / game_info.GameSerial();''')
x=x.replace('''    io_worker.request_stop();
    io_worker.join();''',
'''    for (;;) {
        bool drained = false;
        {
            std::scoped_lock lock{m_request};
            drained = req_queue.empty() && (num_requests.load() == 0);
        }
        if (drained) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    io_worker.request_stop();
    io_worker.join();''')
x=x.replace('''                using namespace Common::FS;
                const auto file = IOFile{path, FileAccessMode::Create};
                file.Write(v);''',
'''                using namespace Common::FS;
                auto tmp = path;
                tmp += ".tmp";
                {
                    const auto file = IOFile{tmp, FileAccessMode::Create};
                    file.Write(v);
                }
                std::error_code ec;
                std::filesystem::remove(path, ec);
                std::filesystem::rename(tmp, path, ec);''')
x=x.replace('''        const auto file = IOFile{path, FileAccessMode::Read};
        v.resize(file.GetSize() / sizeof(T));
        file.Read(v);''',
'''        const auto file = IOFile{path, FileAccessMode::Read};
        if (!file.IsOpen()) {
            v.clear();
            return;
        }
        const size_t sz = file.GetSize();
        if (!sz || (sz % sizeof(T)) != 0) {
            LOG_WARNING(Render, "Discarding truncated cache blob {} (size={})", path.string(), sz);
            v.clear();
            return;
        }
        v.resize(sz / sizeof(T));
        if (file.Read(v) != v.size()) {
            LOG_WARNING(Render, "Short read on cache blob {}", path.string());
            v.clear();
            return;
        }
        if constexpr (sizeof(T) == 4) {
            if (type == BlobType::ShaderBinary && (v.size() < 5 || v[0] != 0x07230203u)) {
                LOG_WARNING(Render, "Discarding invalid SPIR-V cache blob {}", path.string());
                v.clear();
                return;
            }
        }''')
x=x.replace('''        for (const auto& file_name : std::filesystem::directory_iterator{cache_path}) {
            if (file_name.path().extension().string().ends_with(ext)) {
                using namespace Common::FS;
                const auto& file = IOFile{file_name, FileAccessMode::Read};
                if (file.IsOpen()) {
                    std::vector<u8> data(file.GetSize());
                    file.Read(data);
                    func(std::move(data));
                }
            }
        }''',
'''        const std::string dot_ext = "." + ext;
        for (const auto& file_name : std::filesystem::directory_iterator{cache_path}) {
            if (file_name.path().extension().string() == dot_ext) {
                using namespace Common::FS;
                const auto& file = IOFile{file_name, FileAccessMode::Read};
                if (file.IsOpen()) {
                    const size_t sz = file.GetSize();
                    if (!sz) {
                        LOG_WARNING(Render, "Skipping empty cache file {}", file_name.path().string());
                        continue;
                    }
                    std::vector<u8> data(sz);
                    if (file.Read(data) != sz) {
                        LOG_WARNING(Render, "Skipping short-read cache file {}", file_name.path().string());
                        continue;
                    }
                    func(std::move(data));
                }
            }
        }''')
switch_or_pc_cache(rel,x)

# vk_pipeline_cache.h: expose Handle() for shutdown VkPipelineCache persistence.
rel='video_core/renderer_vulkan/vk_pipeline_cache.h';x=(u/'src'/rel).read_text()
old_h='''    [[nodiscard]] bool IsPipelineCacheDirty() const {
        return num_new_pipelines > 0;
    }'''
new_h='''    [[nodiscard]] bool IsPipelineCacheDirty() const {
        return num_new_pipelines > 0;
    }

public:
    [[nodiscard]] vk::PipelineCache Handle() const {
        return *pipeline_cache;
    }'''
assert x.count(old_h)==1
x=x.replace(old_h,new_h)
switch_or_pc_cache(rel,x)

# vk_pipeline_cache.cpp: create VkPipelineCache BEFORE WarmUp() and validate vkpc.bin header/UUID.
rel='video_core/renderer_vulkan/vk_pipeline_cache.cpp';x=(u/'src'/rel).read_text()
x='#include <cstdio>\n#include <cstdlib>\n#include <cstring>\n#include "common/path_util.h"\n'+x
old_pc='''    WarmUp();

    auto [cache_result, cache] = instance.GetDevice().createPipelineCacheUnique({});
    ASSERT_MSG(cache_result == vk::Result::eSuccess, "Failed to create pipeline cache: {}",
               vk::to_string(cache_result));
    pipeline_cache = std::move(cache);'''
new_pc='''    std::vector<u8> vkpc_blob{};
    {
        std::filesystem::path base_dir = Common::FS::GetUserPath(Common::FS::PathType::CacheDir);
#ifndef __SWITCH__
        if (const char* env = std::getenv("ME1_T8_CACHE_DIR"); env && *env) {
            base_dir = std::filesystem::path(env);
        }
#endif
        const auto vkpc_path = base_dir / "vkpc.bin";
        if (FILE* f = std::fopen(vkpc_path.string().c_str(), "rb")) {
            std::fseek(f, 0, SEEK_END);
            const long sz = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (sz >= 32) {
                std::vector<u8> raw(static_cast<size_t>(sz));
                if (std::fread(raw.data(), 1, raw.size(), f) == raw.size()) {
                    u32 hdr_size{}, hdr_ver{}, vendor{}, dev{};
                    std::memcpy(&hdr_size, raw.data() + 0, 4);
                    std::memcpy(&hdr_ver, raw.data() + 4, 4);
                    std::memcpy(&vendor, raw.data() + 8, 4);
                    std::memcpy(&dev, raw.data() + 12, 4);
                    const auto props = instance.GetPhysicalDevice().getProperties();
                    if (hdr_size == 32 && hdr_ver == 1 && vendor == props.vendorID &&
                        dev == props.deviceID &&
                        std::memcmp(raw.data() + 16, props.pipelineCacheUUID.data(), 16) == 0) {
                        vkpc_blob = std::move(raw);
                        LOG_INFO(Render_Vulkan, "Loaded VkPipelineCache blob ({} bytes)", vkpc_blob.size());
                    } else {
                        LOG_WARNING(Render_Vulkan, "Ignoring incompatible/corrupted vkpc.bin (hdr={}, ver={}, vendor={:#x}, dev={:#x})",
                                    hdr_size, hdr_ver, vendor, dev);
                    }
                }
            } else {
                LOG_WARNING(Render_Vulkan, "Ignoring truncated vkpc.bin (size={})", sz);
            }
            std::fclose(f);
        }
    }
    vk::PipelineCacheCreateInfo pc_ci{};
    if (!vkpc_blob.empty()) {
        pc_ci.initialDataSize = vkpc_blob.size();
        pc_ci.pInitialData = vkpc_blob.data();
    }
    auto [cache_result, cache] = instance.GetDevice().createPipelineCacheUnique(pc_ci);
    if (cache_result != vk::Result::eSuccess && !vkpc_blob.empty()) {
        LOG_WARNING(Render_Vulkan, "createPipelineCacheUnique failed with vkpc.bin ({}), falling back to empty cache",
                    vk::to_string(cache_result));
        auto [fallback_rc, fallback_cache] = instance.GetDevice().createPipelineCacheUnique({});
        cache_result = fallback_rc;
        cache = std::move(fallback_cache);
    }
    ASSERT_MSG(cache_result == vk::Result::eSuccess, "Failed to create pipeline cache: {}",
               vk::to_string(cache_result));
    pipeline_cache = std::move(cache);

    WarmUp();'''
assert x.count(old_pc)==1
x=x.replace(old_pc,new_pc)
switch_or_pc_cache(rel,x)

# vk_pipeline_serialization.cpp: guard WarmUp against truncated/corrupted blobs without ASSERT/crash.
# Preserve portable SRT Serialize/Deserialize from t8_srt_overlay.py on __SWITCH__.
rel='video_core/renderer_vulkan/vk_pipeline_serialization.cpp'
x_sw=(src/rel).read_text()
x_pc=(u/'src'/rel).read_text()
old_wu_en='''void PipelineCache::WarmUp() {
    if (!EmulatorSettings.IsPipelineCacheEnabled()) {
        return;
    }'''
new_wu_en='''void PipelineCache::WarmUp() {
#ifdef __SWITCH__
    if (!EmulatorSettings.IsPipelineCacheEnabled()) {
        return;
    }
#else
    const char* pc_cache_env = std::getenv("ME1_T8_CACHE_DIR");
    if (!EmulatorSettings.IsPipelineCacheEnabled() && !(pc_cache_env && *pc_cache_env)) {
        return;
    }
#endif'''
old_wu_cb='''            Serialization::Archive ar{std::move(data)};
            Serialization::Reader pldata{ar};

            u32 version{};
            pldata.Read(version);
            if (version != Serialization::PipelineKeyVersion) {
                return;
            }

            u32 is_compute{};
            pldata.Read(is_compute);

            bool result{};
            if (is_compute) {
                result = LoadComputePipeline(ar);
            } else {
                result = LoadGraphicsPipeline(ar);
            }

            if (result) {
                ++num_pipelines;
            }'''
new_wu_cb='''            try {
                Serialization::Archive ar{std::move(data)};
                Serialization::Reader pldata{ar};

                u32 version{};
                pldata.Read(version);
                if (version != Serialization::PipelineKeyVersion) {
                    return;
                }

                u32 is_compute{};
                pldata.Read(is_compute);

                bool result{};
                if (is_compute) {
                    result = LoadComputePipeline(ar);
                } else {
                    result = LoadGraphicsPipeline(ar);
                }

                if (result) {
                    ++num_pipelines;
                }
            } catch (const std::exception& e) {
                LOG_WARNING(Render, "Discarding corrupted/truncated pipeline cache entry: {}", e.what());
            }'''
def patch_vkser(txt):
 txt='#include <cstdlib>\n#include <exception>\n'+txt
 assert txt.count(old_wu_en)==1 and txt.count(old_wu_cb)==1
 return txt.replace(old_wu_en,new_wu_en).replace(old_wu_cb,new_wu_cb)
save(rel,'#ifdef __SWITCH__\n'+patch_vkser(x_sw)+'\n#elif defined(ME1_PC_PIPELINE_CACHE_OVERLAY)\n'+patch_vkser(x_pc)+'\n#else\n'+x_pc+'\n#endif\n')
(root/'switch-host-bridges.patch').write_text(''.join(patch))

from t8_cache_harden import harden
harden(root,u,project)

# Consume the separately validated completion overlay; do not duplicate its implementation.
import hashlib,runpy
drain_input=Path(os.environ['T8_DRAIN_OVERLAY_INPUT'])
assert hashlib.sha256(drain_input.read_bytes().replace(b'\r\n',b'\n')).hexdigest()=='7fa948cd212118e22cae2ba8d4d5a5a8cd3e2b90b56abe23d4120837a28157d0'
runpy.run_path(str(drain_input))['generate'](root,u)

from t8_dirty_overlay import generate as generate_dirty
generate_dirty(root,u)
hp=inc/'video_core/renderer_vulkan/vk_rasterizer.h'
ht=hp.read_text()
if 'SelectForceGeneralAccessMask' not in ht:
 ht=ht.replace('namespace Vulkan {','namespace Vulkan {\ninline vk::AccessFlags2 SelectForceGeneralAccessMask(bool is_target) {\n    return vk::AccessFlagBits2::eShaderRead | (is_target ? vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentRead : vk::AccessFlagBits2::eShaderWrite);\n}\n',1)
 hp.write_text(ht)

# E1: batch timing only; no guest block or per-page clock reads.
shutil.copy2(project/'renderer/switch_videocore/include/t8_frame_profile.h',inc/'t8_frame_profile.h')
p=src/'video_core/renderer_vulkan/vk_scheduler.cpp'
s=p.read_text()
assert s.count('void Scheduler::Finish() {')==2
s='#include "t8_frame_profile.h"\n'+s.replace('void Scheduler::Finish() {','void Scheduler::Finish() {\n    T8::Profile::Scope frame_finish{T8::Profile::finish};')
p.write_text(s)
p=src/'video_core/amdgpu/liverpool.cpp'
s=p.read_text()
assert s.count('        VideoCore::StartCapture();')==2
s='#include "t8_frame_profile.h"\n'+s.replace('        VideoCore::StartCapture();','        T8::Profile::Scope frame_cp{T8::Profile::cp};\n        VideoCore::StartCapture();')
p.write_text(s)
shutil.copy2(project/'runtime/switch/source/lift_2c0.h',inc/'lift_2c0.h')
shutil.copy2(project/'renderer/switch_videocore/include/t8_invalidation_queue.h',inc/'t8_invalidation_queue.h')

shutil.copy2(project/'runtime/switch/source/lift_vc_profile.h',inc/'lift_vc_profile.h')

shutil.copy2(project/'renderer/switch_videocore/include/t8_shutdown_guard.h',inc/'t8_shutdown_guard.h')

# T118/T106: apply graphical corrections after the complete09 overlay.
from t106_graphics_overlay import generate as generate_t106
generate_t106(root,u,project)
