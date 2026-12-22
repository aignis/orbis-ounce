// SPDX-License-Identifier: MIT
// Pattern attribution: per-cause atomic counters and frame-delta snapshot modeled on
// cpypwn/bloodborne-ounce (BB_FRAME_STATS, GPL-2.0-or-later, #849).
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <time.h>

extern "C" int lift_capture_io_close_untracked(FILE* f) __attribute__((weak));
extern "C" uint64_t t8_profile_now_ns(void) __attribute__((weak));

namespace T3985 {

inline uint64_t NowNs() {
    if (t8_profile_now_ns) return t8_profile_now_ns();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

inline uint64_t MonotonicMs() {
    struct timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return static_cast<uint64_t>(ts.tv_sec) * 1000ull +
           static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
}

struct CauseCounter {
    std::atomic<uint64_t> count{};
    std::atomic<uint64_t> ns{};

    void Add(uint64_t elapsed_ns) {
        count.fetch_add(1, std::memory_order_relaxed);
        ns.fetch_add(elapsed_ns, std::memory_order_relaxed);
    }

    void Reset() {
        count.store(0, std::memory_order_relaxed);
        ns.store(0, std::memory_order_relaxed);
    }
};

struct CauseSnapshot {
    uint64_t pipe_compiles{};
    uint64_t pipe_compile_ns{};
    uint64_t shader_compiles{};
    uint64_t shader_compile_ns{};
    uint64_t img_creates{};
    uint64_t img_create_ns{};
    uint64_t img_refreshes{};
    uint64_t img_refresh_ns{};
    uint64_t finishes{};
    uint64_t finish_ns{};
    uint64_t img_downloads{};
    uint64_t img_download_ns{};
    uint64_t vkpc_saves{};
    uint64_t vkpc_save_ns{};
};

struct Causes {
    CauseCounter pipe_compile;
    CauseCounter shader_compile;
    CauseCounter img_create;
    CauseCounter img_refresh;
    CauseCounter finish;
    CauseCounter img_download;
    CauseCounter vkpc_save;

    static Causes& Instance() {
        static Causes inst;
        return inst;
    }

    CauseSnapshot Snapshot() const {
        CauseSnapshot s{};
        s.pipe_compiles = pipe_compile.count.load(std::memory_order_relaxed);
        s.pipe_compile_ns = pipe_compile.ns.load(std::memory_order_relaxed);
        s.shader_compiles = shader_compile.count.load(std::memory_order_relaxed);
        s.shader_compile_ns = shader_compile.ns.load(std::memory_order_relaxed);
        s.img_creates = img_create.count.load(std::memory_order_relaxed);
        s.img_create_ns = img_create.ns.load(std::memory_order_relaxed);
        s.img_refreshes = img_refresh.count.load(std::memory_order_relaxed);
        s.img_refresh_ns = img_refresh.ns.load(std::memory_order_relaxed);
        s.finishes = finish.count.load(std::memory_order_relaxed);
        s.finish_ns = finish.ns.load(std::memory_order_relaxed);
        s.img_downloads = img_download.count.load(std::memory_order_relaxed);
        s.img_download_ns = img_download.ns.load(std::memory_order_relaxed);
        s.vkpc_saves = vkpc_save.count.load(std::memory_order_relaxed);
        s.vkpc_save_ns = vkpc_save.ns.load(std::memory_order_relaxed);
        return s;
    }

    CauseSnapshot TakeDelta(CauseSnapshot& prev) const {
        const CauseSnapshot cur = Snapshot();
        auto delta = [](uint64_t c, uint64_t p) -> uint64_t { return c >= p ? c - p : 0; };
        CauseSnapshot d{};
        d.pipe_compiles = delta(cur.pipe_compiles, prev.pipe_compiles);
        d.pipe_compile_ns = delta(cur.pipe_compile_ns, prev.pipe_compile_ns);
        d.shader_compiles = delta(cur.shader_compiles, prev.shader_compiles);
        d.shader_compile_ns = delta(cur.shader_compile_ns, prev.shader_compile_ns);
        d.img_creates = delta(cur.img_creates, prev.img_creates);
        d.img_create_ns = delta(cur.img_create_ns, prev.img_create_ns);
        d.img_refreshes = delta(cur.img_refreshes, prev.img_refreshes);
        d.img_refresh_ns = delta(cur.img_refresh_ns, prev.img_refresh_ns);
        d.finishes = delta(cur.finishes, prev.finishes);
        d.finish_ns = delta(cur.finish_ns, prev.finish_ns);
        d.img_downloads = delta(cur.img_downloads, prev.img_downloads);
        d.img_download_ns = delta(cur.img_download_ns, prev.img_download_ns);
        d.vkpc_saves = delta(cur.vkpc_saves, prev.vkpc_saves);
        d.vkpc_save_ns = delta(cur.vkpc_save_ns, prev.vkpc_save_ns);
        prev = cur;
        return d;
    }

    void Reset() {
        pipe_compile.Reset();
        shader_compile.Reset();
        img_create.Reset();
        img_refresh.Reset();
        finish.Reset();
        img_download.Reset();
        vkpc_save.Reset();
    }
};

struct CauseScope {
    CauseCounter& counter;
    uint64_t start;

    explicit CauseScope(CauseCounter& c) : counter(c), start(NowNs()) {}
    ~CauseScope() {
        const uint64_t end = NowNs();
        counter.Add(end >= start ? end - start : 0);
    }
    CauseScope(const CauseScope&) = delete;
    CauseScope& operator=(const CauseScope&) = delete;
};

struct SlowFrameSample {
    uint64_t frame{};
    uint64_t t_ms{};
    uint64_t total_ns{};
    uint64_t main_cpu_ns{};
    uint64_t main_wall_ns{};
    uint64_t cp_wall_ns{};
    uint64_t cp_cpu_ns{};
    uint64_t scan_ns{};
    uint64_t gpu_ns{};
    uint64_t gpu_submits{};
    uint64_t present_ns{};
    uint64_t ticket_wait_ns{};
    CauseSnapshot causes{};
};

class SlowFrames {
public:
    static constexpr uint64_t kThresholdNs = 50000000ull; // 50 ms
    static constexpr size_t kBufferCap = 4096;
    static constexpr size_t kPubTimesCap = 65536; // ~256 KiB (~18 min @ 60 Hz) before block flush

    static SlowFrames& Instance() {
        static SlowFrames inst;
        return inst;
    }

    void SetLastPresent(uint64_t present_ns, uint64_t ticket_wait_ns) {
        last_present_ns_.store(present_ns, std::memory_order_relaxed);
        last_ticket_wait_ns_.store(ticket_wait_ns, std::memory_order_relaxed);
    }

    void ReadLastPresent(uint64_t& present_ns, uint64_t& ticket_wait_ns) const {
        present_ns = last_present_ns_.load(std::memory_order_relaxed);
        ticket_wait_ns = last_ticket_wait_ns_.load(std::memory_order_relaxed);
    }

    bool Start(const char* path) {
        std::lock_guard<std::mutex> lock(mutex_);
        CloseLocked();
        if (!path || !path[0]) return false;
        std::snprintf(path_, sizeof(path_), "%s", path);
        file_ = std::fopen(path_, "wb");
        used_ = 0;
        pub_count_ = 0;
        if (DeriveSiblingPath(path_, "fps.jsonl", fps_path_, sizeof(fps_path_))) {
            fps_file_ = std::fopen(fps_path_, "wb");
        }
        if (DeriveSiblingPath(path_, "pub-times.bin", pub_path_, sizeof(pub_path_))) {
            pub_file_ = std::fopen(pub_path_, "wb");
        }
        return file_ != nullptr;
    }

    bool StartFromPresentPath(const char* present_path) {
        char derived[512]{};
        if (!DeriveSiblingPath(present_path, "slow-frames.jsonl", derived, sizeof(derived))) {
            return false;
        }
        return Start(derived);
    }

    bool RecordFpsSecond(uint64_t t_s, uint64_t frames, double ms_pub, double max_ms) {
        if (!frames) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!fps_file_) return false;
        char line[256];
        int n = std::snprintf(
            line, sizeof(line),
            "{\"t_s\":%llu,\"frames\":%llu,\"ms_pub\":%.2f,\"max_ms\":%.2f}\n",
            static_cast<unsigned long long>(t_s),
            static_cast<unsigned long long>(frames),
            ms_pub, max_ms);
        if (n <= 0) return false;
        size_t len = static_cast<size_t>(n);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        std::fwrite(line, 1, len, fps_file_);
        std::fflush(fps_file_);
        return true;
    }

    void RecordPubTime(uint64_t total_ns) {
        const uint64_t us64 = (total_ns + 500ull) / 1000ull;
        const uint32_t us = us64 > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(us64);
        std::lock_guard<std::mutex> lock(mutex_);
        if (!pub_file_) return;
        if (pub_count_ >= kPubTimesCap) {
            FlushPubTimesLocked();
        }
        pub_times_[pub_count_++] = us;
    }

    bool Record(const SlowFrameSample& s) {
        if (s.total_ns <= kThresholdNs) return false;
        const uint64_t t_ms = s.t_ms ? s.t_ms : MonotonicMs();
        std::lock_guard<std::mutex> lock(mutex_);
        if (!file_) return false;
        char line[1024];
        int n = std::snprintf(
            line, sizeof(line),
            "{\"frame\":%llu,\"t_ms\":%llu,\"total_ms\":%.2f,\"total_ns\":%llu,"
            "\"main_cpu_ns\":%llu,\"main_wall_ns\":%llu,"
            "\"cp_wall_ns\":%llu,\"cp_cpu_ns\":%llu,\"scan_ns\":%llu,"
            "\"gpu_ns\":%llu,\"gpu_submits\":%llu,"
            "\"present_ns\":%llu,\"ticket_wait_ns\":%llu,"
            "\"pipe_compiles\":%llu,\"pipe_compile_ns\":%llu,"
            "\"shader_compiles\":%llu,\"shader_compile_ns\":%llu,"
            "\"img_creates\":%llu,\"img_create_ns\":%llu,"
            "\"img_refreshes\":%llu,\"img_refresh_ns\":%llu,"
            "\"finishes\":%llu,\"finish_ns\":%llu,"
            "\"img_downloads\":%llu,\"img_download_ns\":%llu,"
            "\"vkpc_saves\":%llu,\"vkpc_save_ns\":%llu}\n",
            static_cast<unsigned long long>(s.frame),
            static_cast<unsigned long long>(t_ms),
            static_cast<double>(s.total_ns) / 1e6,
            static_cast<unsigned long long>(s.total_ns),
            static_cast<unsigned long long>(s.main_cpu_ns),
            static_cast<unsigned long long>(s.main_wall_ns),
            static_cast<unsigned long long>(s.cp_wall_ns),
            static_cast<unsigned long long>(s.cp_cpu_ns),
            static_cast<unsigned long long>(s.scan_ns),
            static_cast<unsigned long long>(s.gpu_ns),
            static_cast<unsigned long long>(s.gpu_submits),
            static_cast<unsigned long long>(s.present_ns),
            static_cast<unsigned long long>(s.ticket_wait_ns),
            static_cast<unsigned long long>(s.causes.pipe_compiles),
            static_cast<unsigned long long>(s.causes.pipe_compile_ns),
            static_cast<unsigned long long>(s.causes.shader_compiles),
            static_cast<unsigned long long>(s.causes.shader_compile_ns),
            static_cast<unsigned long long>(s.causes.img_creates),
            static_cast<unsigned long long>(s.causes.img_create_ns),
            static_cast<unsigned long long>(s.causes.img_refreshes),
            static_cast<unsigned long long>(s.causes.img_refresh_ns),
            static_cast<unsigned long long>(s.causes.finishes),
            static_cast<unsigned long long>(s.causes.finish_ns),
            static_cast<unsigned long long>(s.causes.img_downloads),
            static_cast<unsigned long long>(s.causes.img_download_ns),
            static_cast<unsigned long long>(s.causes.vkpc_saves),
            static_cast<unsigned long long>(s.causes.vkpc_save_ns));
        if (n <= 0) return false;
        size_t len = static_cast<size_t>(n);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        if (used_ + len > kBufferCap) {
            FlushLocked();
        }
        if (len > kBufferCap) {
            std::fwrite(line, 1, len, file_);
            std::fflush(file_);
        } else {
            std::memcpy(buf_ + used_, line, len);
            used_ += len;
        }
        return true;
    }

    void Flush() {
        std::lock_guard<std::mutex> lock(mutex_);
        FlushLocked();
    }

    void Stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        CloseLocked();
    }

private:
    SlowFrames() = default;
    ~SlowFrames() { Stop(); }

