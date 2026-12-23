// Compiled only into the native test closure, in BufferCache's constructor.
#ifdef T292_PC_BANK
T292::bank = [this](bool protection) {
    constexpr VAddr base = 0x6800000000;
    constexpr uint32_t n = 2 * 1024 * 1024;
    auto require = [](bool ok, const char* what) { if (!ok) throw std::runtime_error(what); };
    auto load = [&](VAddr addr, uint32_t bytes, bool write = false) {
        auto id = FindBuffer(addr, bytes);
        auto& b = slot_buffers[id];
        SynchronizeBuffer(b, addr, bytes, write, false);
        if (write) gpu_modified_ranges.Add(addr, bytes);
        return id;
    };
    auto read = [&](Buffer& b, VAddr addr, uint32_t bytes) {
        Buffer host{instance, scheduler, MemoryUsage::Download, 0, AllFlags, bytes};
        scheduler.EndRendering();
        if (auto barrier = b.GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                       vk::PipelineStageFlagBits2::eTransfer))
            scheduler.CommandBuffer().pipelineBarrier2(vk::DependencyInfo{
                .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &*barrier});
        scheduler.CommandBuffer().copyBuffer(b.Handle(), host.Handle(),
            vk::BufferCopy{b.Offset(addr), 0, bytes});
        scheduler.Finish();
        vmaInvalidateAllocation(instance.GetAllocator(), host.buffer.allocation, 0, bytes);
        return std::vector<uint8_t>(host.mapped_data.begin(), host.mapped_data.begin() + bytes);
    };
    std::vector<uint8_t> expected(n);
    for (uint32_t i=0; i<n; ++i) expected[i] = (i * 37 + i / 257) & 255;
    auto write = [&](VAddr addr, const void* data, size_t bytes) {
        if (protection) std::memcpy(reinterpret_cast<void*>(addr), data, bytes);
        else require(memory->TryWriteBacking(reinterpret_cast<void*>(addr), data, bytes), "alias write");
    };
    write(base, expected.data(), n);
    auto id = load(base, n);
    const auto baddr = slot_buffers[id].CpuAddr();
    const auto bsize = slot_buffers[id].SizeBytes();
    const auto neighbor = base + n + n/2;
    write(neighbor, expected.data(), n);
    auto nid = load(neighbor, n);
    require(read(slot_buffers[id], base, n) == expected, "initial full bytes");
    // Two independent buffers ensure MarkRegionAsCpuModified is range-local.
    const bool neighbor_dirty = IsRegionCpuModified(neighbor, n);
    require(!neighbor_dirty, "neighbor not initially clean");
    // Keep neighbor in this tick, while the first buffer is eligible.
    T292::Touch(&slot_buffers[nid], scheduler.CurrentTick());
    const auto before = T292::BlockBytes(instance.GetAllocator());
    RunGarbageCollector();
    require(IsRegionRegistered(base,n), "young LRU evicted");
    gc_tick += 200;
    RunGarbageCollector();
    require(IsRegionRegistered(base, n) == !bool(T292_BUFFER_GC), "clean eviction ON/OFF");
    require(IsRegionCpuModified(neighbor, n) == neighbor_dirty, "unrelated CPU dirtied");
    scheduler.Finish(); scheduler.Finish();
    const auto after = T292::BlockBytes(instance.GetAllocator());
    const uint8_t patch[] = {91, 32, 7, 201, 0, 44, 9};
    std::copy(std::begin(patch), std::end(patch), expected.begin() + 70001);
    write(base + 70001, patch, sizeof(patch));
    // Model the next guest submission: T8 scans at most once per generation.
    if (dirty_scanner) dirty_scanner->AdvanceGen();
    id = load(base, n);
    require(slot_buffers[id].CpuAddr() == baddr && slot_buffers[id].SizeBytes() == bsize, "same address recreation");
    require(read(slot_buffers[id], base, n) == expected, "partial rewrite full byte comparison");
    // GPU write in the current tick and after completion must both survive GC.
    id = load(base, n, true);
    slot_buffers[id].Fill(slot_buffers[id].Offset(base), n, 0x67452301);
    RunGarbageCollector();
    require(IsRegionRegistered(base,n), "same tick GPU evicted");
    const auto old_handle = slot_buffers[id].Handle();
    const auto retirement = scheduler.CurrentTick();
    auto joined = load(base, n + 65536);
    require(slot_buffers[id].is_deleted && slot_buffers[id].Handle() == old_handle,
            "JoinOverlap destroyed live source");
    RunGarbageCollector();
    require(!slot_buffers[joined].is_deleted, "joined GPU buffer evicted");
    auto actual = read(slot_buffers[joined], base, n);
    for (uint32_t i=0;i<n;++i) require(actual[i] == uint8_t(0x67452301 >> (8*(i%4))), "overlap GPU bytes");
    require(scheduler.GetMasterSemaphore()->KnownGpuTick() >= retirement, "retirement wait");
    require(T31::InRange((1ull<<36)-16384,16384), "BDA last page rejected");
    require(!T31::InRange((1ull<<36)-1,2), "BDA overflow accepted");
    require(!T31::InRange(~0ull,2), "BDA wrap accepted");
    constexpr uint32_t large = 129u*1024*1024;
    std::vector<uint8_t> payload(large);
    for(uint32_t i=0;i<large;++i) payload[i]=uint8_t(i*17+i/4096);
    Buffer target{instance,scheduler,MemoryUsage::DeviceLocal,0,AllFlags,large};
    const auto fallbacks=T31::fallback.load();
    WriteDataBuffer(target,0,payload.data(),large);
    require(read(target,0,large)==payload,"staging fallback full GPU bytes");
    require(T31::fallback.load()>fallbacks,"temporary staging not used");
    std::fprintf(stderr,"NRO31_BANK_PASS lru_young=kept lru_old=eligible bda=pass staging_bytes=%u fallback=pass\n",large);
    std::fprintf(stderr, "T292_BANK_PASS protection=%d gc=%d compared=%u blocks_before=%llu blocks_after=%llu recovered=%llu\n",
        protection,T292_BUFFER_GC,3*n,(unsigned long long)before,(unsigned long long)after,
        (unsigned long long)(before > after ? before-after : 0));
};
#endif
