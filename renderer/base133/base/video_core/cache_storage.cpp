#include "t791_prepare.h"
#include "t235_shader_package.h"
#include "t8_cache_io.h"
#if defined(__SWITCH__) || defined(ME1_PC_PIPELINE_CACHE_OVERLAY)
// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/emulator_settings.h"

#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"

#include <miniz.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <thread>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#if defined(ME1_WARMUP_FAST) || defined(ME1_CACHE_PACK)
#include <unordered_map>
#include <unordered_set>
#endif
#if defined(ME1_CACHE_PACK) && defined(__SWITCH__)
extern "C" u32 svcSetThreadPriority(u32 handle, u32 priority);
constexpr u32 kCurThreadHandle = 0xFFFF8000u;
#endif

namespace {

std::mutex submit_mutex{};
std::atomic<u32> num_requests{};
bool t8_use_archive() { return false; }
std::condition_variable_any request_cv{};
std::queue<std::packaged_task<void()>> req_queue{};
std::mutex m_request{};

mz_zip_archive zip_ar{};
bool ar_is_read_only{true};

#ifdef ME1_WARMUP_FAST
std::mutex preload_mutex{};
bool preload_active{false};
std::chrono::steady_clock::time_point preload_start{};
std::atomic<u64> preload_key_ns{0}, preload_key_reads{0};
std::atomic<u64> preload_meta_ns{0}, preload_meta_reads{0};
std::atomic<u64> preload_spv_ns{0}, preload_spv_reads{0};
std::atomic<u64> preload_driver_ns{0}, preload_driver_hits{0}, preload_pipelines{0};
std::atomic<u64> preload_gp_ctor_ns{0}, preload_shader_mod_ns{0};
std::atomic<u64> preload_func_ns{0}, preload_load_ns{0};
std::atomic<u64> preload_emit_ns{0}, preload_pack_load_ns{0}, preload_finish_ns{0};
std::unordered_map<std::string, std::vector<u8>> preload_meta_cache{};
std::unordered_map<std::string, std::vector<u32>> preload_spv_cache{};
std::jthread preload_prefetch_worker{};

void ResetPreloadStats() {
    preload_start = std::chrono::steady_clock::now();
    preload_key_ns.store(0, std::memory_order_relaxed);
    preload_key_reads.store(0, std::memory_order_relaxed);
    preload_meta_ns.store(0, std::memory_order_relaxed);
    preload_meta_reads.store(0, std::memory_order_relaxed);
    preload_spv_ns.store(0, std::memory_order_relaxed);
    preload_spv_reads.store(0, std::memory_order_relaxed);
    preload_driver_ns.store(0, std::memory_order_relaxed);
    preload_driver_hits.store(0, std::memory_order_relaxed);
    preload_pipelines.store(0, std::memory_order_relaxed);
    preload_gp_ctor_ns.store(0, std::memory_order_relaxed);
    preload_shader_mod_ns.store(0, std::memory_order_relaxed);
    preload_func_ns.store(0, std::memory_order_relaxed);
    preload_load_ns.store(0, std::memory_order_relaxed);
    preload_emit_ns.store(0, std::memory_order_relaxed);
    preload_pack_load_ns.store(0, std::memory_order_relaxed);
    preload_finish_ns.store(0, std::memory_order_relaxed);
}

void StopAndClearPreload() {
    if (preload_prefetch_worker.joinable()) {
        preload_prefetch_worker.request_stop();
        preload_prefetch_worker.join();
    }
    std::scoped_lock lk{preload_mutex};
    std::unordered_map<std::string, std::vector<u8>>{}.swap(preload_meta_cache);
    std::unordered_map<std::string, std::vector<u32>>{}.swap(preload_spv_cache);
}

void PrefetchMetaAndSpv(std::stop_token stoken, std::filesystem::path pkg_dir,
                        std::filesystem::path rw_dir) {
    Common::SetCurrentThreadName("shadPS4:PreloadPrefetch");
    std::set<std::string> seen_meta, seen_spv;
    std::vector<std::filesystem::path> meta_paths, spv_paths;

    const auto scan_dir = [&](const std::filesystem::path& dir, bool imported) {
        if (dir.empty()) {
            return;
        }
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator{dir, ec}) {
            if (stoken.stop_requested()) {
                return;
            }
            const auto name = entry.path().filename().string();
            if (imported && !T235::files.contains(name)) {
                continue;
            }
            const auto ext = entry.path().extension().string();
            if (ext == ".meta" && seen_meta.insert(name).second) {
                meta_paths.push_back(entry.path());
            } else if (ext == ".spv" && seen_spv.insert(name).second) {
                spv_paths.push_back(entry.path());
            }
        }
    };

    scan_dir(pkg_dir, true);
    scan_dir(rw_dir, false);

    for (const auto& path : meta_paths) {
        if (stoken.stop_requested()) {
            return;
        }
        auto key = path.stem().string();
        {
            std::scoped_lock lk{preload_mutex};
            if (preload_meta_cache.contains(key)) {
                continue;
            }
        }
        std::vector<u8> bytes;
        const auto t0 = std::chrono::steady_clock::now();
        T8::Cache::Read(path, bytes);
        const auto ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        preload_meta_ns.fetch_add(ns, std::memory_order_relaxed);
        preload_meta_reads.fetch_add(1, std::memory_order_relaxed);
        std::scoped_lock lk{preload_mutex};
        preload_meta_cache.try_emplace(std::move(key), std::move(bytes));
    }

    for (const auto& path : spv_paths) {
        if (stoken.stop_requested()) {
            return;
        }
        auto key = path.stem().string();
        {
            std::scoped_lock lk{preload_mutex};
            if (preload_spv_cache.contains(key)) {
                continue;
            }
        }
        std::vector<u8> bytes;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = T8::Cache::Read(path, bytes);
        const auto ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        preload_spv_ns.fetch_add(ns, std::memory_order_relaxed);
        preload_spv_reads.fetch_add(1, std::memory_order_relaxed);

        std::vector<u32> words;
        if (ok && (bytes.size() % sizeof(u32) == 0) && bytes.size() >= 20 &&
            std::memcmp(bytes.data(), "\x03\x02\x23\x07", 4) == 0) {
            words.resize(bytes.size() / sizeof(u32));
            std::memcpy(words.data(), bytes.data(), bytes.size());
        }
        std::scoped_lock lk{preload_mutex};
        preload_spv_cache.try_emplace(std::move(key), std::move(words));
    }
}
#endif
#ifdef ME1_CACHE_PACK
constexpr char kPackMagic[8] = {'T', '8', 'P', 'A', 'C', 'K', '1', '\0'};
constexpr u64 kMaxPackBytes = 512ull * 1024 * 1024;

struct PackHeader {
    char magic[8];
    char cache_key[32];
    char cache_id[65];
    u8 reserved[7];
    u32 entry_count;
    u32 reserved2;
    u64 payload_bytes;
    u64 payload_xxh64;
};
static_assert(sizeof(PackHeader) == 136);

struct PackEntryHeader {
    u8 kind; // 0=key, 1=meta, 2=spv
    u8 name_len;
    u16 reserved;
    u32 data_size;
};
static_assert(sizeof(PackEntryHeader) == 8);

