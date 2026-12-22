// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Attribution: adapted from shadPS4 PR #5582 (occlusion query pool ring, no #5585 predication).

#pragma once

#include "common/types.h"

namespace Vulkan {
class Instance;
class Scheduler;
} // namespace Vulkan

namespace T8::OcclusionQuery {

struct Stats {
    u64 issued = 0;
    u64 real = 0;
    u64 synth = 0;
    u64 zero = 0;
    u64 end_prevalid = 0;
    u64 timeout = 0;
};

void Init(const Vulkan::Scheduler* scheduler, const Vulkan::Instance& instance);
void Destroy(Vulkan::Scheduler* scheduler);
void OnNewCommandBuffer(Vulkan::Scheduler& scheduler);
void PollCompleted(Vulkan::Scheduler& scheduler);
bool HasPending(const Vulkan::Scheduler& scheduler);
bool HasPendingInCurrentTick(const Vulkan::Scheduler& scheduler);
void BeginQuery(Vulkan::Scheduler& scheduler);
void OnBeginRendering(Vulkan::Scheduler& scheduler);
void EndQuery(Vulkan::Scheduler& scheduler, u64* guest_addr);
void EnsureClosed(Vulkan::Scheduler& scheduler);
Stats TakeStats();

} // namespace T8::OcclusionQuery
