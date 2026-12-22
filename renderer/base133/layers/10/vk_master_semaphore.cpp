#include "terminal_gpu.h"
#include "blackbox116.h"
#include "journal115.h"
#include "t272_stage_diag.h"
#include "t63_submit_gate.h"
#include "t8_cp_scope_prof.h"
// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <limits>
#include "video_core/renderer_vulkan/vk_instance.h"
#include "t514_device_fault.h"
#include "video_core/renderer_vulkan/vk_master_semaphore.h"

#include "common/assert.h"
#include "t249_oom_retry.h"
#ifdef __SWITCH__
extern "C" void t33_fatal(const char*,int32_t);
#endif

namespace Vulkan {

constexpr u64 WAIT_TIMEOUT = std::numeric_limits<u64>::max();

MasterSemaphore::MasterSemaphore(const Instance& instance_) : instance{instance_} {
    const vk::StructureChain semaphore_chain = {
        vk::SemaphoreCreateInfo{},
        vk::SemaphoreTypeCreateInfo{
            .semaphoreType = vk::SemaphoreType::eTimeline,
            .initialValue = 0,
        },
    };
    auto [semaphore_result, sem] =
        instance.GetDevice().createSemaphoreUnique(semaphore_chain.get());
    TerminalGPU::Error("gpu.create_semaphore",int(semaphore_result));
    ASSERT_MSG(semaphore_result == vk::Result::eSuccess, "Failed to create master semaphore: {}",
               vk::to_string(semaphore_result));
    semaphore = std::move(sem);
}

MasterSemaphore::~MasterSemaphore() = default;

void MasterSemaphore::Refresh() {
    T8_CP_PROF_SCOPE(MasterSemaphore_Refresh);
    u64 this_tick{};
    u64 counter{};
    do {
        this_tick = gpu_tick.load(std::memory_order_acquire);
        auto [counter_result, cntr] = instance.GetDevice().getSemaphoreCounterValue(*semaphore);
        TerminalGPU::Error("gpu.counter",int(counter_result));
        if(counter_result==vk::Result::eErrorDeviceLost) {Blackbox116::Dump("DeviceLost/counter", [&] { Journal115::Fatal(); T514::DeviceLost(instance.GetDevice(),instance.GetGraphicsQueue(),"counter"); });}
#ifdef __SWITCH__
        if(counter_result==vk::Result::eErrorDeviceLost) t33_fatal("vkGetSemaphoreCounterValue",static_cast<int32_t>(counter_result));
#endif
        T272::RefreshResult(static_cast<int32_t>(counter_result),this_tick,reinterpret_cast<uintptr_t>(__builtin_extract_return_addr(__builtin_return_address(0))));
        ASSERT_MSG(counter_result == vk::Result::eSuccess,
                   "Failed to get master semaphore value: {}", vk::to_string(counter_result));
        Blackbox116::Observed(cntr,1);
        counter = cntr;
        if (counter < this_tick) {
            return;
        }
    } while (!gpu_tick.compare_exchange_weak(this_tick, counter, std::memory_order_release,
                                             std::memory_order_relaxed));
}

void MasterSemaphore::Wait(u64 tick) {
    // Existing callers require completion before reusing or destroying resources.
    while (Wait(tick, WAIT_TIMEOUT) != vk::Result::eSuccess) {}
}

vk::Result MasterSemaphore::Wait(u64 tick, u64 timeout_ns) {
    T8_CP_PROF_SCOPE(MasterSemaphore_Wait);
    if (IsFree(tick)) { T63::Result(0); return vk::Result::eSuccess; }
    Refresh();
    if (IsFree(tick)) { T63::Result(0); return vk::Result::eSuccess; }
    const vk::SemaphoreWaitInfo wait_info{
        .semaphoreCount=1,.pSemaphores=&semaphore.get(),.pValues=&tick};
    const auto result=instance.GetDevice().waitSemaphores(&wait_info,timeout_ns);
    TerminalGPU::Error("gpu.wait",int(result));
    if(result==vk::Result::eSuccess) Blackbox116::Observed(tick,2);
    T63::Result(static_cast<int32_t>(result));
    if(result==vk::Result::eErrorDeviceLost) {Blackbox116::Dump("DeviceLost/wait", [&] { Journal115::Fatal(); T514::DeviceLost(instance.GetDevice(),instance.GetGraphicsQueue(),"wait"); });}
#ifdef __SWITCH__
    if(result==vk::Result::eErrorDeviceLost) { t33_fatal("vkWaitSemaphores",static_cast<int32_t>(result)); ASSERT_MSG(false,"Device lost during wait"); }
#endif
    ASSERT_MSG(result!=vk::Result::eErrorDeviceLost,"Device lost during wait");
    if(result==vk::Result::eSuccess) Refresh();
    return result;
}
} // namespace Vulkan