std::mutex pack_mutex{};
bool pack_attempted{false};
bool pack_loaded{false};
bool pack_needs_rebuild{false};
bool pack_has_baseline{false};
u32 pack_baseline_entries{0};
u64 pack_baseline_hash{0};
std::atomic<bool> pack_write_active{false};
std::jthread pack_write_worker{};
std::vector<std::pair<std::string, std::vector<u8>>> pack_keys{};
std::unordered_map<std::string, std::vector<u8>> pack_meta{};
std::unordered_map<std::string, std::vector<u32>> pack_spv{};

std::filesystem::path GetPackDir() {
#ifdef __SWITCH__
    return std::filesystem::path("sdmc:/me1/t8-pack");
#else
    if (const char* env = std::getenv("ME1_T8_PACK_DIR"); env && *env) {
        return std::filesystem::path(env);
    }
    if (const char* env = std::getenv("ME1_T8_CACHE_DIR"); env && *env) {
        return std::filesystem::path(env).parent_path() / "t8-pack";
    }
    return std::filesystem::temp_directory_path() / "me1-t8-pack";
#endif
}

std::string MakePackKey(const std::filesystem::path& cache_dir) {
    const std::string dir_str = cache_dir.string();
    const u64 dir_hash = XXH3_64bits(dir_str.data(), dir_str.size());
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s-%016llx", T8::Cache::BuildComponent().c_str(),
                  static_cast<unsigned long long>(dir_hash));
    return std::string(buf);
}

std::filesystem::path GetPackPath(const std::filesystem::path& cache_dir) {
    return GetPackDir() / (MakePackKey(cache_dir) + ".pack");
}

void ClearPackMemory() {
    std::scoped_lock lk{pack_mutex};
    std::vector<std::pair<std::string, std::vector<u8>>>{}.swap(pack_keys);
    std::unordered_map<std::string, std::vector<u8>>{}.swap(pack_meta);
    std::unordered_map<std::string, std::vector<u32>>{}.swap(pack_spv);
}

void ResetPackState() {
    ClearPackMemory();
    pack_attempted = false;
    pack_loaded = false;
    pack_needs_rebuild = false;
    pack_has_baseline = false;
    pack_baseline_entries = 0;
    pack_baseline_hash = 0;
}

bool TryLoadPack(const std::filesystem::path& cache_dir) {
    if (cache_dir.empty()) {
        return false;
    }
    const auto pack_path = GetPackPath(cache_dir);
    const auto t0 = std::chrono::steady_clock::now();
    std::error_code ec;
    const auto file_size = std::filesystem::file_size(pack_path, ec);
    if (ec) {
        LOG_INFO(Render, "T8_CACHE_PACK absent path={}", pack_path.string());
        return false;
    }
    if (file_size < sizeof(PackHeader) || file_size > sizeof(PackHeader) + kMaxPackBytes) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=size bytes={}",
                    static_cast<unsigned long long>(file_size));
        return false;
    }

    FILE* f = std::fopen(pack_path.string().c_str(), "rb");
    if (!f) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=open errno={}", errno);
        return false;
    }
    std::vector<u8> buf(static_cast<size_t>(file_size));
    const size_t nread = std::fread(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    if (nread != buf.size()) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=read got={} expected={}", nread,
                    buf.size());
        return false;
    }

    PackHeader hdr{};
    std::memcpy(&hdr, buf.data(), sizeof(hdr));
    if (std::memcmp(hdr.magic, kPackMagic, sizeof(kPackMagic)) != 0) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=magic");
        return false;
    }
    const std::string expected_key = T8::Cache::BuildComponent();
    if (expected_key.size() >= sizeof(hdr.cache_key) ||
        std::strncmp(hdr.cache_key, expected_key.c_str(), sizeof(hdr.cache_key)) != 0) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=cache_key");
        return false;
    }
    if (std::memcmp(hdr.cache_id, T8_CACHE_ID, sizeof(hdr.cache_id)) != 0) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=cache_id");
        return false;
    }
    if (hdr.payload_bytes != buf.size() - sizeof(PackHeader)) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=payload_size");
        return false;
    }
    const u64 actual_hash = XXH3_64bits(buf.data() + sizeof(PackHeader), hdr.payload_bytes);
    if (actual_hash != hdr.payload_xxh64) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=hash");
        return false;
    }

    std::vector<std::pair<std::string, std::vector<u8>>> keys;
    std::unordered_map<std::string, std::vector<u8>> meta;
    std::unordered_map<std::string, std::vector<u32>> spv;

    size_t pos = sizeof(PackHeader);
    for (u32 i = 0; i < hdr.entry_count; ++i) {
        if (pos + sizeof(PackEntryHeader) > buf.size()) {
            LOG_WARNING(Render, "T8_CACHE_PACK reject reason=entry_oob");
            return false;
        }
        PackEntryHeader eh{};
        std::memcpy(&eh, buf.data() + pos, sizeof(eh));
        pos += sizeof(eh);
        if (eh.kind > 2 || eh.name_len == 0 || eh.name_len > 128 ||
            eh.data_size == 0 || eh.data_size > T8::Cache::MaxBlob ||
            pos + eh.name_len + eh.data_size > buf.size()) {
            LOG_WARNING(Render, "T8_CACHE_PACK reject reason=entry_invalid");
            return false;
        }
        std::string stem(reinterpret_cast<const char*>(buf.data() + pos), eh.name_len);
        pos += eh.name_len;
        const u8* data_ptr = buf.data() + pos;
        pos += eh.data_size;

        if (eh.kind == 0) {
            keys.emplace_back(std::move(stem), std::vector<u8>(data_ptr, data_ptr + eh.data_size));
        } else if (eh.kind == 1) {
            meta.try_emplace(std::move(stem), std::vector<u8>(data_ptr, data_ptr + eh.data_size));
        } else {
            if ((eh.data_size % sizeof(u32)) != 0 || eh.data_size < 20 ||
                std::memcmp(data_ptr, "\x03\x02\x23\x07", 4) != 0) {
                LOG_WARNING(Render, "T8_CACHE_PACK reject reason=spv_invalid");
                return false;
            }
            std::vector<u32> words(eh.data_size / sizeof(u32));
            std::memcpy(words.data(), data_ptr, eh.data_size);
            spv.try_emplace(std::move(stem), std::move(words));
        }
    }
    if (pos != buf.size()) {
        LOG_WARNING(Render, "T8_CACHE_PACK reject reason=trailing_bytes");
        return false;
    }

    const size_t pack_key_count = keys.size();
    size_t disk_key_count = 0;
    size_t extra_loaded = 0;
    std::vector<std::filesystem::path> missing_keys;
    std::vector<std::filesystem::path> missing_meta;
    std::vector<std::filesystem::path> missing_spv;

    const auto scan_t0 = std::chrono::steady_clock::now();
    std::unordered_set<std::string> pack_key_stems;
    pack_key_stems.reserve(keys.size());
    for (const auto& [stem, _] : keys) {
        pack_key_stems.insert(stem);
    }
    std::error_code scan_ec;
    for (const auto& entry : std::filesystem::directory_iterator{cache_dir, scan_ec}) {
        if (scan_ec) {
            break;
        }
        const auto ext = entry.path().extension().string();
        if (ext == ".key") {
            ++disk_key_count;
            const auto stem = entry.path().stem().string();
            if (!stem.empty() && stem.size() <= 128 && !pack_key_stems.contains(stem)) {
                missing_keys.push_back(entry.path());
            }
        } else if (ext == ".meta") {
            const auto stem = entry.path().stem().string();
            if (!stem.empty() && stem.size() <= 128 && !meta.contains(stem)) {
                missing_meta.push_back(entry.path());
            }
        } else if (ext == ".spv") {
            const auto stem = entry.path().stem().string();
            if (!stem.empty() && stem.size() <= 128 && !spv.contains(stem)) {
                missing_spv.push_back(entry.path());
            }
        }
    }
    const double scan_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - scan_t0)
            .count();

    const bool pack_mismatch = (disk_key_count != pack_key_count) || !missing_keys.empty() ||
                               !missing_meta.empty() || !missing_spv.empty();
    if (pack_mismatch) {
        for (const auto& path : missing_keys) {
            std::vector<u8> data;
            if (T8::Cache::Read(path, data) && !data.empty() && data.size() <= T8::Cache::MaxBlob) {
                keys.emplace_back(path.stem().string(), std::move(data));
                ++extra_loaded;
            }
        }
        for (const auto& path : missing_meta) {
            std::vector<u8> data;
            if (T8::Cache::Read(path, data) && !data.empty() && data.size() <= T8::Cache::MaxBlob) {
                if (meta.try_emplace(path.stem().string(), std::move(data)).second) {
                    ++extra_loaded;
                }
            }
        }
        for (const auto& path : missing_spv) {
            std::vector<u8> data;
            if (T8::Cache::Read(path, data) && !data.empty() && data.size() <= T8::Cache::MaxBlob &&
                (data.size() % sizeof(u32)) == 0 && data.size() >= 20 &&
                std::memcmp(data.data(), "\x03\x02\x23\x07", 4) == 0) {
                std::vector<u32> words(data.size() / sizeof(u32));
                std::memcpy(words.data(), data.data(), data.size());
                if (spv.try_emplace(path.stem().string(), std::move(words)).second) {
                    ++extra_loaded;
                }
            }
        }
    }
    pack_needs_rebuild = (extra_loaded > 0);

    {
        std::scoped_lock lk{pack_mutex};
        pack_keys = std::move(keys);
        pack_meta = std::move(meta);
        pack_spv = std::move(spv);
    }
    pack_has_baseline = true;
    pack_baseline_entries = hdr.entry_count;
    pack_baseline_hash = hdr.payload_xxh64;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
    LOG_INFO(Render,
             "T8_CACHE_PACK loaded entries={} pack_keys={} disk_keys={} extra={} bytes={} "
             "scan_ms={:.2f} ms={:.2f} path={}",
             hdr.entry_count, pack_key_count, disk_key_count, extra_loaded,
             static_cast<unsigned long long>(buf.size()), scan_ms, ms, pack_path.string());
    return true;
}

