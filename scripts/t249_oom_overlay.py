#!/usr/bin/env python3
"""T249 M1 over exact19: bounded retry after VK_ERROR_OUT_OF_DEVICE_MEMORY.

Inputs are read-only: --source is the exact19 overlay (buffer.cpp, buffer_cache.cpp,
vk_instance.cpp), --platform the exact18 platform overlay (vk_scheduler.cpp,
texture_cache.cpp). Only the Switch branch (text before the first '#else') changes;
class layouts and headers are untouched. Five sources are emitted.
T198 contributes only vkFreeMemory accounting; its pre-reserve drain is NOT applied.
"""
import argparse, hashlib, json
from pathlib import Path

p = argparse.ArgumentParser()
for name in ['source', 'platform', 'output']:
    p.add_argument('--' + name, type=Path, required=True)
a = p.parse_args()
EXPECTED = {  # exact19 / exact18 inputs
    'buffer_cache/buffer.cpp': None, 'buffer_cache/buffer_cache.cpp':
    'a74cfa216c058b6e4f83c6712e643a8f11917b6a86404d3246a9509ec16a92fb',
    'renderer_vulkan/vk_instance.cpp': None, 'renderer_vulkan/vk_scheduler.cpp': None,
    'texture_cache/texture_cache.cpp': None}


def once(s, old, new):
    assert s.count(old) == 1, (old[:80], s.count(old))
    return s.replace(old, new, 1)


def switch_only(s, edit):
    """Edit only the Switch branch of a file-level '#ifdef __SWITCH__ ... #else host'.
    Files without a file-level host branch (buffer.cpp) are Switch sources as a whole."""
    lines = s.splitlines(keepends=True)
    first = next(i for i, l in enumerate(lines) if l.startswith('#if'))
    if lines[first].strip() != '#ifdef __SWITCH__':
        raise AssertionError(lines[first])
    depth, split = 0, None
    for i, l in enumerate(lines[first:], first):
        if l.startswith(('#if', '#ifdef', '#ifndef')):
            depth += 1
        elif l.startswith('#endif'):
            depth -= 1
            if depth == 0 and i != len(lines) - 1 and split is None:
                # Leading local guard (e.g. lines 1-4): not the file-level branch.
                if all(not x.startswith('#else') for x in lines[first:i]):
                    continue
        elif l.startswith('#else') and depth == 1 and split is None:
            split = i
    if split is None:
        return edit(s)
    head, tail = ''.join(lines[:split]), ''.join(lines[split:])
    assert tail.startswith('#else')
    return edit(head) + tail


