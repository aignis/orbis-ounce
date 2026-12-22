"""Harden generated cache overlays without changing upstream or portable SRT."""
from pathlib import Path
import hashlib,json,re,os

def harden(root,u,project):
 # Same content-addressed identity method as gcn_switch_build_id.py, scoped to this recompilation path.
 digest=hashlib.sha256(b'T8-cache-format-2\0')
 files=[project/'scripts/t8_prepare_overlay.py',Path(__file__),project/'scripts/t106_graphics_overlay.py',project/'renderer/switch_videocore/patches/t106_shared_memory_barrier_pass.cpp',u/'src/common/serdes.h',u/'src/common/types.h',project/'scripts/t8_srt_overlay.py',project/'scripts/t8_srt_runtime.h',project/'renderer/switch_videocore/abi/backend.cpp',project/'renderer/switch_videocore/include/t8_cache_io.h',project/'scripts/t8_dirty_overlay.py',project/'renderer/switch_videocore/include/t8_dirty_scanner.h']
 for folder in [u/'src/shader_recompiler',u/'src/video_core',u/'externals/sirit']:
  files += sorted(p for p in folder.rglob('*') if p.suffix in ['.cpp','.h','.hpp','.inc'])
 rows=[]
 for p in files:
  h=hashlib.sha256(p.read_bytes().replace(b'\r\n',b'\n')).hexdigest();name=str(p.relative_to(u)) if p.is_relative_to(u) else str(p.relative_to(project))
  digest.update(name.encode()+b'\0'+h.encode());rows.append(dict(path=name,sha256=h))
 # Also pin the accepted linked compiler objects and build flags.
 for name in ['summary.json']:
  data=(Path.home()/'e3-t8b-o2-v2-20261123'/name).read_bytes();digest.update(data)
 digest.update(Path(os.environ['T8_DRAIN_OVERLAY_INPUT']).read_bytes().replace(b'\r\n',b'\n'))
 digest.update(Path(os.environ['T8_DRAIN_LIBRARY']).read_bytes())
 identity=digest.hexdigest()
 pc_id=hashlib.sha256((identity+'PC-native-SRT-clang-libc++').encode()).hexdigest()
 sw_id=hashlib.sha256((identity+'Switch-portable-SRT-devkitA64-softTLS-O2').encode()).hexdigest()
 (root/'include/t8_cache_identity.h').write_text('#pragma once\n#ifdef __SWITCH__\n#define T8_CACHE_ID "'+sw_id+'"\n#else\n#define T8_CACHE_ID "'+pc_id+'"\n#endif\n')
 (root/'cache-identity.json').write_text(json.dumps(dict(identity=identity,pc_identity=pc_id,switch_identity=sw_id,inputs=rows),indent=2))
 p=root/'src/video_core/cache_storage.cpp';s=p.read_text();s='#include "t8_cache_io.h"\n'+s
 # Only directory storage is supported by this backend: no unchecked zip extraction path.
 a=s.index('bool t8_use_archive() {');b=s.index('\n}',a)+2;s=s[:a]+'bool t8_use_archive() { return false; }'+s[b:]
 a=s.index('template <typename T>\nbool WriteVector');b=s.index('bool DataBase::Save',a)
 s=s[:a]+'''template <typename T>
bool WriteVector(const BlobType type, std::filesystem::path&& path_, std::vector<T>&& v) {
    if(v.empty() || v.size()>T8::Cache::MaxBlob/sizeof(T)) return false;
    auto request=std::packaged_task<void()>{[type,path=std::move(path_),data=std::move(v)]() mutable {
        path.replace_extension(GetBlobFileExtension(type));
        if(!T8::Cache::Write(path,data.data(),data.size()*sizeof(T)))
            LOG_WARNING(Render,"Cache write/replacement failed: {}",path.string());
    }};
    { std::scoped_lock lock{m_request};req_queue.emplace(std::move(request)); }
    { std::scoped_lock lock{submit_mutex};++num_requests;request_cv.notify_one(); }
    return true;
}
template <typename T>
void LoadVector(BlobType type,std::filesystem::path& path,std::vector<T>& v) {
    v.clear();path.replace_extension(GetBlobFileExtension(type));
    std::vector<unsigned char> bytes;
    if(!T8::Cache::Read(path,bytes) || bytes.size()%sizeof(T))return;
    if constexpr(sizeof(T)==4) {
        if(type==BlobType::ShaderBinary && (bytes.size()<20 || std::memcmp(bytes.data(),"\\x03\\x02\\x23\\x07",4)))return;
    }
    v.resize(bytes.size()/sizeof(T));std::memcpy(v.data(),bytes.data(),bytes.size());
}

'''+s[b:]
 a=s.index('void DataBase::ForEachBlob');b=s.index('void DataBase::FinishPreload',a)
 s=s[:a]+'''void DataBase::ForEachBlob(BlobType type,const std::function<void(std::vector<u8>&& data)>& func) {
    const auto ext="."+GetBlobFileExtension(type);
    for(const auto& entry:std::filesystem::directory_iterator{cache_path}) {
        if(entry.path().extension().string()!=ext)continue;
        std::vector<unsigned char> data;
        if(T8::Cache::Read(entry.path(),data))func(std::move(data));
        else LOG_WARNING(Render,"Rejected cache identity/size/read: {}",entry.path().string());
    }
}

'''+s[b:];p.write_text(s)
 p=root/'src/video_core/renderer_vulkan/vk_pipeline_cache.cpp';s=p.read_text();a=s.index('        if (FILE* f = std::fopen');b=s.index('\n    }\n    vk::PipelineCacheCreateInfo',a)
 old=s[a:b];a1=old.index('                    u32 hdr_size');b1=old.index('\n                }\n            } else',a1);inner=old[a1:b1]
 s=s[:a]+'        std::vector<unsigned char> raw;\n        if(T8::Cache::Read(vkpc_path,raw) && raw.size()>=32) {\n'+inner+'\n        } else LOG_WARNING(Render_Vulkan,"Ignoring cache identity/size/read: vkpc.bin");'+s[b:]
 s='#include "t8_cache_io.h"\n'+s;p.write_text(s)
 # Strong bounds for nested deserialization before allocating strings/containers.
 p=root/'include/common/serdes.h';s=p.read_text().replace('if (size > container.size() - offset)','if (offset > container.size() || size > container.size() - offset)').replace('if (size > ar.container.size() - ar.offset)','if (ar.offset > ar.container.size() || size > ar.container.size() - ar.offset)').replace('if (num_elements > ar.container.size() - ar.offset)','if (num_elements > 1048576 || ar.offset > ar.container.size() || num_elements > ar.container.size() - ar.offset)').replace('if (length > ar.container.size() - ar.offset)','if (length > 1048576 || ar.offset > ar.container.size() || length > ar.container.size() - ar.offset)');p.write_text(s)

 # Profile generation isolation. Old incomplete/corrupt generations are never adopted.
 p=root/'include/video_core/cache_storage.h';s=(u/'src/video_core/cache_storage.h').read_text()
 s=s.replace('void Open();','void Open(const void* profile=nullptr, size_t profile_size=0);\n    const std::filesystem::path& Directory() const { return cache_path; }')
 p.parent.mkdir(parents=True,exist_ok=True);p.write_text(s)
 p=root/'src/video_core/cache_storage.cpp';s=p.read_text()
 s=s.replace('void DataBase::Open() {','void DataBase::Open(const void* expected_profile, size_t profile_size) {',1)
 old='        cache_path = base_dir / game_info.GameSerial();'
 new='''        cache_path = T8::Cache::SelectProfile(base_dir / game_info.GameSerial(),expected_profile,profile_size);
        if(cache_path.empty()){LOG_WARNING(Render,"Profile generation unavailable; cache disabled");return;}
        std::fprintf(stderr,"T8_CACHE_DIR %s\\n",cache_path.string().c_str());'''
 assert s.count(old)==1;s=s.replace(old,new,1);p.write_text(s)
 p=root/'src/video_core/renderer_vulkan/vk_pipeline_cache.cpp';s=p.read_text()
 old='    std::vector<u8> vkpc_blob{};'
 new='''#ifdef ME1_PC_PIPELINE_CACHE_OVERLAY
    if(const char* variant=std::getenv("T8_TEST_PROFILE_VARIANT");variant && *variant=='1') --profile.max_viewport_width;
#endif
    Storage::DataBase::Instance().Open(&profile,sizeof(profile));
    std::vector<u8> vkpc_blob{};'''
 assert old in s;s=s.replace(old,new,1)
 s=s.replace('const auto vkpc_path = base_dir / "vkpc.bin";','const auto vkpc_path = Storage::DataBase::Instance().Directory() / "vkpc.bin";',1)
 s=s.replace('if(T8::Cache::Read(vkpc_path,raw) && raw.size()>=32)','if(Storage::DataBase::Instance().IsOpened() && T8::Cache::Read(vkpc_path,raw) && raw.size()>=32)',1)
 p.write_text(s)
 p=root/'src/video_core/renderer_vulkan/vk_pipeline_serialization.cpp';s=p.read_text()
 s=s.replace('Storage::DataBase::Instance().Open();','Storage::DataBase::Instance().Open(&profile,sizeof(profile));')
 a=s.index('    if (profile_data.empty()) {');b=s.index('    if (profile_data.size() != sizeof(Shader::Profile))',a)
 s=s[:a]+'''    if (profile_data.empty()) {
        // Never publish a replacement profile over unverified existing keys.
        Storage::DataBase::Instance().Close();
        return;
    }
'''+s[b:]
 p.write_text(s)

 # Apply the same fail-closed rule to PC diagnostic and Switch SRT branches.
 p=root/'src/video_core/renderer_vulkan/vk_pipeline_serialization.cpp';s=p.read_text()
 s=re.sub(r'    if \(profile_data.empty\(\)\) \{.*?    \}\n(?=    if \(profile_data.size)', '    if (profile_data.empty()) {\n        Storage::DataBase::Instance().Close();\n        return;\n    }\n',s,flags=re.S)
 p.write_text(s)

 p=root/'src/video_core/renderer_vulkan/vk_pipeline_cache.cpp';p.write_text('#include "video_core/cache_storage.h"\n'+p.read_text())

 # WarmUp is deliberately serial: map insertion and pipeline lookup are not synchronized.
 # Record its cost separately from a GPU duration; no extra worker pool is created.
 p=root/'src/video_core/renderer_vulkan/vk_pipeline_serialization.cpp';s=p.read_text()
 s='#include <chrono>\n'+s
 s=s.replace('void PipelineCache::WarmUp() {','''void PipelineCache::WarmUp() {
    struct WarmUpTimer {
        std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
        ~WarmUpTimer() {
            const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
            std::fprintf(stderr,"T171_PRECOMPILE workers=1 elapsed_us=%lld\\n",(long long)us);
        }
    } warmup_timer;
''')
 p.write_text(s)
