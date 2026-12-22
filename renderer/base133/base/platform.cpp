#include "lift_session.h"
#include "t8_build_cache.h"
#include "lift_2c0.h"
#include <cstring>
// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone platform boundary; no emulated CPU or guest OS services.
#define XXH_STATIC_LINKING_ONLY
#define XXH_IMPLEMENTATION
#include <xxhash.h>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cxxabi.h>
#include <exception>
#include <unistd.h>
#include "t8_guest_memory.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/thread.h"
#include "common/rdtsc.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/gnmdriver/gnmdriver.h"
#include "video_core/renderdoc.h"
namespace Common::Log {
bool g_should_append=false;
std::unordered_map<std::string_view,std::shared_ptr<spdlog::logger>> ALL_LOGGERS;
void Setup(std::string_view){
 char path[512];if(!lift_session_path(path,sizeof path,"sdmc:/me1/t8-upstream.log"))std::abort();
 auto logger=std::make_shared<spdlog::logger>("t8",std::make_shared<spdlog::sinks::basic_file_sink_mt>(path,false));
 logger->set_level(spdlog::level::info);logger->flush_on(spdlog::level::info);
 for(auto name:{Class::Common,Class::Common_Filesystem,Class::Common_Memory,Class::Config,Class::Core,Class::Core_Devices,Class::Core_Linker,Class::Debug,Class::Frontend,Class::IPC,Class::ImGui,Class::Input,Class::Kernel,Class::Kernel_Event,Class::Kernel_Fs,Class::Kernel_Pthread,Class::Kernel_Sce,Class::Kernel_Vmm,Class::KeyManager,Class::Lib,Class::Lib_Ajm,Class::Lib_AppContent,Class::Lib_Audio3d,Class::Lib_AudioIn,Class::Lib_AudioOut,Class::Lib_AvPlayer,Class::Lib_Camera,Class::Lib_CommonDlg,Class::Lib_CompanionHttpd,Class::Lib_CompanionUtil,Class::Lib_ContentExport,Class::Lib_DiscMap,Class::Lib_ErrorDialog,Class::Lib_Fiber,Class::Lib_Font,Class::Lib_FontFt,Class::Lib_GameLiveStreaming,Class::Lib_GnmDriver,Class::Lib_Hmd,Class::Lib_HmdSetupDialog,Class::Lib_Http,Class::Lib_Http2,Class::Lib_Ime,Class::Lib_ImeDialog,Class::Lib_Jpeg,Class::Lib_Kernel,Class::Lib_LibcInternal,Class::Lib_Mouse,Class::Lib_Move,Class::Lib_MsgDlg,Class::Lib_Net,Class::Lib_NetCtl,Class::Lib_Ngs2,Class::Lib_NpAuth,Class::Lib_NpCommerce,Class::Lib_NpCommon,Class::Lib_NpManager,Class::Lib_NpMatching2,Class::Lib_NpSignaling,Class::Lib_NpPartner,Class::Lib_NpParty,Class::Lib_NpProfileDialog,Class::Lib_NpScore,Class::Lib_NpSnsFacebookDialog,Class::Lib_NpTrophy,Class::Lib_NpTus,Class::Lib_NpWebApi,Class::Lib_NpWebApi2,Class::Lib_Pad,Class::Lib_PlayGo,Class::Lib_PlayGoDialog,Class::Lib_Png,Class::Lib_Random,Class::Lib_RazorCpu,Class::Lib_Remoteplay,Class::Lib_Rtc,Class::Lib_Rudp,Class::Lib_SaveData,Class::Lib_SaveDataDialog,Class::Lib_Screenshot,Class::Lib_SharePlay,Class::Lib_SigninDialog,Class::Lib_Ssl,Class::Lib_Ssl2,Class::Lib_SysModule,Class::Lib_SystemGesture,Class::Lib_SystemService,Class::Lib_Usbd,Class::Lib_UserService,Class::Lib_Vdec2,Class::Lib_VideoOut,Class::Lib_Videodec,Class::Lib_VideoRecording,Class::Lib_Voice,Class::Lib_VrTracker,Class::Lib_WebBrowserDialog,Class::Lib_Zlib,Class::Loader,Class::Log,Class::NpHandler,Class::Render,Class::Render_Recompiler,Class::Render_Vulkan,Class::ShadNet,Class::Tty})ALL_LOGGERS[name]=logger;
 T8::Note("standalone log sink active");
}
void Flush(){for(auto& [name,logger]:ALL_LOGGERS)if(logger)logger->flush();}
}
extern "C" void t33_fatal(const char*,int32_t) __attribute__((weak));
extern "C" void lift_crash_write_raw_event(const char *tag, const char *detail, uint64_t pc) __attribute__((weak));
extern "C" void lift_tanda_note_crash_reason(const char *reason) __attribute__((weak));