bool WritePackFromDisk(const std::filesystem::path& cache_dir, bool has_baseline,
                       u32 baseline_entries, u64 baseline_hash) {
    if (cache_dir.empty()) {
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::filesystem::path> paths;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator{cache_dir, ec}) {
        if (ec) {
            break;
        }
        const auto ext = entry.path().extension().string();
        if (ext == ".key" || ext == ".meta" || ext == ".spv") {
            paths.push_back(entry.path());
        }
    }
    if (paths.empty()) {
        return false;
    }
    std::sort(paths.begin(), paths.end());

    std::vector<u8> payload;
    u32 entry_count = 0;
    for (const auto& path : paths) {
        const auto ext = path.extension().string();
        u8 kind = 0;
        if (ext == ".key") {
            kind = 0;
        } else if (ext == ".meta") {
            kind = 1;
        } else if (ext == ".spv") {
            kind = 2;
        } else {
            continue;
        }
        const auto stem = path.stem().string();
        if (stem.empty() || stem.size() > 128) {
            continue;
        }
        std::vector<u8> data;
        if (!T8::Cache::Read(path, data) || data.empty() || data.size() > T8::Cache::MaxBlob) {
            continue;
        }
        if (kind == 2 && ((data.size() % sizeof(u32)) != 0 || data.size() < 20 ||
                          std::memcmp(data.data(), "\x03\x02\x23\x07", 4) != 0)) {
            continue;
        }
        if (payload.size() + sizeof(PackEntryHeader) + stem.size() + data.size() > kMaxPackBytes) {
            break;
        }
        PackEntryHeader eh{};
        eh.kind = kind;
        eh.name_len = static_cast<u8>(stem.size());
        eh.data_size = static_cast<u32>(data.size());
        const size_t old_size = payload.size();
        payload.resize(old_size + sizeof(eh) + stem.size() + data.size());
        std::memcpy(payload.data() + old_size, &eh, sizeof(eh));
        std::memcpy(payload.data() + old_size + sizeof(eh), stem.data(), stem.size());
        std::memcpy(payload.data() + old_size + sizeof(eh) + stem.size(), data.data(), data.size());
        ++entry_count;
    }
    if (entry_count == 0) {
        return false;
    }

    PackHeader hdr{};
    std::memcpy(hdr.magic, kPackMagic, sizeof(kPackMagic));
    const std::string key = T8::Cache::BuildComponent();
    if (key.size() >= sizeof(hdr.cache_key)) {
        return false;
    }
    std::memcpy(hdr.cache_key, key.c_str(), key.size());
    std::memcpy(hdr.cache_id, T8_CACHE_ID, sizeof(hdr.cache_id));
    hdr.entry_count = entry_count;
    hdr.payload_bytes = payload.size();
    hdr.payload_xxh64 = XXH3_64bits(payload.data(), payload.size());

    const auto pack_dir = GetPackDir();
    const auto pack_key = MakePackKey(cache_dir);
    const auto dst = pack_dir / (pack_key + ".pack");

    if (!has_baseline) {
        FILE* existing = std::fopen(dst.string().c_str(), "rb");
        if (existing) {
            PackHeader ehdr{};
            const size_t got = std::fread(&ehdr, 1, sizeof(ehdr), existing);
            std::fclose(existing);
            if (got == sizeof(ehdr) &&
                std::memcmp(ehdr.magic, kPackMagic, sizeof(kPackMagic)) == 0 &&
                std::strncmp(ehdr.cache_key, key.c_str(), sizeof(ehdr.cache_key)) == 0 &&
                std::memcmp(ehdr.cache_id, T8_CACHE_ID, sizeof(ehdr.cache_id)) == 0) {
                has_baseline = true;
                baseline_entries = ehdr.entry_count;
                baseline_hash = ehdr.payload_xxh64;
            }
        }
    }

    if (has_baseline && entry_count == baseline_entries &&
        hdr.payload_xxh64 == baseline_hash) {
        LOG_INFO(Render, "T8_CACHE_PACK unchanged entries={} hash={:016x} path={}", entry_count,
                 static_cast<unsigned long long>(hdr.payload_xxh64), dst.string());
        return true;
    }

    std::filesystem::create_directories(pack_dir, ec);
    if (ec) {
        LOG_WARNING(Render, "T8_CACHE_PACK write_failed path={} errno={}", dst.string(),
                    ec.value());
        return false;
    }

    std::filesystem::path tmp;
    int fd = -1;
    for (unsigned n = 0; n < 1000; ++n) {
        tmp = pack_dir / (pack_key + "." + std::to_string(n) + ".tmp");
        fd = ::open(tmp.string().c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            LOG_WARNING(Render, "T8_CACHE_PACK write_failed path={} errno={}", tmp.string(), errno);
            return false;
        }
    }
    if (fd < 0) {
        LOG_WARNING(Render, "T8_CACHE_PACK write_failed path={} reason=tmp_exhausted",
                    dst.string());
        return false;
    }
    FILE* f = ::fdopen(fd, "wb");
    if (!f) {
        ::close(fd);
        std::filesystem::remove(tmp, ec);
        LOG_WARNING(Render, "T8_CACHE_PACK write_failed path={} errno={}", tmp.string(), errno);
        return false;
    }
    bool ok = std::fwrite(&hdr, 1, sizeof(hdr), f) == sizeof(hdr);
    if (ok && !payload.empty()) {
        ok = std::fwrite(payload.data(), 1, payload.size(), f) == payload.size();
    }
    if (std::fflush(f) != 0) {
        ok = false;
    }
    if (std::fclose(f) != 0) {
        ok = false;
    }
    if (ok) {
        // Authorized inside /me1/t8-pack/: remove old *.pack and *.tmp for the same key before rename.
        const std::string pack_name = pack_key + ".pack";
        const std::string tmp_prefix = pack_key + ".";
        const std::string tmp_name = tmp.filename().string();
        for (const auto& entry : std::filesystem::directory_iterator{pack_dir, ec}) {
            if (ec) {
                break;
            }
            const std::string fname = entry.path().filename().string();
            if (fname == pack_name ||
                (fname != tmp_name && fname.starts_with(tmp_prefix) && fname.ends_with(".tmp"))) {
                std::error_code rm_ec;
                std::filesystem::remove(entry.path(), rm_ec);
            }
        }
        if (T8::Cache::Rename(tmp.string().c_str(), dst.string().c_str()) != 0) {
            ok = false;
        }
    }
    if (!ok) {
        std::filesystem::remove(tmp, ec);
        LOG_WARNING(Render, "T8_CACHE_PACK write_failed path={}", dst.string());
        return false;
    }
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0)
                          .count();
    LOG_INFO(Render, "T8_CACHE_PACK written entries={} bytes={} ms={:.2f} path={}", entry_count,
             static_cast<unsigned long long>(sizeof(hdr) + payload.size()), ms, dst.string());
    return true;
}
#endif

} // namespace