    void FlushLocked() {
        if (file_ && used_ > 0) {
            std::fwrite(buf_, 1, used_, file_);
            std::fflush(file_);
            used_ = 0;
        }
    }

    static bool DeriveSiblingPath(const char* src, const char* filename, char* dst, size_t cap) {
        if (!src || !src[0] || !filename || !filename[0] || !dst || cap == 0) return false;
        const char* slash = std::strrchr(src, '/');
        const char* bslash = std::strrchr(src, '\\');
        const char* sep = (bslash && (!slash || bslash > slash)) ? bslash : slash;
        size_t name_len = std::strlen(filename);
        if (sep) {
            size_t dir_len = static_cast<size_t>(sep - src + 1);
            if (dir_len + name_len + 1 > cap) return false;
            std::memcpy(dst, src, dir_len);
            std::snprintf(dst + dir_len, cap - dir_len, "%s", filename);
        } else {
            if (name_len + 1 > cap) return false;
            std::snprintf(dst, cap, "%s", filename);
        }
        return true;
    }

    static void CloseFile(FILE*& fp) {
        if (!fp) return;
        if (lift_capture_io_close_untracked) {
            lift_capture_io_close_untracked(fp);
        } else {
            std::fflush(fp);
            std::fclose(fp);
        }
        fp = nullptr;
    }

