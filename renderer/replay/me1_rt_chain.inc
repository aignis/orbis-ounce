// Multi-pass frame executor for the replay: one render target (VkImage) per (base, format, size) registered by
// RtRegistry (shadps4_rt.h), one dynamic-rendering pass per draw with the draw's CB_COLOR*/DB_* targets, T#
// resolution against that registry (a texture whose base equals a target written by an earlier draw samples that
// image instead of the captured guest memory) and per-draw viewport/scissor/blend/depth from the captured
// registers. Included by me1_replay.cpp (inside its anonymous namespace) right before render_vulkan_frame.
//
// Structure follows shadPS4's rasterizer (src/video_core/renderer_vulkan/vk_rasterizer.cpp, vk_graphics_pipeline.cpp,
// texture_cache/*; GPL-2.0-or-later, shadPS4 Emulator Project): the render-target cache keyed by guest address,
// image barriers between passes, state taken from the Liverpool registers.


struct ChainImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;      // identity view (attachment)
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool written = false;
};

struct SampledTex {
    VkDevice device;
    VkImageResource resource{};
    VkDeviceSize allocation_bytes = 0;

    explicit SampledTex(VkDevice device) : device(device) {}
    SampledTex(const SampledTex&) = delete;
    SampledTex& operator=(const SampledTex&) = delete;
    ~SampledTex() {
        if (resource.view) vkDestroyImageView(device, resource.view, nullptr);
        if (resource.image) vkDestroyImage(device, resource.image, nullptr);
        if (resource.memory) replay_free_memory(device, resource.memory);
    }
};

struct ChainTextureTransferFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct GuestTextureCache {
    using Key = std::array<uint64_t, 13>;
    struct Entry {
        std::unique_ptr<SampledTex> texture;
        std::vector<uint8_t> source;
        uint64_t last_job;
        uint64_t bytes() const { return texture->allocation_bytes + source.capacity(); }
    };

    static constexpr uint64_t budget = 16u << 20;  // host source snapshots plus Vulkan image allocations
    std::map<Key, Entry> entries;
    uint64_t resident = 0;

    void erase(std::map<Key, Entry>::iterator it) {
        resident -= it->second.bytes();
        entries.erase(it);
    }

    bool reserve(uint64_t bytes, uint64_t job) {
        if (bytes > budget) return false;
        while (resident > budget - bytes) {
            auto oldest = entries.end();
            for (auto it = entries.begin(); it != entries.end(); ++it)
                if (it->second.last_job != job &&
                    (oldest == entries.end() || it->second.last_job < oldest->second.last_job)) oldest = it;
            if (oldest == entries.end()) return false;
            erase(oldest);
        }
        return true;
    }

    void retire(uint64_t job, bool failed = false) {
        for (auto it = entries.begin(); it != entries.end();) {
            const uint64_t last = it->second.last_job;
            if ((failed && last == job) || job - last > 12) erase(it++);
            else ++it;
        }
    }
};

struct GuestTextureSource {
    const Capture& capture;
    uint64_t base, face_bytes, stride;
    uint32_t layers;

    bool matches(const std::vector<uint8_t>& snapshot) const {
        if (!capture.mem || snapshot.size() != face_bytes * layers) return false;
        for (uint32_t i = 0; i < layers; ++i) {
            const uint64_t address = base + stride * i;
            if (!capture.contains(address, face_bytes) ||
                std::memcmp(capture.mem + address, snapshot.data() + i * face_bytes, face_bytes)) return false;
        }
        return true;
    }
};

// Colour render targets that persist across live jobs (one job per flip), like the GPU's own memory: a target that
// a pass does not clear keeps the previous frame's contents. Keyed by guest base + size + format; images idle for
// more than kIdleJobs jobs are destroyed. Used only by the job path (the PC CLI renders every capture from scratch).
struct ChainImageCache {
    using Key = std::tuple<uint64_t, uint32_t, uint32_t, uint32_t>;   // base, width, height, VkFormat
    struct Entry { ChainImage im; uint64_t last_job = 0; };
    static constexpr uint64_t kIdleJobs = 12;
    std::map<Key, Entry> entries;
    GuestTextureCache guest_textures;
    std::set<uint64_t> flip_bases;   // every VideoOut buffer address seen so far (the game double-buffers them)
    uint64_t job = 0;
    VkDevice device = VK_NULL_HANDLE;
    ChainImageCache() = default;
    ChainImageCache(const ChainImageCache&) = delete;
    ChainImageCache& operator=(const ChainImageCache&) = delete;
    static void free_image(VkDevice d, ChainImage& x) {
        if (x.view) vkDestroyImageView(d, x.view, nullptr);
        if (x.image) vkDestroyImage(d, x.image, nullptr);
        if (x.memory) replay_free_memory(d, x.memory);
        x = ChainImage{};
    }
    void evict_idle() {
        for (auto it = entries.begin(); it != entries.end();) {
            if (job > it->second.last_job + kIdleJobs) { free_image(device, it->second.im); it = entries.erase(it); }
            else ++it;
        }
    }
    void destroy() {
        if (device) for (auto& [k, e] : entries) free_image(device, e.im);
        entries.clear();
    }
    ~ChainImageCache() { destroy(); }
};

// Images a compute dispatch touches (guest base address, storage = written), used to tell which draw textures are
// produced by compute work the chain does not execute yet.
struct DispatchImageInfo {
    uint32_t seq = 0;
    bool resources_complete = true;
    bool copy_shader = false;
    uint64_t copy_invocations = 0;
    uint32_t copy_words = 0, copy_bound = 0;
    struct Img { uint64_t base = 0; uint32_t width = 0, height = 0, format = 0; bool storage = false; uint64_t size = 0; };
    std::vector<Img> images;
    struct Buf { uint64_t base = 0, size = 0; bool written = false; };
    std::vector<Buf> buffers;
};

struct ChainStats {
    uint32_t draws = 0, drawn = 0, skipped = 0, rt_sampled = 0, guest_sampled = 0, dummy_sampled = 0, tex_reused = 0, cube_sampled = 0, cube_failed = 0;
    uint32_t dispatches_seen = 0;
    uint32_t texture_uploads = 0, texture_waits = 0, texture_cache_hits = 0;
    uint64_t texture_upload_bytes = 0, texture_transient = 0, texture_peak = 0, texture_cached = 0;
    std::vector<std::string> failures;
};

VkBlendFactor chain_blend_factor(uint32_t f) {
    switch (f) {   // AmdGpu::BlendControl::BlendFactor
    case 0: return VK_BLEND_FACTOR_ZERO;
    case 1: return VK_BLEND_FACTOR_ONE;
    case 2: return VK_BLEND_FACTOR_SRC_COLOR;
    case 3: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 4: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 5: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 6: return VK_BLEND_FACTOR_DST_ALPHA;
    case 7: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 8: return VK_BLEND_FACTOR_DST_COLOR;
    case 9: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case 13: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 14: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 15: return VK_BLEND_FACTOR_SRC1_COLOR;
    case 16: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case 17: return VK_BLEND_FACTOR_SRC1_ALPHA;
    case 18: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    case 19: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case 20: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    default: return VK_BLEND_FACTOR_ONE;
    }
}
VkBlendOp chain_blend_op(uint32_t f) {
    switch (f) {   // Add, Subtract, Min, Max, ReverseSubtract
    case 1: return VK_BLEND_OP_SUBTRACT;
    case 2: return VK_BLEND_OP_MIN;
    case 3: return VK_BLEND_OP_MAX;
    case 4: return VK_BLEND_OP_REVERSE_SUBTRACT;
    default: return VK_BLEND_OP_ADD;
    }
}
VkPrimitiveTopology chain_topology(uint32_t prim) {
    switch (prim) {   // VGT_PRIMITIVE_TYPE (DI_PT_*)
    case 1: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case 2: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case 3: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case 5: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case 6: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;   // 4 triangle list; rect/quad lists are not expanded yet
    }
}