namespace Storage {

void ProcessIO(const std::stop_token& stoken) {
    Common::SetCurrentThreadName("shadPS4:PipelineCacheIO");

    while (!stoken.stop_requested()) {
        {
            std::unique_lock lk{submit_mutex};
            Common::CondvarWait(request_cv, lk, stoken, [&] { return num_requests.load() != 0; });
        }

        if (stoken.stop_requested()) {
            break;
        }

        while (num_requests.load() != 0) {
            std::packaged_task<void()> request{};
            {
                std::scoped_lock lock{m_request};
                if (req_queue.empty()) {
                    continue;
                }
                request = std::move(req_queue.front());
                req_queue.pop();
            }

            if (request.valid()) {
                request();
                request.get_future().wait();
            }

            --num_requests;
        }
    }
}

constexpr std::string GetBlobFileExtension(BlobType type) {
    switch (type) {
    case BlobType::ShaderMeta: {
        return "meta";
    }
    case BlobType::ShaderBinary: {
        return "spv";
    }
    case BlobType::PipelineKey: {
        return "key";
    }
    case BlobType::ShaderProfile: {
        return "bin";
    }
    default:
        UNREACHABLE();
    }
}

void DataBase::Open(const void* expected_profile, size_t profile_size) {
    if (opened) {
        return;
    }

    const auto& game_info = Common::ElfInfo::Instance();

    using namespace Common::FS;
    if (t8_use_archive()) {
        mz_zip_zero_struct(&zip_ar);

        cache_path = GetUserPath(PathType::CacheDir) /
                     std::filesystem::path{game_info.GameSerial()}.replace_extension(".zip");

        if (!mz_zip_reader_init_file(&zip_ar, cache_path.string().c_str(),
                                     MZ_ZIP_FLAG_READ_ALLOW_WRITING) ||
            !mz_zip_validate_archive(&zip_ar, 0)) {
            LOG_INFO(Render, "Cache archive {} is not found or archive is corrupted",
                     cache_path.string().c_str());
            mz_zip_reader_end(&zip_ar);
            mz_zip_writer_init_file(&zip_ar, cache_path.string().c_str(), 0);
        }
    } else {
        std::filesystem::path base_dir = GetUserPath(PathType::CacheDir);
#ifndef __SWITCH__
        if (const char* env = std::getenv("ME1_T8_CACHE_DIR"); env && *env) {
            base_dir = std::filesystem::path(env);
        }
#endif
        cache_path = T8::Cache::SelectProfile(base_dir / game_info.GameSerial(),expected_profile,profile_size);
        if(cache_path.empty()){LOG_WARNING(Render,"Profile generation unavailable; cache disabled reason={} errno={} profile_bytes={} root={}",T8::Cache::ProfileStatusName(),T8::Cache::profile_errno.load(),profile_size,base_dir.string());return;}
        std::fprintf(stderr,"T8_CACHE_DIR %s\n",cache_path.string().c_str());
        if (!std::filesystem::exists(cache_path)) {
            std::filesystem::create_directories(cache_path);
        }
    }

    T235::Open(expected_profile,profile_size);
    io_worker = std::jthread{ProcessIO};
    opened = true;
#ifdef ME1_WARMUP_FAST
    ResetPreloadStats();
    preload_active = true;
#endif
#ifdef ME1_CACHE_PACK
    ResetPackState();
#endif
}

void DataBase::Close() {
    if (!IsOpened()) {
        return;
    }

#ifdef ME1_WARMUP_FAST
    StopAndClearPreload();
    preload_active = false;
#endif

    for (;;) {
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
    io_worker.join();

#ifdef ME1_CACHE_PACK
    if (pack_write_worker.joinable()) {
        pack_write_worker.join();
    }
    ClearPackMemory();
    pack_needs_rebuild = false;
    pack_loaded = false;
#endif

    if (t8_use_archive()) {
        mz_zip_writer_finalize_archive(&zip_ar);
        mz_zip_writer_end(&zip_ar);
    }

    opened = false;
    LOG_INFO(Render, "Cache dumped");
}

template <typename T>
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
        if(type==BlobType::ShaderBinary && (bytes.size()<20 || std::memcmp(bytes.data(),"\x03\x02\x23\x07",4)))return;
    }
    v.resize(bytes.size()/sizeof(T));std::memcpy(v.data(),bytes.data(),bytes.size());
}

bool DataBase::Save(BlobType type, const std::string& name, std::vector<u8>&& data) {
    if (!opened) {
        return false;
    }

    auto path = t8_use_archive() ? std::filesystem::path{name}
                                                           : cache_path / name;
    return WriteVector(type, std::move(path), std::move(data));
}

bool DataBase::Save(BlobType type, const std::string& name, std::vector<u32>&& data) {
    if (!opened) {
        return false;
    }

    auto path = t8_use_archive() ? std::filesystem::path{name}
                                                           : cache_path / name;
    return WriteVector(type, std::move(path), std::move(data));
}

void DataBase::Load(BlobType type, const std::string& name, std::vector<u8>& data) {
    if (!opened) {
        return;
    }

#ifdef ME1_WARMUP_FAST
    const auto load_t0 = (preload_active && type == BlobType::ShaderMeta)
                             ? std::chrono::steady_clock::now()
                             : std::chrono::steady_clock::time_point{};
    const auto record_load = [&]() {
        if (preload_active && type == BlobType::ShaderMeta) {
            preload_load_ns.fetch_add(
                static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - load_t0)
                                     .count()),
                std::memory_order_relaxed);
        }
    };
