// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef __SWITCH__
#include "t8_guest_memory.h"
#include <string_view>
enum GpuReadbacksMode{Disabled,Relaxed,Precise};
struct T8Settings {
 int GetGpuId()const{return 0;}std::string_view GetPresentMode()const{return "Fifo";}
 int GetRcasAttenuation()const{return 0;}
 GpuReadbacksMode GetReadbacksMode()const{return Disabled;}
 bool IsCopyGpuBuffers()const{return true;}
 bool IsDirectMemoryAccessEnabled()const{return false;}
 bool IsDumpShaders()const{return false;}
 bool IsFsrEnabled()const{return false;}
 bool IsHdrAllowed()const{return false;}
 bool IsNullGPU()const{return false;}
 bool IsPatchShaders()const{return false;}
 bool IsPipelineCacheArchived()const{return false;}
 bool IsPipelineCacheEnabled()const{return true;}
 bool IsRcasEnabled()const{return false;}
 bool IsReadbackLinearImagesEnabled()const{return false;}
 bool IsRenderdocEnabled()const{return false;}
 bool IsShaderCollect()const{return false;}
 bool IsVkCrashDiagnosticEnabled()const{return false;}
 bool IsVkGuestMarkersEnabled()const{return false;}
 bool IsVkHostMarkersEnabled()const{return false;}
 bool IsVkValidationCoreEnabled()const{return false;}
 bool IsVkValidationEnabled()const{return false;}
 bool IsVkValidationGpuEnabled()const{return false;}
 bool IsVkValidationSyncEnabled()const{return false;}
};
inline const T8Settings EmulatorSettings{};
#else
#include_next "core/emulator_settings.h"
#endif