// Returns the frame hash (sha256 of the last-written colour target as RGB8) and dumps every colour target as a PPM
// named <dump_prefix>rtN_<base>.ppm when dump_prefix is not empty.
std::string render_rt_chain(VkContext& ctx, const std::vector<DrawPipeline>& draws,
                            const Pm4Snapshots<DispatchSnapshot>& dispatches, const Capture& capture, RegisterFile& regs,
                            const std::string& dump_prefix, ChainStats* stats_out, uint64_t present_base,
                            const std::vector<DispatchImageInfo>* cs_info = nullptr, ChainImageCache* cache = nullptr) {
    ChainStats stats;
    std::set<uint32_t> persisted;      // image ids owned by `cache` (not destroyed by this job's cleanup)
    std::set<uint32_t> touched_in_job;  // colour targets already bound by a pass in this job
    std::map<uint64_t, uint32_t> cs_written;   // guest base -> seq of the first dispatch writing it as a storage image
    if (cs_info) for (const DispatchImageInfo& di : *cs_info) for (const auto& im : di.images)
        if (im.storage) cs_written.emplace(im.base, di.seq);
    std::set<uint64_t> sampled_bases;   // every T# base a drawn PS reads
    struct WrittenBuf { uint64_t base, size; uint32_t seq; };
    std::vector<WrittenBuf> cs_buf_written;   // guest buffers a dispatch writes (skinning, particles...)
    if (cs_info) for (const DispatchImageInfo& di : *cs_info) for (const auto& b : di.buffers)
        if (b.written && b.size) cs_buf_written.push_back({b.base, b.size, di.seq});
    uint32_t draws_after_cs_buffer = 0;
    uint32_t cause_compute = 0, cause_outside = 0, cause_format = 0, cause_other = 0;
    stats.draws = static_cast<uint32_t>(draws.size());
    stats.dispatches_seen = static_cast<uint32_t>(dispatches.size());
    if (!ctx.ready) create_vk_context(ctx);
    if (!ctx.dynamic_rendering) throw std::runtime_error("dynamic rendering (Vulkan 1.3) not available");
    VkDevice device = ctx.device;
    if (cache) {
        if (cache->device != device) { cache->entries.clear(); cache->device = device; }
        ++cache->job;
    }
    const char* cache_setting = std::getenv("ME1_CHAIN_GUEST_CACHE");
    GuestTextureCache* guest_textures = cache && capture.mem && (!cache_setting || cache_setting[0] != '0')
        ? &cache->guest_textures : nullptr;
    std::vector<std::unique_ptr<SampledTex>> transient_textures;
    VkBufferResource staging{};
    constexpr VkDeviceSize staging_budget = 4u << 20;
    // 768 is divisible by 4 and by the texel/block sizes, including 3-, 6- and 12-byte formats.
    constexpr VkDeviceSize staging_alignment = 768;
    VkDeviceSize staging_capacity = 0, staging_bytes = 0, staging_cursor = 0;
    void* staging_map = nullptr;
    VkCommandBuffer texture_cmd = VK_NULL_HANDLE;
    const auto release_staging = [&] {
        if (staging_map) vkUnmapMemory(device, staging.memory);
        if (staging.buffer) vkDestroyBuffer(device, staging.buffer, nullptr);
        if (staging.memory) replay_free_memory(device, staging.memory);
        staging = {};
        staging_map = nullptr;
        staging_bytes = 0;
        staging_capacity = 0;
    };
    const auto note_texture_peak = [&](uint64_t scratch = 0) {
        stats.texture_cached = guest_textures ? guest_textures->resident : 0;
        stats.texture_peak = std::max(stats.texture_peak, stats.texture_cached + stats.texture_transient + staging_bytes + scratch);
    };
    note_texture_peak();
    upload_pool_reset(device);   // previous job is finished and its buffers destroyed
    VkPhysicalDevice physical = ctx.physical;
    std::vector<std::function<void()>> cleanup;
    const auto finish = [&] {
        vkDeviceWaitIdle(device);
        if (texture_cmd) vkFreeCommandBuffers(device, ctx.command_pool, 1, &texture_cmd);
        texture_cmd = VK_NULL_HANDLE;
        release_staging();
        for (auto it = cleanup.rbegin(); it != cleanup.rend(); ++it) (*it)();
        cleanup.clear();
    };
    try {
        // ---- registry and images ---------------------------------------------------------------------------
        RtRegistry registry;
        std::vector<RtDraw> rt(draws.size());
        struct DrawTargets { int color[8]; int depth = -1; uint32_t max_slot = 0; };
        std::vector<DrawTargets> targets(draws.size());
        for (size_t i = 0; i < draws.size(); ++i) {
            for (int& c : targets[i].color) c = -1;
            if (!draws[i].snap) continue;
            draws[i].snap->regs.expand(regs);
            shadps4_rt_decode(regs.data(), &rt[i]);
            for (const RtColor& c : rt[i].color) {
                if (!c.valid || !draws[i].ps) continue;   // a PS-less draw (depth prepass / shadow) writes depth only
                targets[i].color[c.slot] = static_cast<int>(registry.touch_color(c, static_cast<uint32_t>(i)));
                targets[i].max_slot = std::max(targets[i].max_slot, c.slot + 1);
            }
            if (rt[i].depth.valid) targets[i].depth = static_cast<int>(registry.touch_depth(rt[i], static_cast<uint32_t>(i)));
        }
        std::vector<ChainImage> images(registry.entries().size());
        for (const RtEntry& e : registry.entries()) {
            ChainImage& im = images[e.id];
            im.width = std::max(1u, e.width);
            im.height = std::max(1u, e.height);
            if (e.kind == 0) {
                im.format = shadps4_surface_format(static_cast<uint8_t>(e.data_format), static_cast<uint8_t>(e.number_format));
                if (im.format == VK_FORMAT_UNDEFINED) {
                    stats.failures.push_back("color target " + registry.describe(e.id) + ": no VkFormat, using RGBA8");
                    im.format = VK_FORMAT_R8G8B8A8_UNORM;
                }
                im.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
            } else {
                im.format = e.data_format == 1 ? VK_FORMAT_D16_UNORM : VK_FORMAT_D32_SFLOAT;
                im.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            }
            ChainImageCache::Key cache_key{e.base, im.width, im.height, static_cast<uint32_t>(im.format)};
            if (cache && e.kind == 0) {
                const auto hit = cache->entries.find(cache_key);
                if (hit != cache->entries.end()) {
                    im = hit->second.im;               // keeps the layout and the "written" state of the previous job
                    hit->second.last_job = cache->job;
                    persisted.insert(e.id);
                    continue;
                }
            }
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            info.imageType = VK_IMAGE_TYPE_2D; info.format = im.format;
            info.extent = {im.width, im.height, 1}; info.mipLevels = 1; info.arrayLayers = 1;
            info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL;
            info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                         (e.kind == 0 ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
            info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            vk_check(vkCreateImage(device, &info, nullptr, &im.image), "vkCreateImage(rt)");
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(device, im.image, &req);
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize = req.size;
            alloc.memoryTypeIndex = find_memory_type(physical, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            vk_check(replay_allocate_memory(device, &alloc, &im.memory,
                                            cache && e.kind == 0 ? LIFT_VK_CHAIN_CACHE : LIFT_VK_CHAIN_RT), "vkAllocateMemory(rt)");
            vk_check(vkBindImageMemory(device, im.image, im.memory, 0), "vkBindImageMemory(rt)");
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = im.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = im.format;
            vi.subresourceRange = {im.aspect, 0, 1, 0, 1};
            vk_check(vkCreateImageView(device, &vi, nullptr, &im.view), "vkCreateImageView(rt)");
            cleanup.push_back([&, id = e.id] {
                if (persisted.count(id)) return;   // owned by the cache
                ChainImage& x = images[id];
                if (x.view) vkDestroyImageView(device, x.view, nullptr);
                if (x.image) vkDestroyImage(device, x.image, nullptr);
                if (x.memory) replay_free_memory(device, x.memory);
            });
            if (cache && e.kind == 0) {
                cache->entries[cache_key] = {im, cache->job};
                persisted.insert(e.id);
            }
        }

        // ---- small helpers -----------------------------------------------------------------------------------
        const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const auto track_buffer = [&](VkBufferResource b) {
            cleanup.push_back([&, b] {
                if (b.buffer) vkDestroyBuffer(device, b.buffer, nullptr);
                if (b.memory) replay_free_memory(device, b.memory);
            });
            return b;
        };
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = ctx.command_pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vk_check(vkAllocateCommandBuffers(device, &cai, &cmd), "vkAllocateCommandBuffers(chain)");
        cleanup.push_back([&, cmd] { vkFreeCommandBuffers(device, ctx.command_pool, 1, &cmd); });
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vk_check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer(chain)");

        const auto transition = [&](VkCommandBuffer c, VkImage img, VkImageAspectFlags aspect, VkImageLayout from,
                                    VkImageLayout to, uint32_t layer_count = 1) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.oldLayout = from; b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = img; b.subresourceRange = {aspect, 0, 1, 0, layer_count};
            vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                                 0, nullptr, 1, &b);
        };
        const auto to_layout = [&](ChainImage& im, VkImageLayout layout, bool keep) {
            if (im.layout == layout) return;
            transition(cmd, im.image, im.aspect, keep ? im.layout : VK_IMAGE_LAYOUT_UNDEFINED, layout);
            im.layout = layout;
        };

        // Dummy resources for bindings with nothing to bind.
        const std::vector<uint8_t> zeros(4096, 0);
        VkBufferResource dummy_buffer = track_buffer(make_uploaded_buffer(device, physical, zeros.data(), zeros.size(),
                                                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
        // 1x1 white RGBA8 dummy texture.
        std::map<GuestTextureCache::Key, VkImageView> tex_cache;
        const auto make_texture = [&](uint32_t w, uint32_t h, VkFormat format, VkComponentMapping comps,
                                      uint32_t layers, uint64_t source_bytes, bool& retain) {
            auto image = std::make_unique<SampledTex>(device);
            VkImageResource& t = image->resource;
            const bool cube = layers == 6;
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            info.imageType = VK_IMAGE_TYPE_2D; info.format = format; info.extent = {w, h, 1};
            info.mipLevels = 1; info.arrayLayers = layers; if (cube) info.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT; info.samples = VK_SAMPLE_COUNT_1_BIT;
            info.tiling = VK_IMAGE_TILING_OPTIMAL;
            info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            vk_check(vkCreateImage(device, &info, nullptr, &t.image), "vkCreateImage(tex)");
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(device, t.image, &req);
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize = req.size;
            image->allocation_bytes = req.size;
            retain = retain && guest_textures->reserve(req.size + source_bytes, cache->job);
            alloc.memoryTypeIndex = find_memory_type(physical, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            vk_check(replay_allocate_memory(device, &alloc, &t.memory,
                                            retain ? LIFT_VK_GUEST_CACHE : LIFT_VK_TEXTURE), "vkAllocateMemory(tex)");
            vk_check(vkBindImageMemory(device, t.image, t.memory, 0), "vkBindImageMemory(tex)");
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = t.image; vi.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D; vi.format = format; vi.components = comps;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
            vk_check(vkCreateImageView(device, &vi, nullptr, &t.view), "vkCreateImageView(tex)");
            return image;
        };
        const auto flush_texture_batch = [&] {
            if (!texture_cmd) return;
            vk_check(vkEndCommandBuffer(texture_cmd), "vkEndCommandBuffer(texture batch)");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &texture_cmd;
            vk_check(vkQueueSubmit(ctx.queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit(texture batch)");
            ++stats.texture_waits;
            vk_check(vkQueueWaitIdle(ctx.queue), "vkQueueWaitIdle(texture batch)");
            vkFreeCommandBuffers(device, ctx.command_pool, 1, &texture_cmd);
            texture_cmd = VK_NULL_HANDLE;
            staging_cursor = 0;
        };
        const auto queue_texture = [&](VkImage image, uint32_t w, uint32_t h, uint32_t row_len, uint32_t layers,
                                       const std::vector<uint8_t>& bytes) {
            const VkDeviceSize batch_limit = std::max(staging_budget, VkDeviceSize(bytes.size()));
            VkDeviceSize offset = (staging_cursor + staging_alignment - 1) / staging_alignment * staging_alignment;
            try {
                if (offset + bytes.size() > batch_limit || staging_capacity < bytes.size()) {
                    flush_texture_batch();
                    offset = 0;
                }
                if (staging_capacity < bytes.size()) {
                    release_staging();
                    staging_capacity = batch_limit;
                    staging = make_buffer(device, physical, staging_capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, LIFT_VK_STAGING);
                    VkMemoryRequirements req{};
                    vkGetBufferMemoryRequirements(device, staging.buffer, &req);
                    staging_bytes = req.size;
                    vk_check(vkMapMemory(device, staging.memory, 0, staging_capacity, 0, &staging_map), "vkMapMemory(texture batch)");
                }
                if (!texture_cmd) {
                    vk_check(vkAllocateCommandBuffers(device, &cai, &texture_cmd), "vkAllocateCommandBuffers(texture batch)");
                    VkCommandBufferBeginInfo ubegin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                    ubegin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    vk_check(vkBeginCommandBuffer(texture_cmd, &ubegin), "vkBeginCommandBuffer(texture batch)");
                }
            } catch (const std::exception& e) {
                // Once a batch fails, none of its pending images may be reused by later draws or jobs.
                throw ChainTextureTransferFailure(e.what());
            }
            note_texture_peak();
            std::memcpy(static_cast<uint8_t*>(staging_map) + offset, bytes.data(), bytes.size());
            staging_cursor = offset + bytes.size();
            transition(texture_cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers);
            std::array<VkBufferImageCopy, 6> copies{};
            for (uint32_t f = 0; f < layers; ++f) {
                VkBufferImageCopy& copy = copies[f];
                copy.bufferOffset = offset + static_cast<VkDeviceSize>(bytes.size() / layers) * f;
                copy.bufferRowLength = row_len == w ? 0 : row_len;
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, f, 1};
                copy.imageExtent = {w, h, 1};
            }
            vkCmdCopyBufferToImage(texture_cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers, copies.data());
            transition(texture_cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, layers);
            ++stats.texture_uploads;
            stats.texture_upload_bytes += bytes.size();
        };
        const auto keep_transient = [&](std::unique_ptr<SampledTex> image) {
            const VkImageView view = image->resource.view;
            stats.texture_transient += image->allocation_bytes;
            transient_textures.push_back(std::move(image));
            return view;
        };
        bool keep_dummy = false;
        auto dummy = make_texture(1, 1, VK_FORMAT_R8G8B8A8_UNORM, {}, 1, 0, keep_dummy);
        const VkImage dummy_image = dummy->resource.image;
        const VkImageView dummy_tex = keep_transient(std::move(dummy));
        queue_texture(dummy_image, 1, 1, 1, 1, std::vector<uint8_t>(4, 255));
        const auto sample_guest = [&](const gcn_image_desc& im, const GuestTextureSource& src, VkFormat format, bool* first = nullptr) {
            VkComponentMapping comps{};
            try { comps = gcn_component_mapping(im); } catch (...) {}
            const GuestTextureCache::Key key{im.base_address, im.width, im.height, im.pitch, im.type,
                static_cast<uint64_t>(format), uint64_t(im.data_format) << 8 | im.num_format,
                im.tiling_index, im.num_samples, im.pow2pad, src.face_bytes, src.stride,
                uint64_t(comps.r) | uint64_t(comps.g) << 8 | uint64_t(comps.b) << 16 | uint64_t(comps.a) << 24};
            const auto local = tex_cache.find(key);
            if (local != tex_cache.end()) {
                ++stats.tex_reused;
                return local->second;
            }
            if (first) *first = true;
            const bool trace = replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE");
            if (guest_textures) {
                const auto old = guest_textures->entries.find(key);
                if (old != guest_textures->entries.end()) {
                    if (src.matches(old->second.source)) {
                        old->second.last_job = cache->job;
                        const VkImageView view = old->second.texture->resource.view;
                        tex_cache.emplace(key, view);
                        ++stats.tex_reused;
                        ++stats.texture_cache_hits;
                        if (trace) REPLAY_LOG << "CHAIN_GUEST_TEXTURE reuse base=0x" << std::hex << src.base << std::dec << "\n";
                        return view;
                    }
                    guest_textures->erase(old);
                }
            }
            bool retain = guest_textures && src.face_bytes * src.layers <= GuestTextureCache::budget;
            std::vector<uint8_t> snapshot, bytes, face;
            if (retain && src.layers > 1) snapshot.reserve(src.face_bytes * src.layers);
            for (uint32_t i = 0; i < src.layers; ++i) {
                if (!try_read_guest(src.capture, src.base + src.stride * i, src.face_bytes, face))
                    return VkImageView(VK_NULL_HANDLE);
                if (retain) {
                    if (src.layers == 1) snapshot = face;
                    else snapshot.insert(snapshot.end(), face.begin(), face.end());
                }
                detile_image(&ctx, im, face);
                if (src.layers == 1) bytes = std::move(face);
                else {
                    if (i && face.size() * i != bytes.size()) throw std::runtime_error("face size mismatch");
                    bytes.insert(bytes.end(), face.begin(), face.end());
                }
            }
            auto image = make_texture(im.width, im.height, format, comps, src.layers, snapshot.capacity(), retain);
            const VkImage handle = image->resource.image;
            const VkImageView view = image->resource.view;
            if (retain) {
                auto it = guest_textures->entries.emplace(key, GuestTextureCache::Entry{
                    std::move(image), std::move(snapshot), cache->job}).first;
                guest_textures->resident += it->second.bytes();
            } else keep_transient(std::move(image));
            queue_texture(handle, im.width, im.height, im.pitch, src.layers, bytes);
            tex_cache.emplace(key, view);
            if (trace) REPLAY_LOG << "CHAIN_GUEST_TEXTURE upload base=0x" << std::hex << src.base << std::dec
                                  << " bytes=" << bytes.size() << " retained=" << retain << "\n";
            return view;
        };
        VkSampler default_sampler = VK_NULL_HANDLE;
        {
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter = si.minFilter = VK_FILTER_NEAREST;
            si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            vk_check(vkCreateSampler(device, &si, nullptr, &default_sampler), "vkCreateSampler");
            cleanup.push_back([&] { vkDestroySampler(device, default_sampler, nullptr); });
        }
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(physical, &props);
        const uint32_t push_size = std::min<uint32_t>(static_cast<uint32_t>(sizeof(gcn_push_data)), props.limits.maxPushConstantsSize);

        struct CopyVerify { uint32_t seq; size_t bytes; VkBufferResource src, dst; };
        std::vector<CopyVerify> copy_verify;
        uint64_t copy_memory_allocated = 0;
        std::map<uint64_t, ChainImage> copied_surfaces;
        std::map<uint64_t, std::pair<uint32_t,uint32_t>> direct_crop_shapes;
        using CopyViewKey = std::tuple<uint64_t,uint32_t,uint32_t>;
        std::map<CopyViewKey, ChainImage> copied_views;
        std::map<uint64_t, uint64_t> copy_versions;
        std::map<CopyViewKey, uint64_t> view_versions;
        size_t dispatch_cursor = 0;
        uint32_t copied_dispatches = 0;
        const auto apply_dispatches_before = [&](uint32_t seq, size_t draw_index) {
            if (!cs_info) return;
            while (dispatch_cursor < cs_info->size() && (*cs_info)[dispatch_cursor].seq < seq) {
                const DispatchImageInfo& d = (*cs_info)[dispatch_cursor++];
                for (const auto& b : d.buffers) if (b.written) for (auto& kv : copied_surfaces) {
                    const uint64_t n = uint64_t(kv.second.width) * kv.second.height * 4;
                    if (b.base < kv.first + n && kv.first < b.base + b.size) kv.second.written = false;
                }
                for (const auto& im : d.images) if (im.storage) for (auto& kv : copied_surfaces)
                    if (im.base == kv.first) kv.second.written = false;
                if (!d.copy_shader || d.buffers.size() != 3 || d.buffers[0].written || d.buffers[1].written || !d.buffers[2].written) continue;
                const auto& source = d.buffers[1]; const auto& dest = d.buffers[2];
                if ((source.base <= dest.base ? dest.base - source.base < source.size : source.base - dest.base < dest.size) || source.size != dest.size || source.size == 0 || source.size % 4 || d.copy_words != source.size/4 || d.copy_bound < d.copy_words || d.copy_invocations < d.copy_words) continue;
                const int src_id = registry.find_color(source.base, static_cast<uint32_t>(draw_index));
                if (src_id < 0) continue;
                ChainImage& src = images[src_id];
                if (!src.written || src.format != VK_FORMAT_B10G11R11_UFLOAT_PACK32 || uint64_t(src.width)*src.height*4 != source.size) continue;
                uint32_t crop_w=0, crop_h=0; bool crop_safe = !std::getenv("ME1_DISABLE_COPY_CROP") && cs_info->size() == dispatches.size();
                const auto overlaps_dest = [&](uint64_t a, uint64_t n) { return a && n && (a <= dest.base ? dest.base-a < n : a-dest.base < dest.size); };
                for (const auto& later : *cs_info) if (later.seq > d.seq) {
                    if (!later.resources_complete) crop_safe = false;
                    for (const auto& b : later.buffers) if (!b.written && overlaps_dest(b.base,b.size)) crop_safe = false;
                    for (const auto& im : later.images) if (im.size ? overlaps_dest(im.base,im.size) : im.base < dest.base + dest.size) crop_safe = false;
                }
                for (size_t j = draw_index; j < draws.size(); ++j) {
                    for (const auto* sh : {draws[j].vs, draws[j].ps}) if (sh) {
                        if (!sh->flatbuf_ok) crop_safe=false;
                        for (const auto& b : sh->buffers) if (b.valid && overlaps_dest(b.base_address,b.size_bytes)) crop_safe=false;
                        for (const auto& v : sh->vertex_inputs) if (!v.fetched || overlaps_dest(v.buffer.base_address,v.buffer.size_bytes)) crop_safe=false;
                        for (size_t k=0;k<sh->images.size();++k) {
                            const auto& im=sh->images[k];
                            if (k >= sh->image_fetched.size() || !sh->image_fetched[k]) { crop_safe=false; continue; }
                            const uint64_t image_size=gcn_linear_image_size(im);
                            if (!image_size) { if (im.base_address < dest.base + dest.size) crop_safe=false; continue; }
                            if (!overlaps_dest(im.base_address,image_size)) continue;
                            if (!im.valid || im.base_address != dest.base || im.type != 9 || !im.width || !im.height || im.width > src.width || im.height > src.height || gcn_image_vk_format(im) != src.format) { crop_safe=false; continue; }
                            if (!crop_w) { crop_w=im.width; crop_h=im.height; }
                            else if (crop_w!=im.width || crop_h!=im.height) crop_safe=false;
                        }
                    }
                    for (const RtColor& color : rt[j].color) if (color.valid) {
                        const uint32_t bpp = gcn_image_bytes_per_texel(static_cast<uint8_t>(color.data_format));
                        const uint64_t n = uint64_t(color.pitch) * color.height * color.samples * bpp;
                        if (n ? overlaps_dest(color.base,n) : color.base < dest.base + dest.size) crop_safe=false;
                    }
                    const RtDepth& depth = rt[j].depth;
                    if (depth.valid) {
                        const uint32_t bpp = depth.z_format == 1 ? 2 : depth.z_format == 3 ? 4 : 0;
                        const uint64_t n = uint64_t(depth.pitch) * depth.height * depth.samples * bpp;
                        if (n ? overlaps_dest(depth.z_base,n) : depth.z_base < dest.base + dest.size) crop_safe=false;
                    }
                    if (depth.stencil_valid && overlaps_dest(depth.stencil_base,uint64_t(depth.pitch)*depth.height*depth.samples)) crop_safe=false;
                }
                crop_safe = crop_safe && crop_w && crop_h && (crop_w != src.width || crop_h != src.height);
                auto found = copied_surfaces.find(dest.base);
                if (found != copied_surfaces.end()) {
                    const auto c = direct_crop_shapes.find(dest.base);
                    if (c != direct_crop_shapes.end() && (!crop_safe || c->second != std::make_pair(crop_w,crop_h))) {
                        copied_surfaces.erase(found); direct_crop_shapes.erase(c);
                        found = copied_surfaces.end(); crop_safe=false;
                    } else if (c == direct_crop_shapes.end()) crop_safe=false;
                }
                if (found == copied_surfaces.end()) {
                    ChainImage ci{}; ci.width = crop_safe ? crop_w : src.width; ci.height = crop_safe ? crop_h : src.height; ci.format = src.format; ci.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
                    VkImageResource made = make_image(device, physical, ci.width, ci.height, ci.format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, {}, LIFT_VK_SCENE_COPY);
                    if (replay_diagnostics()) { VkMemoryRequirements req{}; vkGetImageMemoryRequirements(device,made.image,&req); copy_memory_allocated += req.size; }
                    ci.image = made.image; ci.memory = made.memory; ci.view = made.view;
                    found = copied_surfaces.emplace(dest.base, ci).first;
                    if (crop_safe) direct_crop_shapes[dest.base] = {crop_w,crop_h};
                    REPLAY_LOG << "CHAIN_COPY_MODE direct=" << crop_safe << " dst=0x" << std::hex << dest.base << std::dec << " size=" << ci.width << "x" << ci.height << "\n";
                    cleanup.push_back([&, made] { vkDestroyImageView(device,made.view,nullptr); vkDestroyImage(device,made.image,nullptr); replay_free_memory(device, made.memory); });
                }
                ChainImage& dst = found->second;
                if (dst.format != src.format || dst.width > src.width || dst.height > src.height || (!crop_safe && (dst.width != src.width || dst.height != src.height))) continue;
                to_layout(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
                to_layout(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, dst.written);
                VkImageCopy region{}; region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; region.dstSubresource = region.srcSubresource; region.extent = {dst.width,dst.height,1};
                vkCmdCopyImage(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
                dst.written = true;
                ++copy_versions[dest.base];
#if !defined(__SWITCH__)
                if (std::getenv("ME1_VERIFY_CHAIN_COPY")) {
                    const size_t bytes = size_t(dst.width)*dst.height*4;
                    auto a = track_buffer(make_buffer(device,physical,bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,host, LIFT_VK_READBACK));
                    auto b = track_buffer(make_buffer(device,physical,bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,host, LIFT_VK_READBACK));
                    to_layout(dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
                    VkBufferImageCopy c{}; c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; c.imageExtent = {dst.width,dst.height,1};
                    vkCmdCopyImageToBuffer(cmd,src.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,a.buffer,1,&c);
                    vkCmdCopyImageToBuffer(cmd,dst.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,b.buffer,1,&c);
                    copy_verify.push_back({d.seq,bytes,a,b});
                }
#endif
                ++copied_dispatches;
                REPLAY_LOG << "CHAIN_COPY seq=" << d.seq << " src=0x" << std::hex << source.base << " dst=0x" << dest.base << std::dec << " size=" << src.width << "x" << src.height << " before_draw=" << draw_index << "\n";
            }
        };
        // ---- per draw: resources, pipeline, recorded commands ------------------------------------------------------
        for (size_t i = 0; i < draws.size(); ++i) {
            const DrawPipeline& d = draws[i];
            if (d.snap) apply_dispatches_before(d.snap->seq, i);
            const RtDraw& r = rt[i];
            if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE")) { std::fprintf(stderr, "chain draw %zu\n", i); std::fflush(stderr); }
            const DrawTargets& t = targets[i];
            if (!d.snap || !d.vs) { ++stats.skipped; continue; }
            static const TranslatedShader empty_ps{};
            const TranslatedShader& ps_sh = d.ps ? *d.ps : empty_ps;
            if (t.max_slot == 0 && t.depth < 0) { ++stats.skipped; stats.failures.push_back("draw " + std::to_string(i) + ": no render target"); continue; }
            if (!cs_buf_written.empty() && d.snap) {
                const auto overlaps = [&](uint64_t base, uint64_t size, uint32_t* seq_out) {
                    for (const WrittenBuf& w : cs_buf_written)
                        if ((std::getenv("ME1_CS_ANYORDER") || w.seq < d.snap->seq) && base < w.base + w.size && w.base < base + std::max<uint64_t>(size, 1)) { *seq_out = w.seq; return true; }
                    return false;
                };
                uint32_t wseq = 0;
                bool dep = false;
                uint64_t dep_base = 0;
                for (const auto& in : d.vs->vertex_inputs)
                    if (!dep && in.fetched && overlaps(in.buffer.base_address, in.buffer.size_bytes, &wseq)) { dep = true; dep_base = in.buffer.base_address; }
                for (const TranslatedShader* sh : {d.vs, d.ps})
                    if (sh) for (const auto& b : sh->buffers)
                        if (!dep && b.valid && overlaps(b.base_address, b.size_bytes, &wseq)) { dep = true; dep_base = b.base_address; }
                if (dep) {
                    ++draws_after_cs_buffer;
                    if (draws_after_cs_buffer <= 12)
                        REPLAY_LOG << "CHAIN_CS_DEP draw " << i << " reads guest buffer 0x" << std::hex << dep_base << std::dec
                                  << " written by dispatch seq " << wseq << " (not executed; the draw sees stale data)\n";
                }
            }
            try {
                // shaders and layout (same preparation as render_vulkan_frame)
                check_push_slots(*d.vs, push_size, "VS");
                if (d.ps) check_push_slots(*d.ps, push_size, "PS");
                std::vector<uint32_t> vs_spv = fit_push_block(d.vs->spirv, push_size);
                std::vector<uint32_t> ps_spv = d.ps ? fit_push_block(d.ps->spirv, push_size) : std::vector<uint32_t>{};
                const auto relocated = conflicting_vertex_bindings(shader_binding_types(vs_spv), d.ps ? shader_binding_types(ps_spv) : std::map<uint32_t, VkDescriptorType>{});
                for (size_t pos = 5; pos < vs_spv.size();) {
                    const uint32_t instruction = vs_spv[pos], count = instruction >> 16;
                    if (!count || pos + count > vs_spv.size()) break;
                    if ((instruction & 0xffff) == 71 && count >= 4 && vs_spv[pos + 2] == 33) {
                        const auto f = relocated.find(vs_spv[pos + 3]);
                        if (f != relocated.end()) vs_spv[pos + 3] = f->second;
                    }
                    pos += count;
                }
                std::map<uint32_t, VkShaderStageFlags> stage_of;
                std::map<uint32_t, VkDescriptorType> type_of;
                for (const auto& [b, ty] : shader_binding_types(vs_spv)) { type_of[b] = ty; stage_of[b] |= VK_SHADER_STAGE_VERTEX_BIT; }
                if (d.ps) for (const auto& [b, ty] : shader_binding_types(ps_spv)) { type_of[b] = ty; stage_of[b] |= VK_SHADER_STAGE_FRAGMENT_BIT; }
                std::vector<VkDescriptorSetLayoutBinding> bindings;
                for (const auto& [b, ty] : type_of) bindings.push_back({b, ty, 1, stage_of[b], nullptr});
                VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
                dli.bindingCount = static_cast<uint32_t>(bindings.size()); dli.pBindings = bindings.data();
                VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
                vk_check(vkCreateDescriptorSetLayout(device, &dli, nullptr, &dsl), "vkCreateDescriptorSetLayout(chain)");
                cleanup.push_back([&, dsl] { vkDestroyDescriptorSetLayout(device, dsl, nullptr); });
                VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_size};
                VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                pli.setLayoutCount = 1; pli.pSetLayouts = &dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pr;
                VkPipelineLayout pl = VK_NULL_HANDLE;
                vk_check(vkCreatePipelineLayout(device, &pli, nullptr, &pl), "vkCreatePipelineLayout(chain)");
                cleanup.push_back([&, pl] { vkDestroyPipelineLayout(device, pl, nullptr); });

                if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE")) { std::fputs("T0 ", stderr); std::fflush(stderr); }
                // buffers: flatbuf / guest V# of both stages
                std::map<uint32_t, VkDescriptorBufferInfo> buffer_infos;
                std::vector<uint8_t> push(std::max<uint32_t>(push_size, 64u), 0);
                {
                    // Both stages number their buffers from slot 0 but share one push block: make_draw_push takes
                    // the larger size per slot (and pads the smaller buffer), see me1_replay.cpp.
                    std::vector<StageBuffer> stage_buffers;
                    read_stage_buffers(*d.vs, true, *d.capture, stage_buffers);
                    if (d.ps) read_stage_buffers(*d.ps, false, *d.capture, stage_buffers);
                    const DrawPushPatch patch = make_draw_push(r, stage_buffers, push_size, i);
                    apply_draw_push(push, patch);
                    for (const StageBuffer& sb : stage_buffers) {
                        VkBufferResource br = track_buffer(make_uploaded_buffer(device, physical, sb.bytes.data(), sb.bytes.size(),
                                                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
                        uint32_t target = sb.spirv_binding;
                        if (sb.vertex) { const auto m = relocated.find(target); if (m != relocated.end()) target = m->second; }
                        buffer_infos[target] = {br.buffer, 0, sb.bytes.size()};
                    }
                }

                if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE")) { std::fputs("T1 ", stderr); std::fflush(stderr); }
                // images and samplers of the PS
                std::map<uint32_t, VkDescriptorImageInfo> image_infos, sampler_infos;
                std::set<int> sampled_rts;
                const TranslatedShader& ps = ps_sh;
                for (size_t k = 0; k < ps.images.size() && k < ps.image_bindings.size(); ++k) {
                    const gcn_image_desc& im = ps.images[k];
                    if (im.valid && im.base_address) sampled_bases.insert(im.base_address);
                    const uint32_t binding = ps.image_bindings[k].spirv_binding;
                    VkDescriptorImageInfo ii{VK_NULL_HANDLE, dummy_tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                    auto copied = copied_surfaces.find(im.base_address);
                    if (copied != copied_surfaces.end() && copied->second.written && im.valid && im.type == 9 && im.width <= copied->second.width && im.height <= copied->second.height && gcn_image_vk_format(im) == copied->second.format) {
                        ChainImage* selected = &copied->second;
                        if (im.width != selected->width || im.height != selected->height) {
                            const CopyViewKey view_key{im.base_address, im.width, im.height};
                            auto view = copied_views.find(view_key);
                            if (view == copied_views.end()) {
                                ChainImage ci{}; ci.width=im.width; ci.height=im.height; ci.format=selected->format; ci.aspect=VK_IMAGE_ASPECT_COLOR_BIT;
                                VkImageResource made = make_image(device,physical,ci.width,ci.height,ci.format,VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, {}, LIFT_VK_SCENE_COPY);
                                if (replay_diagnostics()) { VkMemoryRequirements req{}; vkGetImageMemoryRequirements(device,made.image,&req); copy_memory_allocated += req.size; }
                                ci.image=made.image; ci.memory=made.memory; ci.view=made.view;
                                view=copied_views.emplace(view_key,ci).first;
                                cleanup.push_back([&, made] { vkDestroyImageView(device,made.view,nullptr); vkDestroyImage(device,made.image,nullptr); replay_free_memory(device, made.memory); });
                            }
                            ChainImage& cropped = view->second;
                            if (view_versions[view_key] != copy_versions[im.base_address]) {
                                to_layout(*selected,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,true);
                                to_layout(cropped,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,cropped.written);
                                VkImageCopy region{}; region.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; region.dstSubresource=region.srcSubresource;
                                region.extent={im.width,im.height,1};
                                vkCmdCopyImage(cmd,selected->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,cropped.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
                                cropped.written=true; view_versions[view_key]=copy_versions[im.base_address];
                            }
                            selected=&cropped;
                        }
                        ChainImage& src = *selected;
                        to_layout(src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
                        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image=src.image; vi.viewType=VK_IMAGE_VIEW_TYPE_2D; vi.format=src.format;
                        vi.components=gcn_component_mapping(im); vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                        VkImageView v=VK_NULL_HANDLE; vk_check(vkCreateImageView(device,&vi,nullptr,&v), "copy sample view");
                        cleanup.push_back([&,v] { vkDestroyImageView(device,v,nullptr); }); ii.imageView=v; ++stats.rt_sampled;
                        REPLAY_LOG << "CHAIN_COPY_READ draw=" << i << " base=0x" << std::hex << im.base_address << std::dec << "\n";
                    } else if (im.valid && im.base_address && k < ps.image_fetched.size() && ps.image_fetched[k] &&
                        im.width && im.height && im.type == 9) {
                        const int hit = registry.find_color(im.base_address, static_cast<uint32_t>(i));
                        bool is_attachment = false;
                        if (hit >= 0) for (int c : t.color) if (c == hit) is_attachment = true;
                        if (hit >= 0 && !is_attachment) {
                            // sample the earlier pass's image (identity data, T# swizzle on a dedicated view)
                            ChainImage& src = images[hit];
                            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                            vi.image = src.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = src.format;
                            try { vi.components = gcn_component_mapping(im); } catch (...) {}
                            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                            VkImageView v = VK_NULL_HANDLE;
                            vk_check(vkCreateImageView(device, &vi, nullptr, &v), "vkCreateImageView(rt sample)");
                            cleanup.push_back([&, v] { vkDestroyImageView(device, v, nullptr); });
                            ii.imageView = v;
                            sampled_rts.insert(hit);
                            ++stats.rt_sampled;
                            if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE"))
                                REPLAY_LOG << "CHAIN_RT_READ draw=" << i << " base=0x" << std::hex << im.base_address
                                           << std::dec << " target=" << hit << "\n";
                        } else if (hit < 0) {
                            const VkFormat fmt = gcn_image_vk_format(im);
                            const uint64_t need = gcn_linear_image_size(im);
                            const VkImageView view = (fmt != VK_FORMAT_UNDEFINED && need && need <= 256ull * 1024 * 1024)
                                ? sample_guest(im, {*d.capture, im.base_address, need, need, 1}, fmt) : VK_NULL_HANDLE;
                            if (view) {
                                if (cs_written.count(im.base_address)) ++cause_compute;
                                ii.imageView = view;
                                ++stats.guest_sampled;
                            } else {
                                ++stats.dummy_sampled;
                                const auto cw = cs_written.find(im.base_address);
                                const char* cause = cw != cs_written.end() ? "compute-written (dispatch not executed)"
                                                  : fmt == VK_FORMAT_UNDEFINED ? "format unsupported"
                                                  : !capture.contains(im.base_address, std::max<uint64_t>(need, 1)) ? "outside capture (texture pool)"
                                                  : "unreadable";
                                if (cw != cs_written.end()) ++cause_compute;
                                else if (fmt == VK_FORMAT_UNDEFINED) ++cause_format;
                                else if (!capture.contains(im.base_address, std::max<uint64_t>(need, 1))) ++cause_outside;
                                else ++cause_other;
                                std::ostringstream why;
                                why << "[cause=" << cause << "] ";
                                why << "draw " << i << " image " << k << " guest texture unusable: base=0x" << std::hex << im.base_address
                                    << std::dec << " " << im.width << "x" << im.height << " dfmt=" << int(im.data_format)
                                    << " nfmt=" << int(im.num_format) << " tile=" << int(im.tiling_index)
                                    << " vkfmt=" << fmt << " bytes=" << need;
                                stats.failures.push_back(why.str());
                            }
                        } else {
                            ++stats.dummy_sampled;   // feedback loop: the pass samples one of its own targets
                            stats.failures.push_back("draw " + std::to_string(i) + ": texture is its own render target (feedback), dummy bound");
                        }
                    } else if (im.valid && im.base_address && k < ps.image_fetched.size() && ps.image_fetched[k] &&
                               im.width && im.height && im.type == 11 && im.width == im.height) {
                        // Cubemap: 6 consecutive slices, each holding the whole mip chain; only level 0 is uploaded.
                        const VkFormat fmt = gcn_image_vk_format(im);
                        try {
                            if (fmt == VK_FORMAT_UNDEFINED) throw std::runtime_error("format unsupported");
                            const uint64_t face0 = gcn_linear_image_size(im);
                            // Slice stride includes the padded mip chain.
                            uint64_t stride = 0;
                            for (uint32_t lv = 0; lv <= im.last_level && lv < 16; ++lv) {
                                gcn_image_desc m = im;
                                m.width = std::max(1u, im.width >> lv); m.height = std::max(1u, im.height >> lv);
                                const uint32_t pad = gcn_is_bc(im.data_format) ? 32u : 8u;
                                m.pitch = (m.width + pad - 1) / pad * pad;
                                stride += gcn_linear_image_size(m);
                            }
                            stride = (stride + 255) & ~255ull;
                            if (!face0 || std::max(face0, stride) > (256ull * 1024 * 1024) / 6) throw std::runtime_error("cube size");
                            bool first = false;
                            const VkImageView view = sample_guest(im, {*d.capture, im.base_address, face0, stride, 6}, fmt, &first);
                            if (!view) throw std::runtime_error("unreadable cube face");
                            ii.imageView = view;
                            ++stats.guest_sampled;
                            if (first) ++stats.cube_sampled;
                        } catch (const ChainTextureTransferFailure&) {
                            throw;
                        } catch (const std::exception& e) {
                            ++stats.dummy_sampled;
                            ++stats.cube_failed;
                            stats.failures.push_back("draw " + std::to_string(i) + ": cubemap unusable (" + e.what() + ")");
                        }
                    } else {
                        ++stats.dummy_sampled;
                        std::ostringstream why;
                        why << "draw " << i << " image " << k << " dummy: valid=" << im.valid << " base=0x" << std::hex << im.base_address
                            << std::dec << " fetched=" << (k < ps.image_fetched.size() ? int(ps.image_fetched[k]) : -1)
                            << " " << im.width << "x" << im.height << " type=" << im.type << " dfmt=" << int(im.data_format);
                        stats.failures.push_back(why.str());
                    }
                    image_infos[binding] = ii;
                }
                for (size_t k = 0; k < ps.samplers.size() && k < ps.sampler_bindings.size(); ++k) {
                    const gcn_sampler_desc& s = ps.samplers[k];
                    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                    si.magFilter = s.xy_mag_filter == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                    si.minFilter = s.xy_min_filter == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                    si.mipmapMode = s.mip_filter == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
                    const auto am = [](uint8_t c) {
                        return c == 0 ? VK_SAMPLER_ADDRESS_MODE_REPEAT : c == 1 ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT
                                                                                : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    };
                    si.addressModeU = am(s.clamp_x); si.addressModeV = am(s.clamp_y); si.addressModeW = am(s.clamp_z);
                    si.maxLod = 0.25f;   // only level 0 is uploaded
                    VkSampler sh = VK_NULL_HANDLE;
                    vk_check(vkCreateSampler(device, &si, nullptr, &sh), "vkCreateSampler(chain)");
                    cleanup.push_back([&, sh] { vkDestroySampler(device, sh, nullptr); });
                    sampler_infos[ps.sampler_bindings[k].spirv_binding] = {sh, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
                }

                // descriptor set
                std::map<VkDescriptorType, uint32_t> counts;
                for (const auto& b : bindings) counts[b.descriptorType]++;
                std::vector<VkDescriptorPoolSize> sizes;
                for (const auto& [ty, c] : counts) sizes.push_back({ty, c});
                VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                dpi.maxSets = 1; dpi.poolSizeCount = static_cast<uint32_t>(sizes.size()); dpi.pPoolSizes = sizes.data();
                VkDescriptorPool pool = VK_NULL_HANDLE;
                vk_check(vkCreateDescriptorPool(device, &dpi, nullptr, &pool), "vkCreateDescriptorPool(chain)");
                cleanup.push_back([&, pool] { vkDestroyDescriptorPool(device, pool, nullptr); });
                VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                dai.descriptorPool = pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &dsl;
                VkDescriptorSet set = VK_NULL_HANDLE;
                vk_check(vkAllocateDescriptorSets(device, &dai, &set), "vkAllocateDescriptorSets(chain)");
                VkDescriptorBufferInfo dummy_info{dummy_buffer.buffer, 0, 4096};
                VkDescriptorImageInfo dummy_image{VK_NULL_HANDLE, dummy_tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkDescriptorImageInfo dummy_sampler{default_sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
                std::vector<VkWriteDescriptorSet> writes;
                for (const auto& b : bindings) {
                    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                    w.dstSet = set; w.dstBinding = b.binding; w.descriptorCount = 1; w.descriptorType = b.descriptorType;
                    if (b.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
                        const auto f = buffer_infos.find(b.binding);
                        w.pBufferInfo = f == buffer_infos.end() ? &dummy_info : &f->second;
                    } else if (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
                        const auto f = image_infos.find(b.binding);
                        w.pImageInfo = f == image_infos.end() ? &dummy_image : &f->second;
                    } else if (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
                        const auto f = sampler_infos.find(b.binding);
                        w.pImageInfo = f == sampler_infos.end() ? &dummy_sampler : &f->second;
                    } else continue;
                    writes.push_back(w);
                }
                vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

                // vertex input from the fetch shader (V# per attribute)
                std::vector<VkVertexInputBindingDescription> vbind;
                std::vector<VkVertexInputAttributeDescription> vattr;
                std::vector<VkBuffer> vbufs;
                for (const auto& in : d.vs->vertex_inputs) {
                    const auto& a = in.attribute;
                    const auto& b = in.buffer;
                    const VkFormat vf = gcn_vertex_format(b.data_format, b.num_format);
                    if (vf == VK_FORMAT_UNDEFINED || !in.fetched)
                        throw std::runtime_error("vertex attribute " + std::to_string(a.location) + " dfmt=" +
                                                 std::to_string(b.data_format) + " nfmt=" + std::to_string(b.num_format) + " unsupported");
                    const size_t size = std::max<size_t>(b.size_bytes, 16);
                    if (size > 256u * 1024u * 1024u) throw std::runtime_error("vertex buffer too large");
                    std::vector<uint8_t> bytes;
                    if (!try_read_guest(*d.capture, b.base_address, b.size_bytes, bytes)) bytes.assign(size, 0);
                    bytes.resize(size, 0);
                    VkBufferResource vb = track_buffer(make_uploaded_buffer(device, physical, bytes.data(), bytes.size(),
                                                                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
                    const uint32_t binding = static_cast<uint32_t>(vbufs.size());
                    vbufs.push_back(vb.buffer);
                    vbind.push_back({binding, std::max<uint32_t>(b.stride, 1u),
                                     a.step_rate ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
                    vattr.push_back({a.location, binding, vf, a.inst_offset});
                }
                VkBufferResource index_buffer{};
                const bool indexed = d.opcode == 0x27;
                if (indexed) {
                    if (d.index_type > 1) throw std::runtime_error("unsupported index type");
                    const size_t n = static_cast<size_t>(d.vertex_count) * (d.index_type ? 4 : 2);
                    std::vector<uint8_t> idx;
                    if (!n || n > 64u * 1024u * 1024u || !try_read_guest(*d.capture, d.index_address, n, idx))
                        throw std::runtime_error("index buffer unreadable");
                    index_buffer = track_buffer(make_uploaded_buffer(device, physical, idx.data(), idx.size(),
                                                                     VK_BUFFER_USAGE_INDEX_BUFFER_BIT));
                }

                // pipeline (dynamic rendering, dynamic viewport/scissor)
                VkShaderModule vsm = VK_NULL_HANDLE, psm = VK_NULL_HANDLE;
                VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                smi.codeSize = vs_spv.size() * 4; smi.pCode = vs_spv.data();
                vk_check(vkCreateShaderModule(device, &smi, nullptr, &vsm), "vkCreateShaderModule(VS chain)");
                if (d.ps) {
                    smi.codeSize = ps_spv.size() * 4; smi.pCode = ps_spv.data();
                    vk_check(vkCreateShaderModule(device, &smi, nullptr, &psm), "vkCreateShaderModule(PS chain)");
                }
                cleanup.push_back([&, vsm, psm] { vkDestroyShaderModule(device, vsm, nullptr); vkDestroyShaderModule(device, psm, nullptr); });
                VkPipelineShaderStageCreateInfo stages[2]{};
                stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vsm, "main", nullptr};
                stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, psm, "main", nullptr};
                VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
                vin.vertexBindingDescriptionCount = static_cast<uint32_t>(vbind.size()); vin.pVertexBindingDescriptions = vbind.data();
                vin.vertexAttributeDescriptionCount = static_cast<uint32_t>(vattr.size()); vin.pVertexAttributeDescriptions = vattr.data();
                VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
                ia.topology = chain_topology(r.primitive_type);
                VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
                vp.viewportCount = 1; vp.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
                rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE;
                rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.0f;
                VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
                ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
                const bool has_depth = t.depth >= 0;
                ds.depthTestEnable = has_depth && r.depth_test;
                ds.depthWriteEnable = has_depth && r.depth_write && !r.depth.z_read_only;
                ds.depthCompareOp = static_cast<VkCompareOp>(std::min(r.depth_func, 7u));   // same order as CompareFunc
                ds.maxDepthBounds = 1.0f;
                std::vector<VkPipelineColorBlendAttachmentState> cba(t.max_slot);
                std::vector<VkFormat> cformats(t.max_slot, VK_FORMAT_UNDEFINED);
                for (uint32_t s = 0; s < t.max_slot; ++s) {
                    VkPipelineColorBlendAttachmentState& a = cba[s];
                    if (t.color[s] < 0) { a.colorWriteMask = 0; continue; }
                    cformats[s] = images[t.color[s]].format;
                    a.colorWriteMask = r.color[s].write_mask & 0xf;
                    const RtBlend& b = r.blend[s];
                    if (b.enable) {
                        a.blendEnable = VK_TRUE;
                        a.srcColorBlendFactor = chain_blend_factor(b.color_src);
                        a.dstColorBlendFactor = chain_blend_factor(b.color_dst);
                        a.colorBlendOp = chain_blend_op(b.color_fn);
                        a.srcAlphaBlendFactor = b.separate_alpha ? chain_blend_factor(b.alpha_src) : a.srcColorBlendFactor;
                        a.dstAlphaBlendFactor = b.separate_alpha ? chain_blend_factor(b.alpha_dst) : a.dstColorBlendFactor;
                        a.alphaBlendOp = b.separate_alpha ? chain_blend_op(b.alpha_fn) : a.colorBlendOp;
                    }
                }
                VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
                cb.attachmentCount = t.max_slot; cb.pAttachments = cba.data();
                std::memcpy(cb.blendConstants, r.blend_constants, sizeof(cb.blendConstants));
                const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
                VkPipelineDynamicStateCreateInfo dsi{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
                dsi.dynamicStateCount = 2; dsi.pDynamicStates = dyn;
                VkPipelineRenderingCreateInfo rci{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
                rci.colorAttachmentCount = t.max_slot; rci.pColorAttachmentFormats = cformats.data();
                rci.depthAttachmentFormat = has_depth ? images[t.depth].format : VK_FORMAT_UNDEFINED;
                VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
                gp.pNext = &rci; gp.stageCount = d.ps ? 2 : 1; gp.pStages = stages; gp.pVertexInputState = &vin;
                gp.pInputAssemblyState = &ia; gp.pViewportState = &vp; gp.pRasterizationState = &rs;
                gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb;
                gp.pDynamicState = &dsi; gp.layout = pl;
                if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE")) { std::fputs("T2 ", stderr); std::fflush(stderr); }
                VkPipeline pipeline = VK_NULL_HANDLE;
                vk_check(vkCreateGraphicsPipelines(device, ctx.pipeline_cache, 1, &gp, nullptr, &pipeline), "vkCreateGraphicsPipelines(chain)");
                ++ctx.gfx_pipelines_created;
                cleanup.push_back([&, pipeline] { vkDestroyPipeline(device, pipeline, nullptr); });

                if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE")) { std::fputs("T3 ", stderr); std::fflush(stderr); }
                // ---- record the pass ----
                for (int id : sampled_rts) to_layout(images[id], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
                std::vector<VkRenderingAttachmentInfo> catt(t.max_slot);
                uint32_t rw = 0, rh = 0;
                for (uint32_t s = 0; s < t.max_slot; ++s) {
                    catt[s] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                    if (t.color[s] < 0) continue;
                    ChainImage& im = images[t.color[s]];
                    to_layout(im, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, im.written);
                    catt[s].imageView = im.view;
                    catt[s].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    catt[s].loadOp = im.written ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
                    if (cache && r.color[s].fast_clear && touched_in_job.insert(static_cast<uint32_t>(t.color[s])).second) {
                        // CB_COLOR_INFO.FAST_CLEAR: the target is cleared to CLEAR_WORD0/1 when first bound in the frame
                        // (shadPS4 does the same); only 8-bit RGBA words are decoded, any other format clears to zero.
                        catt[s].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                        if (r.color[s].data_format == 10) {
                            const uint32_t w0 = r.color[s].clear_word0;
                            for (int c = 0; c < 4; ++c) catt[s].clearValue.color.float32[c] = static_cast<float>((w0 >> (8 * c)) & 0xff) / 255.0f;
                        }
                    }
                    catt[s].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                    im.written = true;
                    rw = rw ? std::min(rw, im.width) : im.width;
                    rh = rh ? std::min(rh, im.height) : im.height;
                }
                VkRenderingAttachmentInfo datt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                if (has_depth) {
                    ChainImage& im = images[t.depth];
                    to_layout(im, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, im.written);
                    datt.imageView = im.view; datt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                    datt.loadOp = (im.written && !r.depth.clear_depth) ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
                    datt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                    datt.clearValue.depthStencil = {r.depth.clear_z, 0};
                    im.written = true;
                    rw = rw ? std::min(rw, im.width) : im.width;
                    rh = rh ? std::min(rh, im.height) : im.height;
                }
                VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
                ri.renderArea = {{0, 0}, {rw, rh}}; ri.layerCount = 1;
                ri.colorAttachmentCount = t.max_slot; ri.pColorAttachments = catt.data();
                ri.pDepthAttachment = has_depth ? &datt : nullptr;
                vkCmdBeginRendering(cmd, &ri);
                VkViewport viewport{0, 0, static_cast<float>(rw), static_cast<float>(rh), 0.0f, 1.0f};
                if (r.has_viewport) {
                    viewport.x = r.vp_xoffset - std::fabs(r.vp_xscale); viewport.width = std::fabs(r.vp_xscale) * 2.0f;
                    viewport.y = r.vp_yoffset - r.vp_yscale; viewport.height = r.vp_yscale * 2.0f;
                    viewport.minDepth = std::clamp(r.vp_zoffset, 0.0f, 1.0f);
                    viewport.maxDepth = std::clamp(r.vp_zoffset + r.vp_zscale, 0.0f, 1.0f);
                }
                if (r.clip_disable) {   // VS does screen -> NDC with the push header: Vulkan viewport = whole screen
                    viewport.x = 0; viewport.y = 0;
                    viewport.width = static_cast<float>(std::min(props.limits.maxViewportDimensions[0], 16384u));
                    viewport.height = static_cast<float>(std::min(props.limits.maxViewportDimensions[1], 16384u));
                }
                VkRect2D scissor{{0, 0}, {rw, rh}};
                if (r.scissor_x1 > r.scissor_x0 && r.scissor_y1 > r.scissor_y0) {
                    const int32_t x0 = std::clamp(r.scissor_x0, 0, static_cast<int32_t>(rw)), y0 = std::clamp(r.scissor_y0, 0, static_cast<int32_t>(rh));
                    const int32_t x1 = std::clamp(r.scissor_x1, x0, static_cast<int32_t>(rw)), y1 = std::clamp(r.scissor_y1, y0, static_cast<int32_t>(rh));
                    scissor = {{x0, y0}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)}};
                }
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                if (replay_diagnostics() && std::getenv("ME1_CHAIN_TRACE")) { std::fputs("T4 ", stderr); std::fflush(stderr); }
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_size, push.data());
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, nullptr);
                if (!vbufs.empty()) {
                    std::vector<VkDeviceSize> offs(vbufs.size(), 0);
                    vkCmdBindVertexBuffers(cmd, 0, static_cast<uint32_t>(vbufs.size()), vbufs.data(), offs.data());
                }
                if (indexed) {
                    vkCmdBindIndexBuffer(cmd, index_buffer.buffer, 0, d.index_type ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
                    vkCmdDrawIndexed(cmd, d.vertex_count, 1, 0, 0, 0);
                } else {
                    vkCmdDraw(cmd, d.vertex_count, 1, 0, 0);
                }
                vkCmdEndRendering(cmd);
                VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
                                   VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
                ++stats.drawn;
            } catch (const ChainTextureTransferFailure&) {
                throw;
            } catch (const std::exception& e) {
                ++stats.skipped;
                stats.failures.push_back("draw " + std::to_string(i) + ": " + e.what());
            }
        }

        // ---- dump targets and submit ----
        struct Dump { uint32_t id; VkBufferResource buf; VkImage rgba; VkDeviceMemory mem; };
        std::vector<Dump> dumps;
        const bool can_blit = true;
        // Presented target: the colour target whose base is the flip buffer (VideoOut). When the flip buffer is known
        // but no pass of this job rendered into it, nothing valid exists to show: present clean black (an arbitrary
        // target, e.g. a single-channel R8 one, shows up as red noise). Without a known flip buffer (PC CLI) the last
        // written target with at least RGB channels is used.
        int present_id = -1;
        {
            uint32_t best_last = 0;
            for (const RtEntry& e : registry.entries()) {
                if (e.kind != 0 || !images[e.id].written) continue;
                if (present_base) {
                    if (e.base == present_base) { present_id = static_cast<int>(e.id); break; }
                    continue;
                }
                const bool rgb = e.data_format != 2 && e.data_format != 3 && e.data_format != 1 && e.data_format != 4 && e.data_format != 5;
                if (!rgb) continue;
                if (present_id < 0 || e.last_draw >= best_last) { best_last = e.last_draw; present_id = static_cast<int>(e.id); }
            }
            // The game renders frame N+1 into the OTHER VideoOut buffer while flip N shows this one, and the sink drops
            // most flips, so the buffer being flipped is usually rendered by a job that never ran (combo5: 129 chain
            // jobs, none rendered the flip buffer: 71 stale "persisted", 58 black = the flicker). Prefer an image of
            // this job rendered into any known flip buffer over a stale or black frame.
            if (present_id < 0 && present_base && cache) {
                cache->flip_bases.insert(present_base);
                for (const RtEntry& e : registry.entries()) {
                    if (e.kind != 0 || !images[e.id].written || !cache->flip_bases.count(e.base)) continue;
                    if (present_id < 0 || e.last_draw >= best_last) { best_last = e.last_draw; present_id = static_cast<int>(e.id); }
                }
                if (present_id >= 0) REPLAY_LOG << "CHAIN_PRESENT other flip buffer base=0x" << std::hex << registry.entries()[present_id].base << std::dec << " (flip_base=0x" << std::hex << present_base << std::dec << " not rendered by this job)\n";
            } else if (present_base && cache) {
                cache->flip_bases.insert(present_base);
            }
        }
        // Display size: a 1920x1088 render target (8-row aligned) is shown as 1920x1080, not squeezed into it.
        const auto display_size = [](uint32_t w, uint32_t h, uint32_t* ow, uint32_t* oh) {
            *ow = w > 1920 && w - 1920 < 16 ? 1920 : w;
            *oh = h > 1080 && h - 1080 < 16 ? 1080 : h;
        };
#if defined(__SWITCH__)
        constexpr bool dump_all = false;   // 8 MB RGBA copy + host buffer per target would exhaust the 64 MiB arena
#else
        constexpr bool dump_all = true;
#endif
        for (const RtEntry& e : registry.entries()) {
            ChainImage& im = images[e.id];
            if (e.kind != 0 || !im.written) continue;
            to_layout(im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
            if (!dump_all) continue;
            Dump dmp{e.id, {}, VK_NULL_HANDLE, VK_NULL_HANDLE};
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            info.imageType = VK_IMAGE_TYPE_2D; info.format = VK_FORMAT_R8G8B8A8_UNORM;
            info.extent = {im.width, im.height, 1}; info.mipLevels = 1; info.arrayLayers = 1;
            info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL;
            info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            vk_check(vkCreateImage(device, &info, nullptr, &dmp.rgba), "vkCreateImage(dump)");
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(device, dmp.rgba, &req);
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize = req.size;
            alloc.memoryTypeIndex = find_memory_type(physical, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            vk_check(replay_allocate_memory(device, &alloc, &dmp.mem, LIFT_VK_READBACK), "vkAllocateMemory(dump)");
            vk_check(vkBindImageMemory(device, dmp.rgba, dmp.mem, 0), "vkBindImageMemory(dump)");
            cleanup.push_back([&, dmp] { vkDestroyImage(device, dmp.rgba, nullptr); replay_free_memory(device, dmp.mem); });
            transition(cmd, dmp.rgba, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[1] = {static_cast<int32_t>(im.width), static_cast<int32_t>(im.height), 1};
            blit.dstOffsets[1] = blit.srcOffsets[1];
            vkCmdBlitImage(cmd, im.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dmp.rgba, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &blit, VK_FILTER_NEAREST);
            transition(cmd, dmp.rgba, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            dmp.buf = track_buffer(make_buffer(device, physical, static_cast<VkDeviceSize>(im.width) * im.height * 4,
                                               VK_BUFFER_USAGE_TRANSFER_DST_BIT, host, LIFT_VK_READBACK));
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {im.width, im.height, 1};
            vkCmdCopyImageToBuffer(cmd, dmp.rgba, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dmp.buf.buffer, 1, &copy);
            dumps.push_back(dmp);
        }
        (void)can_blit;
        if (texture_cmd) vk_check(vkEndCommandBuffer(texture_cmd), "vkEndCommandBuffer(texture batch)");
        vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer(chain)");
        const VkCommandBuffer both[2] = {texture_cmd, cmd};
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = texture_cmd ? 2 : 1;
        submit.pCommandBuffers = texture_cmd ? both : both + 1;
        vk_check(vkQueueSubmit(ctx.queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit(chain)");
        vk_check(vkQueueWaitIdle(ctx.queue), "vkQueueWaitIdle(chain)");

#if !defined(__SWITCH__)
        for (const auto& v : copy_verify) {
            void *a = nullptr, *b = nullptr;
            vk_check(vkMapMemory(device,v.src.memory,0,v.bytes,0,&a), "copy verify src");
            vk_check(vkMapMemory(device,v.dst.memory,0,v.bytes,0,&b), "copy verify dst");
            const bool equal = std::memcmp(a,b,v.bytes) == 0;
            REPLAY_LOG << "CHAIN_COPY_VERIFY seq=" << v.seq << " bytes=" << v.bytes << " equal=" << equal << " sha=" << sha256_hex(std::string(static_cast<char*>(a),v.bytes)) << "\n";
            vkUnmapMemory(device,v.src.memory); vkUnmapMemory(device,v.dst.memory);
        }
#endif
        std::string hash;
        uint32_t last_draw_best = 0;
        const Dump* best_dump = nullptr;
        for (const Dump& dmp : dumps) {
            const RtEntry& e = registry.entries()[dmp.id];
            const ChainImage& im = images[dmp.id];
            void* p = nullptr;
            const size_t bytes = static_cast<size_t>(im.width) * im.height * 4;
            vk_check(vkMapMemory(device, dmp.buf.memory, 0, bytes, 0, &p), "vkMapMemory(dump)");
            const auto* rgba = static_cast<const uint8_t*>(p);
            std::string ppm = "P6\n" + std::to_string(im.width) + " " + std::to_string(im.height) + "\n255\n";
            ppm.reserve(ppm.size() + im.width * im.height * 3);
            size_t nonzero = 0;
            for (size_t px = 0; px < static_cast<size_t>(im.width) * im.height; ++px) {
                ppm.append(reinterpret_cast<const char*>(rgba + px * 4), 3);
                nonzero += (rgba[px * 4] | rgba[px * 4 + 1] | rgba[px * 4 + 2]) != 0;
            }
            vkUnmapMemory(device, dmp.buf.memory);
            REPLAY_LOG << "CHAIN_RT " << registry.describe(dmp.id) << " nonzero_px=" << nonzero << "\n";
            if (e.last_draw >= last_draw_best) { last_draw_best = e.last_draw; hash = sha256_hex(ppm); best_dump = &dmp; }
            if (!dump_prefix.empty() && static_cast<int>(dmp.id) == present_id) {
                uint32_t pw = 0, ph = 0;
                display_size(im.width, im.height, &pw, &ph);
                std::string pp = "P6\n" + std::to_string(pw) + " " + std::to_string(ph) + "\n255\n";
                const size_t hdr = ppm.find("255\n") + 4;
                for (uint32_t y = 0; y < ph; ++y) pp.append(ppm, hdr + static_cast<size_t>(y) * im.width * 3, static_cast<size_t>(pw) * 3);
                std::ofstream po(out_path(dump_prefix + "presented.ppm"), std::ios::binary);
                po.write(pp.data(), static_cast<std::streamsize>(pp.size()));
            }
            if (!dump_prefix.empty()) {
                std::ostringstream name;
                name << dump_prefix << "rt" << dmp.id << "_" << std::hex << e.base << ".ppm";
                std::ofstream out(out_path(name.str()), std::ios::binary);
                out.write(ppm.data(), static_cast<std::streamsize>(ppm.size()));
            }
        }
#if defined(__SWITCH__)
        // Present the flip buffer's target straight from the chain image (TRANSFER_SRC after the submit above).
        if (stats.drawn == 0) throw std::runtime_error("render chain drew nothing");
        ChainImageCache::Entry* persisted_flip = nullptr;
        if (present_id < 0 && cache && present_base) {
            // Freshest persisted image of any known flip buffer (the one flipped now first, then the other buffer).
            for (auto& [k, ce] : cache->entries) {
                if (!ce.im.written || !cache->flip_bases.count(std::get<0>(k))) continue;
                if (!persisted_flip || ce.last_job > persisted_flip->last_job) persisted_flip = &ce;
            }
        }
        if (present_id >= 0) {
            const ChainImage& bi = images[present_id];
            uint32_t pw = 0, ph = 0;
            display_size(bi.width, bi.height, &pw, &ph);
            REPLAY_LOG << "CHAIN_PRESENT " << registry.describe(present_id) << " flip_base=0x" << std::hex << present_base << std::dec
                      << " shown=" << pw << "x" << ph << "\n";
            switch_present_loop(physical, device, ctx.queue, ctx.queue_family, ctx.vi_surface, bi.image, pw, ph);
            hash = "presented";
        } else if (persisted_flip) {
            // No pass of this job rendered into the flip buffer, but an earlier job did (persistent target): show it.
            VkCommandBufferAllocateInfo pca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            pca.commandPool = ctx.command_pool; pca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; pca.commandBufferCount = 1;
            VkCommandBuffer pcmd = VK_NULL_HANDLE;
            vk_check(vkAllocateCommandBuffers(device, &pca, &pcmd), "vkAllocateCommandBuffers(persisted)");
            VkCommandBufferBeginInfo pbegin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            vk_check(vkBeginCommandBuffer(pcmd, &pbegin), "vkBeginCommandBuffer(persisted)");
            if (persisted_flip->im.layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
                transition(pcmd, persisted_flip->im.image, VK_IMAGE_ASPECT_COLOR_BIT, persisted_flip->im.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            vk_check(vkEndCommandBuffer(pcmd), "vkEndCommandBuffer(persisted)");
            VkSubmitInfo psub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            psub.commandBufferCount = 1; psub.pCommandBuffers = &pcmd;
            vk_check(vkQueueSubmit(ctx.queue, 1, &psub, VK_NULL_HANDLE), "vkQueueSubmit(persisted)");
            vk_check(vkQueueWaitIdle(ctx.queue), "vkQueueWaitIdle(persisted)");
            persisted_flip->im.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            vkFreeCommandBuffers(device, ctx.command_pool, 1, &pcmd);
            uint32_t pw = 0, ph = 0;
            display_size(persisted_flip->im.width, persisted_flip->im.height, &pw, &ph);
            REPLAY_LOG << "CHAIN_PRESENT persisted target flip_base=0x" << std::hex << present_base << std::dec << " (not rendered by this job) shown=" << pw << "x" << ph << "\n";
            switch_present_loop(physical, device, ctx.queue, ctx.queue_family, ctx.vi_surface, persisted_flip->im.image, pw, ph, false);
            hash = "persisted";
        } else {
            // No pass rendered into the flip buffer: keep whatever is on screen (the swapchain is persistent), do not
            // present black: those black presentations were the flicker of combo5 (58 of 152 jobs).
            REPLAY_LOG << "CHAIN_PRESENT none (flip_base=0x" << std::hex << present_base << std::dec << " not rendered by this job): screen kept\n";
            hash = "kept";
        }
#else
        (void)best_dump;
        if (present_id >= 0) REPLAY_SUMMARY << "CHAIN_PRESENT " << registry.describe(present_id) << "\n";
        if (!dump_prefix.empty() && present_id < 0) {
            // Same rule as the console: nothing rendered into the flip buffer -> clean black 1920x1080.
            std::string pp = "P6\n1920 1080\n255\n";
            pp.append(static_cast<size_t>(1920) * 1080 * 3, '\0');
            std::ofstream po(out_path(dump_prefix + "presented.ppm"), std::ios::binary);
            po.write(pp.data(), static_cast<std::streamsize>(pp.size()));
        }
#endif
        REPLAY_SUMMARY << "CHAIN_SUMMARY draws=" << stats.draws << " drawn=" << stats.drawn << " skipped=" << stats.skipped
                  << " tex_from_rt=" << stats.rt_sampled << " tex_from_guest=" << stats.guest_sampled
                  << " tex_dummy=" << stats.dummy_sampled << " cube_ok=" << stats.cube_sampled << " cube_fail=" << stats.cube_failed << " dispatches_copied=" << copied_dispatches << " dispatches_not_executed=" << (stats.dispatches_seen - copied_dispatches) << "\n";
        if (cache) {
            for (const RtEntry& e : registry.entries()) {
                if (!persisted.count(e.id) || e.kind != 0) continue;
                const ChainImage& im = images[e.id];
                const ChainImageCache::Key k{e.base, im.width, im.height, static_cast<uint32_t>(im.format)};
                const auto it = cache->entries.find(k);
                if (it != cache->entries.end()) it->second.im = im;   // final layout + written flag
            }
        }
        {
            // At most 12 individual lines per job (the console log had 8,175 of them for 171 jobs); the totals by cause
            // are always printed.
            std::map<std::string, uint32_t> by_cause;
            size_t shown = 0;
            for (const std::string& f : stats.failures) {
                std::string key = f;
                const size_t colon = key.find(": ");
                if (colon != std::string::npos) key = key.substr(colon + 2);
                key = key.substr(0, key.find(" ("));
                key = key.substr(0, key.find(" base="));
                if (f.rfind("[cause=", 0) == 0) key = f.substr(0, f.find(']') + 1);
                ++by_cause[key];
                if (shown < 12) { REPLAY_LOG << "CHAIN_FAIL " << f << "\n"; ++shown; }
            }
            if (stats.failures.size() > shown) REPLAY_LOG << "CHAIN_FAIL ... " << (stats.failures.size() - shown) << " more\n";
            for (const auto& [k, c] : by_cause) REPLAY_LOG << "CHAIN_FAIL_TOTAL " << c << " x " << k << "\n";
            unsigned long long pool_used = 0, pool_reserved = 0;
            upload_pool_usage(&pool_used, &pool_reserved);
            REPLAY_LOG << "CHAIN_POOL used=" << pool_used << " reserved=" << pool_reserved << " cap=" << upload_pool_cap()
                      << " tex_reused=" << stats.tex_reused << " tex_uploaded=" << (stats.guest_sampled - stats.tex_reused)
                      << " tex_dummy=" << stats.dummy_sampled << "\n";
        }
        {
            uint32_t read_by_draws = 0, rt_bases = 0;
            for (const auto& [base, seq] : cs_written) {
                (void)seq;
                if (sampled_bases.count(base)) ++read_by_draws;
                if (registry.find_color(base, 0xffffffffu) >= 0) ++rt_bases;
            }
            REPLAY_LOG << "CHAIN_CS draws_reading_compute_written_buffers=" << draws_after_cs_buffer << " dispatches=" << stats.dispatches_seen << " distinct_storage_images=" << cs_written.size()
                      << " read_by_draw_textures=" << read_by_draws << " also_render_targets=" << rt_bases << "\n";
        }
        REPLAY_LOG << "CHAIN_COPY_MEMORY peak_bytes=" << copy_memory_allocated << " surfaces=" << copied_surfaces.size() << " views=" << copied_views.size() << " retained_after=0\n";
        REPLAY_LOG << "CHAIN_CAUSES dummy_textures compute_written=" << cause_compute << " outside_capture=" << cause_outside
                  << " format_unsupported=" << cause_format << " other=" << cause_other << "\n";
        finish();
        if (cache) cache->evict_idle();
        if (guest_textures) {
            guest_textures->retire(cache->job);
            stats.texture_cached = guest_textures->resident;
        }
        REPLAY_LOG << "CHAIN_TEXTURE uploads=" << stats.texture_uploads
                   << " bytes=" << stats.texture_upload_bytes << " waits=" << stats.texture_waits
                   << " cache_hits=" << stats.texture_cache_hits << " peak=" << stats.texture_peak
                   << " retained=" << stats.texture_cached << "\n";
        if (stats_out) *stats_out = stats;
        return hash;
    } catch (...) {
        if (cache) {
            // The recorded commands never ran: the layouts stored for this job's images are unknown. Drop them.
            try {
                vkDeviceWaitIdle(device);
                for (auto it = cache->entries.begin(); it != cache->entries.end();) {
                    if (it->second.last_job == cache->job) { ChainImageCache::free_image(device, it->second.im); it = cache->entries.erase(it); }
                    else ++it;
                }
            } catch (...) {}
            persisted.clear();
        }
        try { finish(); } catch (...) {}
        if (guest_textures) guest_textures->retire(cache->job, true);
        throw;
    }
}