#endif
#ifdef ME1_CACHE_PACK
    if (pack_loaded && type == BlobType::ShaderMeta) {
        std::scoped_lock lk{pack_mutex};
        if (const auto it = pack_meta.find(name); it != pack_meta.end()) {
            data = it->second;
#ifdef ME1_WARMUP_FAST
            record_load();
#endif
            return;
        }
    }
#endif
#ifdef ME1_WARMUP_FAST
    if (preload_active && type == BlobType::ShaderMeta) {
        {
            std::scoped_lock lk{preload_mutex};
            if (const auto it = preload_meta_cache.find(name); it != preload_meta_cache.end()) {
                data = it->second;
                record_load();
                return;
            }
        }
        auto path = t8_use_archive() ? std::filesystem::path{name} : cache_path / name;
        path.replace_extension(GetBlobFileExtension(type));
        path = T235::Select(path);
        const auto t0 = std::chrono::steady_clock::now();
        LoadVector(type, path, data);
        const auto ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        preload_meta_ns.fetch_add(ns, std::memory_order_relaxed);
        preload_meta_reads.fetch_add(1, std::memory_order_relaxed);
        {
            std::scoped_lock lk{preload_mutex};
            preload_meta_cache.try_emplace(name, data);
        }
        record_load();
        return;
    }
#endif

    auto path = t8_use_archive() ? std::filesystem::path{name}
                                                           : cache_path / name;
    path.replace_extension(GetBlobFileExtension(type));
    path=T235::Select(path);
    return LoadVector(type, path, data);
}

void DataBase::Load(BlobType type, const std::string& name, std::vector<u32>& data) {
    if (!opened) {
        return;
    }

#ifdef ME1_WARMUP_FAST
    const auto load_t0 = (preload_active && type == BlobType::ShaderBinary)
                             ? std::chrono::steady_clock::now()
                             : std::chrono::steady_clock::time_point{};
    const auto record_load = [&]() {
        if (preload_active && type == BlobType::ShaderBinary) {
            preload_load_ns.fetch_add(
                static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - load_t0)
                                     .count()),
                std::memory_order_relaxed);
        }
    };
#endif
#ifdef ME1_CACHE_PACK
    if (pack_loaded && type == BlobType::ShaderBinary) {
        std::scoped_lock lk{pack_mutex};
        if (const auto it = pack_spv.find(name); it != pack_spv.end()) {
            data = it->second;
#ifdef ME1_WARMUP_FAST
            record_load();
#endif
            return;
        }
    }
#endif
#ifdef ME1_WARMUP_FAST
    if (preload_active && type == BlobType::ShaderBinary) {
        {
            std::scoped_lock lk{preload_mutex};
            if (const auto it = preload_spv_cache.find(name); it != preload_spv_cache.end()) {
                data = it->second;
                record_load();
                return;
            }
        }
        auto path = t8_use_archive() ? std::filesystem::path{name} : cache_path / name;
        path.replace_extension(GetBlobFileExtension(type));
        path = T235::Select(path);
        const auto t0 = std::chrono::steady_clock::now();
        LoadVector(type, path, data);
        const auto ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        preload_spv_ns.fetch_add(ns, std::memory_order_relaxed);
        preload_spv_reads.fetch_add(1, std::memory_order_relaxed);
        {
            std::scoped_lock lk{preload_mutex};
            preload_spv_cache.try_emplace(name, data);
        }
        record_load();
        return;
    }
#endif

    auto path = t8_use_archive() ? std::filesystem::path{name}
                                                           : cache_path / name;
    path.replace_extension(GetBlobFileExtension(type));
    path=T235::Select(path);
    return LoadVector(type, path, data);
}

void DataBase::ForEachBlob(BlobType type,const std::function<void(std::vector<u8>&& data)>& func) {
#ifdef ME1_CACHE_PACK
    if (!t8_use_archive() && T235::package.empty() && type == BlobType::PipelineKey) {
        if (!pack_attempted) {
            pack_attempted = true;
#ifdef ME1_WARMUP_FAST
            const auto pt0 = preload_active ? std::chrono::steady_clock::now()
                                            : std::chrono::steady_clock::time_point{};
#endif
            pack_loaded = TryLoadPack(cache_path);
#ifdef ME1_WARMUP_FAST
            if (preload_active) {
                preload_pack_load_ns.fetch_add(
                    static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now() - pt0)
                                         .count()),
                    std::memory_order_relaxed);
            }
#endif
            if (!pack_loaded) {
                pack_needs_rebuild = true;
            }
        }
        if (pack_loaded) {
            std::vector<std::pair<std::string, std::vector<u8>>> keys;
            {
                std::scoped_lock lk{pack_mutex};
                keys = std::move(pack_keys);
            }
            auto& progress = T791::progress;
            progress.total = keys.size();
            auto last_emit = std::chrono::steady_clock::now();
            {
#ifdef ME1_WARMUP_FAST
                const auto et0 = preload_active ? last_emit : std::chrono::steady_clock::time_point{};
#endif
                progress.Emit("pipelines");
#ifdef ME1_WARMUP_FAST
                if (preload_active) {
                    preload_emit_ns.fetch_add(
                        static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now() - et0)
                                             .count()),
                        std::memory_order_relaxed);
                }
#endif
            }
            for (auto& [stem, data] : keys) {
#ifdef ME1_WARMUP_FAST
                const auto ft0 = preload_active ? std::chrono::steady_clock::now()
                                                : std::chrono::steady_clock::time_point{};
#endif
                func(std::move(data));
#ifdef ME1_WARMUP_FAST
                if (preload_active) {
                    preload_func_ns.fetch_add(
                        static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now() - ft0)
                                             .count()),
                        std::memory_order_relaxed);
                }
#endif
                ++progress.done;
                const auto now = std::chrono::steady_clock::now();
                if (progress.done >= progress.total ||
                    now - last_emit >= std::chrono::milliseconds(50)) {
                    last_emit = now;
#ifdef ME1_WARMUP_FAST
                    const auto et0 = preload_active ? now : std::chrono::steady_clock::time_point{};
#endif
                    progress.Emit("pipelines");
#ifdef ME1_WARMUP_FAST
                    if (preload_active) {
                        preload_emit_ns.fetch_add(
                            static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                 std::chrono::steady_clock::now() - et0)
                                                 .count()),
                            std::memory_order_relaxed);
                    }
#endif
                }
            }
            return;
        }
    }
#endif
#ifdef ME1_WARMUP_FAST
    if (preload_active && type == BlobType::PipelineKey && !preload_prefetch_worker.joinable()) {
        preload_prefetch_worker = std::jthread{PrefetchMetaAndSpv, T235::package, cache_path};
    }
#endif
    const auto ext="."+GetBlobFileExtension(type);
    std::set<std::string> seen;
    std::vector<std::filesystem::path> paths;
    const auto scan=[&](const std::filesystem::path& dir,bool imported) {
      if(dir.empty())return;
      for(const auto& entry:std::filesystem::directory_iterator{dir}) {
        const auto name=entry.path().filename().string();
        if(entry.path().extension().string()!=ext || (imported && !T235::files.contains(name)) || !seen.insert(name).second)continue;
        paths.push_back(entry.path());
      }
    };
    scan(T235::package,true);scan(cache_path,false);
    auto& progress=T791::progress;
    progress.total=paths.size();