static void t8_raw_fatal_report(const char *tag, const char *op, uint64_t caller_pc) {
    if (lift_crash_write_raw_event) {
        lift_crash_write_raw_event(tag, op, caller_pc);
    }
    if (lift_tanda_note_crash_reason) {
        lift_tanda_note_crash_reason(tag);
    }
    if (t33_fatal) {
        t33_fatal(op, INT32_MIN);
    }
    (void)lift_session_failure(tag, op, INT64_MIN, 0, -1, 0);
}

void assert_fail_impl() {
    uint64_t caller = (uint64_t)(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0));
    t8_raw_fatal_report("assert", "upstream_assert", caller);
    std::abort();
}

[[noreturn]] void unreachable_impl() {
    uint64_t caller = (uint64_t)(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0));
    t8_raw_fatal_report("unreachable", "upstream_unreachable", caller);
    std::abort();
}

namespace {
[[noreturn]] void t8_terminate_handler() noexcept {
    static std::atomic<int> in_terminate{0};
    if (in_terminate.exchange(1, std::memory_order_acq_rel) == 0) {
        uint64_t caller = (uint64_t)(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0));
        const char *detail = "std_terminate";
        if (std::type_info *ti = abi::__cxa_current_exception_type()) {
            if (const char *name = ti->name(); name && *name) {
                detail = name;
            }
        }
        t8_raw_fatal_report("terminate", detail, caller);
    }
    std::abort();
}

__attribute__((constructor)) void t8_install_terminate_handler() {
    std::set_terminate(&t8_terminate_handler);
}
} // namespace
namespace Common {
thread_local std::string t8_thread_name="T8Main";
void SetCurrentThreadName(const char* name){t8_thread_name=name; lift_2c0_bind(name,0);}
std::string GetCurrentThreadName(){return t8_thread_name;}
u64 EstimateRDTSCFrequency(){u64 f;asm volatile("mrs %0, cntfrq_el0":"=r"(f));return f;}
}
namespace Common::FS {
const std::filesystem::path& GetUserPath(PathType){
#ifdef __SWITCH__
 static const std::filesystem::path p("sdmc:/me1/t8-cache");
 return p;
#else
 static std::filesystem::path p;
 if(const char* env=std::getenv("ME1_T8_CACHE_DIR"); env && *env){
  p=std::filesystem::path(env);
 }else if(p.empty()){
  p=std::filesystem::temp_directory_path()/"me1-t8-cache";
 }
 return p;
#endif
}
std::string GetUserPathString(PathType p){return GetUserPath(p).string();}
std::string PathToUTF8String(const std::filesystem::path& p){return p.string();}
bool ValidatePath(const std::filesystem::path& p){return !p.empty();}
}
namespace Libraries::Kernel {
s32 PS4_SYSV_ABI sceKernelIsNeoMode(){static bool once=(T8::Note("sceKernelIsNeoMode=false; PS4 capture mode"),true);(void)once;return false;}
u64 PS4_SYSV_ABI sceKernelGetTscFrequency(){static bool once=(T8::Note("clock frequency from CNTFRQ_EL0; counter CNTPCT_EL0"),true);(void)once;return Common::EstimateRDTSCFrequency();}
u64 PS4_SYSV_ABI sceKernelReadTsc(){return Common::FencedRDTSC();}
}
namespace Libraries::GnmDriver {
u32 PS4_SYSV_ABI sceGnmGetGpuCoreClockFrequency(){static bool once=(T8::Note("PS4 GPU clock model=800000000, same as upstream non-Neo"),true);(void)once;return 800000000;}
}
namespace VideoCore {
void StartCapture(){static bool once=(T8::Note("RenderDoc capture disabled"),true);(void)once;}
void EndCapture(){static bool once=(T8::Note("RenderDoc end capture disabled"),true);(void)once;}
bool IsRenderDocLoaded(){return false;}
}
