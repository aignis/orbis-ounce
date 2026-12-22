// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>

// Consumer contract for T672. Producer owns synchronization and returns a cached,
// coherent snapshot without GPU waits, file IO, reset-on-read or query submission.
// Zero return / missing symbol means unavailable. Caller initializes size/version;
// producer must reject unsupported ABI. All counters cover the SAME completed
// window, with frames > 0; ns totals divide by frames, never by wall duration.
// CPU consumed may exceed wall time with multiple threads. Stages overlap: do not sum.
// Producer clears validity for stale/incomplete data. No fallback from requested
// configuration, swapchain dimensions, utilization percentages or Finish waits.
struct T8HudMeasurements {
    uint32_t size = sizeof(T8HudMeasurements), version = 1;
    uint64_t frames = 0;
    uint64_t guest_cpu_ns = 0, guest_elapsed_ns = 0;
    uint64_t cp_cpu_ns = 0, cp_elapsed_ns = 0, gpu_elapsed_ns = 0;
    uint32_t valid = 0;
    uint32_t scene_width = 0, scene_height = 0;
    uint32_t scene_origin = 0; // 1=scene viewport, 2=scene scissor; effective area, not allocation
    uint64_t sample_age_ms = 0, draw_ordinal = 0, gpu_submits = 0;
    uint32_t config_status = 0; // 0 unknown, 1 applied, 2 error
    uint32_t requested_height = 0; // explicit request only; 0=unknown/original/dynamic
};
enum : uint32_t {
    T8HudGuestCpu=1, T8HudGuestElapsed=2, T8HudCpCpu=4,
    T8HudCpElapsed=8, T8HudGpuElapsed=16, T8HudScene=32,
    T8HudRequested=64
};
extern "C" int t8_hud_measurements_snapshot(T8HudMeasurements*) __attribute__((weak));
extern "C" uint64_t lift_overlay_guest_elapsed_ns(uint64_t* ts_ns_out) __attribute__((weak));
extern "C" int t8_cp_elapsed_snapshot(uint64_t* ns_out, uint64_t* ts_ns_out) __attribute__((weak));
extern "C" uint64_t t8_profile_now_ns(void) __attribute__((weak));
namespace T8::HudMeasurements {
inline uint64_t NowNs() {
    if (t8_profile_now_ns) return t8_profile_now_ns();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline T8HudMeasurements Read() {
    T8HudMeasurements s;
    if (!t8_hud_measurements_snapshot || !t8_hud_measurements_snapshot(&s) ||
        s.size != sizeof(s) || s.version != 1) return {};
    const uint64_t now_ns = NowNs();
    if (!(s.valid & T8HudGuestElapsed) && lift_overlay_guest_elapsed_ns) {
        uint64_t ts = 0;
        const uint64_t ns = lift_overlay_guest_elapsed_ns(&ts);
        if (ts != 0 && now_ns >= ts && (now_ns - ts) <= 3000000000ull) {
            s.guest_elapsed_ns = ns * (s.frames ? s.frames : 1);
            s.valid |= T8HudGuestElapsed;
            if (!s.frames) s.frames = 1;
        }
    }
    if (!(s.valid & T8HudCpElapsed) && t8_cp_elapsed_snapshot) {
        uint64_t ns = 0, ts = 0;
        if (t8_cp_elapsed_snapshot(&ns, &ts) && ts != 0 && now_ns >= ts && (now_ns - ts) <= 3000000000ull) {
            s.cp_elapsed_ns = ns * (s.frames ? s.frames : 1);
            s.valid |= T8HudCpElapsed;
            if (!s.frames) s.frames = 1;
        }
    }
    return s;
}
inline void Time(char* dst, size_t n, const T8HudMeasurements& s, uint32_t flag, uint64_t ns) {
    if ((s.valid & flag) && s.frames)
        std::snprintf(dst,n,"%.2f",double(ns)/double(s.frames)/1e6);
    else std::snprintf(dst,n,"sin medida");
}
inline void Format(char* dst, size_t n, const T8HudMeasurements& s, uint32_t out_w, uint32_t out_h) {
    char gc[32],ge[32],cc[32],ce[32],gpu[32],gsub[24],scene[112],req[32];
    const bool classified = s.scene_origin==1 || s.scene_origin==2;
    const bool old = s.sample_age_ms>5000; // Collector observation window, not the current frame.
    Time(gc,sizeof gc,s,T8HudGuestCpu,s.guest_cpu_ns);
    Time(ge,sizeof ge,s,T8HudGuestElapsed,s.guest_elapsed_ns);
    Time(cc,sizeof cc,s,T8HudCpCpu,s.cp_cpu_ns);
    Time(ce,sizeof ce,s,T8HudCpElapsed,s.cp_elapsed_ns);
    Time(gpu,sizeof gpu,s,T8HudGpuElapsed,s.gpu_elapsed_ns);
    if ((s.valid&T8HudGpuElapsed) && s.frames)
        std::snprintf(gsub,sizeof gsub,"%llu",(unsigned long long)s.gpu_submits);
    else std::snprintf(gsub,sizeof gsub,"sin dato");
    if ((s.valid&T8HudScene) && s.scene_width && s.scene_height &&
        (s.scene_origin>=1 && s.scene_origin<=3))
        std::snprintf(scene,sizeof scene,"%ux%u (%s%s)",s.scene_width,s.scene_height,s.scene_origin==1?"scene viewport":s.scene_origin==2?"scene scissor":"pase sin clasificar",old?"; muestra antigua":"");
    else std::snprintf(scene,sizeof scene,"%s",old && s.scene_width?"muestra antigua; sin medida actual":"sin medida");
    if ((s.valid&T8HudRequested) && s.requested_height)
        std::snprintf(req,sizeof req,"%up",s.requested_height);
    else std::snprintf(req,sizeof req,"sin dato");
    std::snprintf(dst,n,"%s %s\nSOLICITADA %s | SALIDA %ux%u\nGUEST principal CPU %s ms ultimo frame\nGUEST transcurrida %s ms ultimo frame\nCP CPU consumida %s ms ultimo frame\nCP transcurrida %s ms ultimo frame\nGPU transcurrida %s ms/frame (%s submits)\nCONFIG %s | pase draw %llu edad %llu ms",classified?"ESCENA":"PASE (escena sin identificar)",scene,req,out_w,out_h,gc,ge,cc,ce,gpu,gsub,s.config_status==1?"archivo transformado":s.config_status==2?"error":"sin verificar",(unsigned long long)s.draw_ordinal,(unsigned long long)s.sample_age_ms);
}
}