#ifdef ME1_CACHE_PACK
    auto last_emit = std::chrono::steady_clock::now();
#endif
    {
#ifdef ME1_WARMUP_FAST
        const auto et0 = preload_active ? std::chrono::steady_clock::now()
                                        : std::chrono::steady_clock::time_point{};
#endif
        progress.Emit("pipelines");
#ifdef ME1_WARMUP_FAST
        if (preload_active) {
            preload_emit_ns.fetch_add(
                static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - et0)
                                     .count()),
                std::memory_order_relaxed);
        }
#endif
    }
    for(const auto& path:paths) {
      std::vector<unsigned char> data;
#ifdef ME1_WARMUP_FAST
      const auto t0 = std::chrono::steady_clock::now();
      const bool ok = T8::Cache::Read(path,data);
      if (preload_active && type == BlobType::PipelineKey) {
          const auto ns = static_cast<u64>(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now() - t0)
                  .count());
          preload_key_ns.fetch_add(ns, std::memory_order_relaxed);
          preload_key_reads.fetch_add(1, std::memory_order_relaxed);
      }
      if(ok){
          const auto ft0 = preload_active ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
          func(std::move(data));
          if (preload_active) {
              preload_func_ns.fetch_add(
                  static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now() - ft0)
                                       .count()),
                  std::memory_order_relaxed);
          }
      }
#else
      if(T8::Cache::Read(path,data))func(std::move(data));
#endif
      else {++progress.rejected;LOG_WARNING(Render,"Rejected cache identity/size/read: {}",path.string());}
      ++progress.done;
#ifdef ME1_CACHE_PACK
      const auto now = std::chrono::steady_clock::now();
      if (progress.done >= progress.total ||
          now - last_emit >= std::chrono::milliseconds(50)) {
          last_emit = now;
#ifdef ME1_WARMUP_FAST
          const auto et0 = preload_active ? now : std::chrono::steady_clock::time_point{};
#endif
          progress.Emit("pipelines");
#ifdef ME1_WARMUP_FAST
          if (preload_active) {
              preload_emit_ns.fetch_add(
                  static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now() - et0)
                                       .count()),
                  std::memory_order_relaxed);
          }
#endif
      }
#else
      {
#ifdef ME1_WARMUP_FAST
          const auto et0 = preload_active ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
#endif
          progress.Emit("pipelines");
#ifdef ME1_WARMUP_FAST
          if (preload_active) {
              preload_emit_ns.fetch_add(
                  static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now() - et0)
                                       .count()),
                  std::memory_order_relaxed);
          }
#endif
      }
#endif
    }
}

#ifdef ME1_WARMUP_FAST
void DataBase::RecordPreloadPipeline(u64 driver_ns, bool cache_hit) {
    preload_driver_ns.fetch_add(driver_ns, std::memory_order_relaxed);
    if (cache_hit) {
        preload_driver_hits.fetch_add(1, std::memory_order_relaxed);
    }
    preload_pipelines.fetch_add(1, std::memory_order_relaxed);
}
void DataBase::RecordPreloadGraphicsCtor(u64 ctor_ns) {
    if (preload_active) {
        preload_gp_ctor_ns.fetch_add(ctor_ns, std::memory_order_relaxed);
    }
}
void DataBase::RecordPreloadShaderModule(u64 shader_mod_ns) {
    if (preload_active) {
        preload_shader_mod_ns.fetch_add(shader_mod_ns, std::memory_order_relaxed);
    }
}
#endif

void DataBase::FinishPreload() {
#ifdef ME1_WARMUP_FAST
    const auto finish_t0 = preload_active ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
#endif
#ifdef ME1_CACHE_PACK
    ClearPackMemory();
    pack_loaded = false;
    if (!t8_use_archive() && T235::package.empty() && pack_needs_rebuild) {
        pack_needs_rebuild = false;
        if (!pack_write_active.exchange(true, std::memory_order_acq_rel)) {
            if (pack_write_worker.joinable()) {
                pack_write_worker.join();
            }
            const auto dir = cache_path;
            const bool has_baseline = pack_has_baseline;
            const u32 baseline_entries = pack_baseline_entries;
            const u64 baseline_hash = pack_baseline_hash;
            pack_write_worker = std::jthread([dir, has_baseline, baseline_entries, baseline_hash]() {
                Common::SetCurrentThreadName("me1:CachePack");
#ifdef __SWITCH__
                svcSetThreadPriority(kCurThreadHandle, 0x3bu);
#endif
                WritePackFromDisk(dir, has_baseline, baseline_entries, baseline_hash);
                pack_write_active.store(false, std::memory_order_release);
            });
        }
    }
#endif
#ifdef ME1_WARMUP_FAST
    if (preload_active) {
        StopAndClearPreload();
        const auto now = std::chrono::steady_clock::now();
        const double total_ms = std::chrono::duration<double, std::milli>(
                                    now - preload_start)
                                    .count();
        const double finish_ms = std::chrono::duration<double, std::milli>(
                                     now - finish_t0)
                                     .count();
        const double key_ms = static_cast<double>(preload_key_ns.load(std::memory_order_relaxed)) / 1e6;
        const double meta_ms = static_cast<double>(preload_meta_ns.load(std::memory_order_relaxed)) / 1e6;
        const double spv_ms = static_cast<double>(preload_spv_ns.load(std::memory_order_relaxed)) / 1e6;
        const u64 driver_ns = preload_driver_ns.load(std::memory_order_relaxed);
        const u64 gp_ctor_ns = preload_gp_ctor_ns.load(std::memory_order_relaxed);
        const double driver_ms = static_cast<double>(driver_ns) / 1e6;
        const u64 func_ns = preload_func_ns.load(std::memory_order_relaxed);
        const u64 non_deser_ns = preload_load_ns.load(std::memory_order_relaxed) +
                                 gp_ctor_ns +
                                 preload_shader_mod_ns.load(std::memory_order_relaxed);
        const double deser_ms =
            func_ns > non_deser_ns ? static_cast<double>(func_ns - non_deser_ns) / 1e6 : 0.0;
        const double shader_mod_ms =
            static_cast<double>(preload_shader_mod_ns.load(std::memory_order_relaxed)) / 1e6;
        const double pso_ms = driver_ms;
        const double pack_ms = static_cast<double>(preload_pack_load_ns.load(std::memory_order_relaxed)) / 1e6;
        const double emit_ms = static_cast<double>(preload_emit_ns.load(std::memory_order_relaxed)) / 1e6;
        const double ctor_other_ms =
            gp_ctor_ns > driver_ns ? static_cast<double>(gp_ctor_ns - driver_ns) / 1e6 : 0.0;
        const double other_ms = std::max(0.0, total_ms - deser_ms - shader_mod_ms - pso_ms);
        char line[768];
        std::snprintf(
            line, sizeof(line),
            "WARMUP_STATS total_ms=%.2f key_ms=%.2f key_reads=%llu meta_ms=%.2f meta_reads=%llu "
            "spv_ms=%.2f spv_reads=%llu driver_ms=%.2f driver_hits=%llu pipelines=%llu "
            "deser_ms=%.2f shader_mod_ms=%.2f pso_ms=%.2f other_ms=%.2f "
            "pack_ms=%.2f emit_ms=%.2f finish_ms=%.2f ctor_other_ms=%.2f",
            total_ms, key_ms,
            static_cast<unsigned long long>(preload_key_reads.load(std::memory_order_relaxed)),
            meta_ms,
            static_cast<unsigned long long>(preload_meta_reads.load(std::memory_order_relaxed)),
            spv_ms,
            static_cast<unsigned long long>(preload_spv_reads.load(std::memory_order_relaxed)),
            driver_ms,
            static_cast<unsigned long long>(preload_driver_hits.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(preload_pipelines.load(std::memory_order_relaxed)),
            deser_ms, shader_mod_ms, pso_ms, other_ms,
            pack_ms, emit_ms, finish_ms, ctor_other_ms);
        LOG_INFO(Render, "{}", line);
        if (lift_session_mark) {
            lift_session_mark(line);
        }
        preload_active = false;
    }
#endif
    if (t8_use_archive()) {
        mz_zip_writer_init_from_reader(&zip_ar, cache_path.string().c_str());
        ar_is_read_only = false;
    }
}

} // namespace Storage

