#pragma once

#include <memory>
#include <optional>
#include <vector>
#include "../../runtime/switch/source/lift_diag.h"

struct Pm4Probe {
    LiftPm4Fault site{};
    void (*report)(const LiftPm4Fault*) = nullptr;
    void (*sample)(LiftPm4Fault*) = nullptr;

    void begin_dcb(uint64_t address) {
        site.dcb = address;
        site.offset_dw = 0;
        site.opcode = UINT32_MAX;
    }

    LiftPm4Fault describe(LiftPm4Operation operation, uint64_t bytes, size_t size, size_t capacity) const noexcept {
        LiftPm4Fault fault = site;
        fault.operation = operation;
        fault.bytes = bytes;
        fault.size = size;
        fault.capacity = capacity;
        return fault;
    }
};

template <typename Allocate>
auto pm4_allocate(Pm4Probe* probe, LiftPm4Operation operation, uint64_t bytes, const Allocate& allocate,
                  size_t size = 0, size_t capacity = 0) {
    if (!probe) return allocate();
    std::optional<LiftPm4Fault> allocation;
    if (probe->sample && bytes >= 128 * 1024) {
        allocation = probe->describe(operation, bytes, size, capacity);
        probe->sample(&*allocation);
    }
    try {
        return allocate();
    } catch (const std::bad_alloc&) {
        if (probe->report) {
            if (!allocation) allocation = probe->describe(operation, bytes, size, capacity);
            probe->report(&*allocation);
        }
        throw;
    }
}

template <typename T>
struct Pm4Allocator {
    using value_type = T;
    Pm4Probe* probe = nullptr;
    LiftPm4Operation operation = LIFT_PM4_BODY;

    Pm4Allocator() = default;
    Pm4Allocator(Pm4Probe* p, LiftPm4Operation op) : probe(p), operation(op) {}
    template <typename U>
    Pm4Allocator(const Pm4Allocator<U>& other) noexcept
        : probe(other.probe), operation(other.operation) {}

    T* allocate(size_t count) {
        auto reserve = [count] { return std::allocator<T>{}.allocate(count); };
        if (!probe || count > SIZE_MAX / sizeof(T)) return reserve();
        const bool growth = operation == LIFT_PM4_DRAW_GROW || operation == LIFT_PM4_DISPATCH_GROW;
        return pm4_allocate(probe, operation, count * sizeof(T), reserve, growth ? probe->site.size : 0,
                            growth ? probe->site.capacity : 0);
    }
    void deallocate(T* p, size_t count) noexcept { std::allocator<T>{}.deallocate(p, count); }
    // All instances allocate and free through std::allocator.
    template <typename U> bool operator==(const Pm4Allocator<U>&) const noexcept { return true; }
    template <typename U> bool operator!=(const Pm4Allocator<U>&) const noexcept { return false; }
};

template <typename T>
using Pm4Vector = std::vector<T, Pm4Allocator<T>>;

template <typename T>
using Pm4Snapshots = Pm4Vector<std::unique_ptr<T>>;

/* These snapshots contain an entire register file. Grow just the index so
 * existing snapshots retain their addresses and never have to be copied. */
template <typename T>
T& append_snapshot(Pm4Snapshots<T>& snapshots, Pm4Probe* probe, LiftPm4Operation operation) {
    if (probe) {
        probe->site.size = snapshots.size();
        probe->site.capacity = snapshots.capacity();
    }
    auto snapshot = pm4_allocate(probe, operation, sizeof(T), [] { return std::make_unique<T>(); },
                                 snapshots.size(), snapshots.capacity());
    return *snapshots.emplace_back(std::move(snapshot));
}