    void FlushPubTimesLocked() {
        if (pub_file_ && pub_count_ > 0) {
            std::fwrite(pub_times_, sizeof(uint32_t), pub_count_, pub_file_);
            std::fflush(pub_file_);
            pub_count_ = 0;
        }
    }

    void CloseLocked() {
        if (file_) {
            FlushLocked();
            CloseFile(file_);
        }
        if (pub_file_) {
            FlushPubTimesLocked();
            CloseFile(pub_file_);
        }
        CloseFile(fps_file_);
    }

    std::mutex mutex_;
    FILE* file_{};
    FILE* fps_file_{};
    FILE* pub_file_{};
    char path_[512]{};
    char fps_path_[512]{};
    char pub_path_[512]{};
    char buf_[kBufferCap]{};
    size_t used_{};
    uint32_t pub_times_[kPubTimesCap]{};
    size_t pub_count_{};
    std::atomic<uint64_t> last_present_ns_{};
    std::atomic<uint64_t> last_ticket_wait_ns_{};
};

} // namespace T3985

extern "C" inline __attribute__((used)) uint64_t lift_vc_img_creates(void) {
    return T3985::Causes::Instance().img_create.count.load(std::memory_order_relaxed);
}

extern "C" inline __attribute__((used)) void t3985_slow_frames_stop(void) {
    T3985::SlowFrames::Instance().Stop();
}