#else
// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/emulator_settings.h"

#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"

#include <miniz.h>

#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#if defined(ME1_WARMUP_FAST) || defined(ME1_CACHE_PACK)
#include <unordered_map>
#include <unordered_set>
#endif
#if defined(ME1_CACHE_PACK) && defined(__SWITCH__)
extern "C" u32 svcSetThreadPriority(u32 handle, u32 priority);
constexpr u32 kCurThreadHandle = 0xFFFF8000u;
#endif

namespace {

std::mutex submit_mutex{};
u32 num_requests{};
std::condition_variable_any request_cv{};
std::queue<std::packaged_task<void()>> req_queue{};
std::mutex m_request{};

mz_zip_archive zip_ar{};
bool ar_is_read_only{true};

#ifdef ME1_WARMUP_FAST
std::mutex preload_mutex{};
bool preload_active{false};
std::chrono::steady_clock::time_point preload_start{};
std::atomic<u64> preload_key_ns{0}, preload_key_reads{0};
std::atomic<u64> preload_meta_ns{0}, preload_meta_reads{0};
std::atomic<u64> preload_spv_ns{0}, preload_spv_reads{0};
std::atomic<u64> preload_driver_ns{0}, preload_driver_hits{0}, preload_pipelines{0};
std::atomic<u64> preload_gp_ctor_ns{0}, preload_shader_mod_ns{0};
std::atomic<u64> preload_func_ns{0}, preload_load_ns{0};
std::atomic<u64> preload_emit_ns{0}, preload_pack_load_ns{0}, preload_finish_ns{0};
std::unordered_map<std::string, std::vector<u8>> preload_meta_cache{};
std::unordered_map<std::string, std::vector<u32>> preload_spv_cache{};
std::jthread preload_prefetch_worker{};

void ResetPreloadStats() {
    preload_start = std::chrono::steady_clock::now();
    preload_key_ns.store(0, std::memory_order_relaxed);
    preload_key_reads.store(0, std::memory_order_relaxed);
    preload_meta_ns.store(0, std::memory_order_relaxed);
    preload_meta_reads.store(0, std::memory_order_relaxed);
    preload_spv_ns.store(0, std::memory_order_relaxed);
    preload_spv_reads.store(0, std::memory_order_relaxed);
    preload_driver_ns.store(0, std::memory_order_relaxed);
    preload_driver_hits.store(0, std::memory_order_relaxed);
    preload_pipelines.store(0, std::memory_order_relaxed);
    preload_gp_ctor_ns.store(0, std::memory_order_relaxed);
    preload_shader_mod_ns.store(0, std::memory_order_relaxed);
    preload_func_ns.store(0, std::memory_order_relaxed);
    preload_load_ns.store(0, std::memory_order_relaxed);
    preload_emit_ns.store(0, std::memory_order_relaxed);
    preload_pack_load_ns.store(0, std::memory_order_relaxed);
    preload_finish_ns.store(0, std::memory_order_relaxed);
}

void StopAndClearPreload() {
    if (preload_prefetch_worker.joinable()) {
        preload_prefetch_worker.request_stop();
        preload_prefetch_worker.join();
    }
    std::scoped_lock lk{preload_mutex};
    std::unordered_map<std::string, std::vector<u8>>{}.swap(preload_meta_cache);
    std::unordered_map<std::string, std::vector<u32>>{}.swap(preload_spv_cache);
}

void PrefetchMetaAndSpv(std::stop_token stoken, std::filesystem::path pkg_dir,
                        std::filesystem::path rw_dir) {
    Common::SetCurrentThreadName("shadPS4:PreloadPrefetch");
    std::set<std::string> seen_meta, seen_spv;
    std::vector<std::filesystem::path> meta_paths, spv_paths;

    const auto scan_dir = [&](const std::filesystem::path& dir, bool imported) {
        if (dir.empty()) {
            return;
        }
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator{dir, ec}) {
            if (stoken.stop_requested()) {
                return;
            }
            const auto name = entry.path().filename().string();
            if (imported && !T235::files.contains(name)) {
                continue;
            }
            const auto ext = entry.path().extension().string();
            if (ext == ".meta" && seen_meta.insert(name).second) {
                meta_paths.push_back(entry.path());
            } else if (ext == ".spv" && seen_spv.insert(name).second) {
                spv_paths.push_back(entry.path());
            }
        }
    };

    scan_dir(pkg_dir, true);
    scan_dir(rw_dir, false);

    for (const auto& path : meta_paths) {
        if (stoken.stop_requested()) {
            return;
        }
        auto key = path.stem().string();
        {
            std::scoped_lock lk{preload_mutex};
            if (preload_meta_cache.contains(key)) {
                continue;
            }
        }
        std::vector<u8> bytes;
        const auto t0 = std::chrono::steady_clock::now();
        T8::Cache::Read(path, bytes);
        const auto ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        preload_meta_ns.fetch_add(ns, std::memory_order_relaxed);
        preload_meta_reads.fetch_add(1, std::memory_order_relaxed);
        std::scoped_lock lk{preload_mutex};
        preload_meta_cache.try_emplace(std::move(key), std::move(bytes));
    }

    for (const auto& path : spv_paths) {
        if (stoken.stop_requested()) {
            return;
        }
        auto key = path.stem().string();
        {
            std::scoped_lock lk{preload_mutex};
            if (preload_spv_cache.contains(key)) {
                continue;
            }
        }
        std::vector<u8> bytes;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = T8::Cache::Read(path, bytes);
        const auto ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        preload_spv_ns.fetch_add(ns, std::memory_order_relaxed);
        preload_spv_reads.fetch_add(1, std::memory_order_relaxed);

        std::vector<u32> words;
        if (ok && (bytes.size() % sizeof(u32) == 0) && bytes.size() >= 20 &&
            std::memcmp(bytes.data(), "\x03\x02\x23\x07", 4) == 0) {
            words.resize(bytes.size() / sizeof(u32));
            std::memcpy(words.data(), bytes.data(), bytes.size());
        }
        std::scoped_lock lk{preload_mutex};
        preload_spv_cache.try_emplace(std::move(key), std::move(words));
    }
}
#endif

} // namespace