result, origins = {}, {}
for rel in EXPECTED:
    base = a.platform if rel in ('renderer_vulkan/vk_scheduler.cpp', 'texture_cache/texture_cache.cpp') else a.source
    f = base / 'src/video_core' / rel
    raw = f.read_bytes()
    if EXPECTED[rel]:
        assert hashlib.sha256(raw).hexdigest() == EXPECTED[rel], rel
    s = raw.decode()
    assert 'T249::' not in s and 'T198::' not in s, rel
    origins[rel] = {'path': str(f), 'sha256': hashlib.sha256(raw).hexdigest()}

    if rel == 'buffer_cache/buffer.cpp':
        def edit(h):
            h = once(h, '#include <vk_mem_alloc.h>\n', '#include <vk_mem_alloc.h>\n#include "t249_oom_retry.h"\n')
            h = once(h, 'namespace VideoCore {\n', '''namespace VideoCore {

// T249: the scheduler that owns a Buffer under construction, for UniqueBuffer::Create.
static thread_local Vulkan::Scheduler* t249_scheduler{};
struct T249SchedulerScope {
    Vulkan::Scheduler* previous;
    explicit T249SchedulerScope(Vulkan::Scheduler* s) : previous{t249_scheduler} { t249_scheduler = s; }
    ~T249SchedulerScope() { t249_scheduler = previous; }
};
''')
            h = once(h, '''    t196_vma_begin(buffer_ci_unsafe.size);
    VkResult result = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &alloc_ci, &unsafe_buffer,
                                      &allocation, out_alloc_info);
''', '''    // Each attempt leaves its own T196 vma_failure record; M1 adds one oom_retry record.
    const auto attempt = [&]() -> VkResult {
        t196_vma_begin(buffer_ci_unsafe.size);
        const VkResult r = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &alloc_ci,
                                           &unsafe_buffer, &allocation, out_alloc_info);
        t196_vma_end(static_cast<int32_t>(r));
        return r;
    };
    const auto wait = [&](u64 tick, u64 timeout_ns) -> VkResult {
        const vk::Semaphore timeline = t249_scheduler->GetMasterSemaphore()->Handle();
        const vk::SemaphoreWaitInfo wait_info = {
            .semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &tick};
        return static_cast<VkResult>(device.waitSemaphores(&wait_info, timeout_ns));
    };
    VkResult result = T249::CreateWithRetry(t249_scheduler, allocator, buffer_ci_unsafe.size,
                                            attempt, wait);
''')
            h = once(h, '''#ifdef __SWITCH__
    t196_vma_end(static_cast<int32_t>(result));
    if (result != VK_SUCCESS) t8_oom_report(''', '''#ifdef __SWITCH__
    if (result != VK_SUCCESS) t8_oom_report(''')
            h = once(h, '''    VmaAllocationInfo alloc_info{};
    buffer.Create(buffer_ci, usage, &alloc_info);
''', '''    VmaAllocationInfo alloc_info{};
    {
        T249SchedulerScope t249_scope{scheduler};
        buffer.Create(buffer_ci, usage, &alloc_info);
    }
''')
            return h
        s = switch_only(s, edit)
    elif rel == 'buffer_cache/buffer_cache.cpp':
        def edit(h):
            h = once(h, '#include "t196_buffer_diag.h"\n', '#include "t196_buffer_diag.h"\n#include "t249_oom_retry.h"\n')
            h = once(h, '''    scheduler.DeferOperation([this, buffer_id, bytes, address, retirement] {
        slot_buffers.erase(buffer_id);
        t196_lifetime("destroy", buffer_id.index, address, bytes, scheduler.CurrentTick(),
                       scheduler.GetMasterSemaphore()->KnownGpuTick(), retirement);
    });''', '''    const auto destroy = [this, buffer_id, bytes, address, retirement] {
        slot_buffers.erase(buffer_id);
        t196_lifetime("destroy", buffer_id.index, address, bytes, scheduler.CurrentTick(),
                       scheduler.GetMasterSemaphore()->KnownGpuTick(), retirement);
    };
    // T249: a retirement of the current draw may still be referenced by its
    // bindings; an M1 recovery moves it to a later tick instead of destroying it.
    scheduler.DeferOperation([this, destroy, epoch = T249::Epoch()]() mutable {
        if (T249::KeepYoung(epoch)) {
            ++T249::kept_young;
            scheduler.DeferOperation(std::move(destroy));
            return;
        }
        destroy();
    });''')
            h = once(h, '''    const auto& regs = liverpool->regs;
    Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attributes;''', '''    const auto& regs = liverpool->regs;
    // T249: from here to the draw, vertex input/binding state lives in the current
    // command buffer; M1 must not switch command buffers.
    T249::OnVertexStateRecorded();
    Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attributes;''')
            return h
        s = switch_only(s, edit)
    elif rel == 'texture_cache/texture_cache.cpp':
        def edit(h):
            h = once(h, '#include "video_core/texture_cache/texture_cache.h"\n',
                     '#include "video_core/texture_cache/texture_cache.h"\n#include "t249_oom_retry.h"\n')
            h = once(h, '''    // Reclaim image and any image views it references.
    scheduler.DeferOperation([this, image_id] {
        Image& image = slot_images[image_id];
        for (auto& backing : image.backing_images) {
            for (const ImageViewId image_view_id : backing.image_view_ids) {
                slot_image_views.erase(image_view_id);
            }
        }
        slot_images.erase(image_id);
    });''', '''    // Reclaim image and any image views it references.
    const auto reclaim = [this, image_id] {
        Image& image = slot_images[image_id];
        for (auto& backing : image.backing_images) {
            for (const ImageViewId image_view_id : backing.image_view_ids) {
                slot_image_views.erase(image_view_id);
            }
        }
        slot_images.erase(image_id);
    };
    // T249: current-draw image views may still be bound; keep them past M1.
    scheduler.DeferOperation([this, reclaim, epoch = T249::Epoch()]() mutable {
        if (T249::KeepYoung(epoch)) {
            ++T249::kept_young;
            scheduler.DeferOperation(std::move(reclaim));
            return;
        }
        reclaim();
    });''')
            return h
        s = switch_only(s, edit)
    elif rel == 'renderer_vulkan/vk_scheduler.cpp':
        def edit(h):
            h = once(h, '#include "video_core/renderer_vulkan/vk_scheduler.h"\n',
                     '#include "video_core/renderer_vulkan/vk_scheduler.h"\n#include "t249_oom_retry.h"\n')
            h = once(h, '''    std::unique_lock lk(pending_ops_mutex);
    master_semaphore.Refresh();''', '''    std::unique_lock lk(pending_ops_mutex);
    T249::OnPop();
    T249::CallbackScope callback_scope;
    master_semaphore.Refresh();''')
            h = once(h, '''        op.callback();''', '''        T249::CallbackScope callback_scope;
        op.callback();''')
            h = once(h, '''void Scheduler::SubmitExecution(SubmitInfo& info) {
    std::scoped_lock lk{submit_mutex};''', '''void Scheduler::SubmitExecution(SubmitInfo& info) {
    std::scoped_lock lk{submit_mutex};
    T249::SubmitScope submit_scope;''')
            return h
        s = switch_only(s, edit)
    elif rel == 'renderer_vulkan/vk_instance.cpp':
        def edit(h):
            h = once(h, '#include "t196_buffer_diag.h"\n', '#include "t196_buffer_diag.h"\n#include "t198_prealloc_drain.h"\n')
            h = once(h, '        .vkAllocateMemory = t196_wrap_allocate(VULKAN_HPP_DEFAULT_DISPATCHER.vkAllocateMemory),\n',
                     '        .vkAllocateMemory = t196_wrap_allocate(VULKAN_HPP_DEFAULT_DISPATCHER.vkAllocateMemory),\n'
                     '        .vkFreeMemory = T198::WrapFree(VULKAN_HPP_DEFAULT_DISPATCHER.vkFreeMemory),\n')
            h = once(h, '        .pVulkanFunctions = &functions,', '        .pDeviceMemoryCallbacks = &T198::memory_callbacks,\n        .pVulkanFunctions = &functions,')
            return h
        s = switch_only(s, edit)
    result[rel] = s

a.output.mkdir(parents=True, exist_ok=False)
receipts = {}
for rel, s in result.items():
    dst = a.output / 'src/video_core' / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text(s)
    receipts[rel] = {'output': str(dst), 'sha256': hashlib.sha256(s.encode()).hexdigest(), 'origin': origins[rel]}
(a.output / 'sources.json').write_text(json.dumps(receipts, indent=2) + '\n')
print(json.dumps(receipts, indent=2))