namespace Storage {

void ProcessIO(const std::stop_token& stoken) {
    Common::SetCurrentThreadName("shadPS4:PipelineCacheIO");

    while (!stoken.stop_requested()) {
        {
            std::unique_lock lk{submit_mutex};
            Common::CondvarWait(request_cv, lk, stoken, [&] { return num_requests; });
        }

        if (stoken.stop_requested()) {
            break;
        }

        while (num_requests) {
            std::packaged_task<void()> request{};
            {
                std::scoped_lock lock{m_request};
                if (req_queue.empty()) {
                    continue;
                }
                request = std::move(req_queue.front());
                req_queue.pop();
            }

            if (request.valid()) {
                request();
                request.get_future().wait();
            }

            --num_requests;
        }
    }
}

constexpr std::string GetBlobFileExtension(BlobType type) {
    switch (type) {
    case BlobType::ShaderMeta: {
        return "meta";
    }
    case BlobType::ShaderBinary: {
        return "spv";
    }
    case BlobType::PipelineKey: {
        return "key";
    }
    case BlobType::ShaderProfile: {
        return "bin";
    }
    default:
        UNREACHABLE();
    }
}

void DataBase::Open() {
    if (opened) {
        return;
    }

    const auto& game_info = Common::ElfInfo::Instance();

    using namespace Common::FS;
    if (EmulatorSettings.IsPipelineCacheArchived()) {
        mz_zip_zero_struct(&zip_ar);

        cache_path = GetUserPath(PathType::CacheDir) /
                     std::filesystem::path{game_info.GameSerial()}.replace_extension(".zip");

        if (!mz_zip_reader_init_file(&zip_ar, cache_path.string().c_str(),
                                     MZ_ZIP_FLAG_READ_ALLOW_WRITING) ||
            !mz_zip_validate_archive(&zip_ar, 0)) {
            LOG_INFO(Render, "Cache archive {} is not found or archive is corrupted",
                     cache_path.string().c_str());
            mz_zip_reader_end(&zip_ar);
            mz_zip_writer_init_file(&zip_ar, cache_path.string().c_str(), 0);
        }
    } else {
        cache_path = GetUserPath(PathType::CacheDir) / game_info.GameSerial();
        if (!std::filesystem::exists(cache_path)) {
            std::filesystem::create_directories(cache_path);
        }
    }

    io_worker = std::jthread{ProcessIO};
    opened = true;
}

void DataBase::Close() {
    if (!IsOpened()) {
        return;
    }

    io_worker.request_stop();
    io_worker.join();

    if (EmulatorSettings.IsPipelineCacheArchived()) {
        mz_zip_writer_finalize_archive(&zip_ar);
        mz_zip_writer_end(&zip_ar);
    }

    opened = false;
    LOG_INFO(Render, "Cache dumped");
}

template <typename T>
bool WriteVector(const BlobType type, std::filesystem::path&& path_, std::vector<T>&& v) {
    {
        auto request = std::packaged_task<void()>{[=]() {
            auto path{path_};
            path.replace_extension(GetBlobFileExtension(type));
            if (EmulatorSettings.IsPipelineCacheArchived()) {
                ASSERT_MSG(!ar_is_read_only,
                           "The archive is read-only. Did you forget to call `FinishPreload`?");
                if (!mz_zip_writer_add_mem(&zip_ar, path.string().c_str(), v.data(),
                                           v.size() * sizeof(T), MZ_BEST_COMPRESSION)) {
                    LOG_ERROR(Render, "Failed to add {} to the archive", path.string().c_str());
                }
            } else {
                using namespace Common::FS;
                const auto file = IOFile{path, FileAccessMode::Create};
                file.Write(v);
            }
        }};
        std::scoped_lock lock{m_request};
        req_queue.emplace(std::move(request));
    }

    std::scoped_lock lk{submit_mutex};
    ++num_requests;
    request_cv.notify_one();
    return true;
}

template <typename T>
void LoadVector(BlobType type, std::filesystem::path& path, std::vector<T>& v) {
    using namespace Common::FS;
    path.replace_extension(GetBlobFileExtension(type));
    if (EmulatorSettings.IsPipelineCacheArchived()) {
        int index{-1};
        index = mz_zip_reader_locate_file(&zip_ar, path.string().c_str(), nullptr, 0);
        if (index < 0) {
            LOG_WARNING(Render, "File {} is not found in the archive", path.string().c_str());
            return;
        }
        mz_zip_archive_file_stat stat{};
        mz_zip_reader_file_stat(&zip_ar, index, &stat);
        v.resize(stat.m_uncomp_size / sizeof(T));
        mz_zip_reader_extract_to_mem(&zip_ar, index, v.data(), stat.m_uncomp_size, 0);
    } else {
        const auto file = IOFile{path, FileAccessMode::Read};
        v.resize(file.GetSize() / sizeof(T));
        file.Read(v);
    }
}

bool DataBase::Save(BlobType type, const std::string& name, std::vector<u8>&& data) {
    if (!opened) {
        return false;
    }

    auto path = EmulatorSettings.IsPipelineCacheArchived() ? std::filesystem::path{name}
                                                           : cache_path / name;
    return WriteVector(type, std::move(path), std::move(data));
}

bool DataBase::Save(BlobType type, const std::string& name, std::vector<u32>&& data) {
    if (!opened) {
        return false;
    }

    auto path = EmulatorSettings.IsPipelineCacheArchived() ? std::filesystem::path{name}
                                                           : cache_path / name;
    return WriteVector(type, std::move(path), std::move(data));
}

void DataBase::Load(BlobType type, const std::string& name, std::vector<u8>& data) {
    if (!opened) {
        return;
    }

    auto path = EmulatorSettings.IsPipelineCacheArchived() ? std::filesystem::path{name}
                                                           : cache_path / name;
    return LoadVector(type, path, data);
}

void DataBase::Load(BlobType type, const std::string& name, std::vector<u32>& data) {
    if (!opened) {
        return;
    }

    auto path = EmulatorSettings.IsPipelineCacheArchived() ? std::filesystem::path{name}
                                                           : cache_path / name;
    return LoadVector(type, path, data);
}

void DataBase::ForEachBlob(BlobType type, const std::function<void(std::vector<u8>&& data)>& func) {
    const auto& ext = GetBlobFileExtension(type);
    if (EmulatorSettings.IsPipelineCacheArchived()) {
        const auto num_files = mz_zip_reader_get_num_files(&zip_ar);
        for (int index = 0; index < num_files; ++index) {
            std::array<char, MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE> file_name{};
            file_name.fill(0);
            mz_zip_reader_get_filename(&zip_ar, index, file_name.data(), file_name.size());
            if (std::string{file_name.data()}.ends_with(ext)) {
                mz_zip_archive_file_stat stat{};
                mz_zip_reader_file_stat(&zip_ar, index, &stat);
                std::vector<u8> data(stat.m_uncomp_size);
                mz_zip_reader_extract_to_mem(&zip_ar, index, data.data(), data.size(), 0);
                func(std::move(data));
            }
        }
    } else {
        for (const auto& file_name : std::filesystem::directory_iterator{cache_path}) {
            if (file_name.path().extension().string().ends_with(ext)) {
                using namespace Common::FS;
                const auto& file = IOFile{file_name, FileAccessMode::Read};
                if (file.IsOpen()) {
                    std::vector<u8> data(file.GetSize());
                    file.Read(data);
                    func(std::move(data));
                }
            }
        }
    }
}

void DataBase::FinishPreload() {
    if (EmulatorSettings.IsPipelineCacheArchived()) {
        mz_zip_writer_init_from_reader(&zip_ar, cache_path.string().c_str());
        ar_is_read_only = false;
    }
}

} // namespace Storage

#endif
