#pragma once
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <memory>
#include <cstdarg>
#include "journal115.h"
#ifdef __SWITCH__
#include "lift_session.h"
#endif
#include <vector>

namespace Candidate115 {
inline bool a{}, b{};
inline std::once_flag frozen;
inline FILE* evidence{};
inline std::mutex evidence_mutex;
inline void Evidence(const char* format, ...) {
    std::lock_guard lock(evidence_mutex);
    va_list args;
    va_start(args,format); std::vfprintf(stderr,format,args); va_end(args);
    if(evidence) {
        va_start(args,format); std::vfprintf(evidence,format,args); va_end(args);
        std::fflush(evidence); // normal stdio only; no fsync per event
    }
}
inline std::atomic<uint64_t> preparations{}, kept_retirements{}, rotations{}, barriers{}, invalid_destinations{};
inline bool Read(const char* path) {
    auto* f = std::fopen(path, "rb");
    if (!f) return false;
    const int value = std::fgetc(f), end = std::fgetc(f);
    std::fclose(f);
    // Strict, independently frozen switches; missing/malformed means OFF.
    return value == '1' && (end == EOF || end == '\n' || end == '\r');
}
inline void Freeze(const char* apath, const char* bpath) {
    std::call_once(frozen, [&] {
#ifdef __SWITCH__
        char path[1024];
        if(lift_session_path(path,sizeof(path),"candidate115.log")) evidence=std::fopen(path,"wb");
        char periodic[1024],final[1024];
        if(lift_session_path(periodic,sizeof(periodic),"candidate115-journal.log") &&
           lift_session_path(final,sizeof(final),"candidate115-final.log")) Journal115::Start(periodic,final);
#endif
        a = Read(apath); b = Read(bpath);
        Evidence("115 frozen A=%u B=%u robustness2=exact104 evidence=%u\n", a, b, evidence!=nullptr);
    });
}
// This is a CPU preparation scope, not a fence queue. All retirement continues
// through Scheduler::pending_ops and its original master timeline semaphore.
struct Preparation;
inline thread_local Preparation* preparation{};
struct Lease {uint64_t tick=UINT64_MAX;};
struct Preparation {
    void* owner;
    Preparation* previous;
    std::function<uint64_t()> tick;
    std::shared_ptr<Lease> lease;
    bool installed{};
    struct Arena {void* address; void (*seal)(void*, uint64_t);};
    std::vector<Arena> arenas;
    uint64_t consumed{};
    template<class Scheduler> explicit Preparation(Scheduler& scheduler)
        : owner(&scheduler), previous(preparation) {
        if (!a) return;
        if (previous) {assert(previous->owner==owner); return;}
        tick = [&scheduler] {return scheduler.CurrentTick();};
        preparation = this;
        installed=true;
        ++preparations;
    }
    ~Preparation() {
        if (!installed) return;
        // Include transfer/HLE commands and any still-unsubmitted final buffer.
        // A later tick is conservative when an internal Finish advanced it.
        const auto last = std::max(consumed, tick());
        for (auto arena : arenas) arena.seal(arena.address, last);
        if(lease) lease->tick=last;
        preparation = previous;
    }
    void Consumed(uint64_t t) {consumed = std::max(consumed, t);}
    void Track(void* p, void (*seal)(void*, uint64_t)) {
        if (std::none_of(arenas.begin(), arenas.end(), [p](auto v) {return v.address == p;}))
            arenas.push_back({p, seal});
    }
};
inline bool Preparing(const void* scheduler) {
    return a && preparation && preparation->owner == scheduler;
}
template<class Scheduler, class Function> struct Retirement {
    Scheduler* scheduler;
    Function callback;
    std::shared_ptr<Lease> lease;
    void operator()() {
        if (lease->tick==UINT64_MAX || !scheduler->IsFree(lease->tick)) {
            ++kept_retirements;
            scheduler->DeferOperation(std::move(*this));
        } else callback();
    }
};
template<class Scheduler, class Function> void Retire(Scheduler& scheduler, Function callback) {
    if (!Preparing(&scheduler)) {scheduler.DeferOperation(std::move(callback)); return;}
    auto& lease=preparation->lease;
    if(!lease) lease=std::make_shared<Lease>();
    scheduler.DeferOperation(Retirement<Scheduler,Function>{&scheduler,std::move(callback),lease});
}
template<class Check, class Report>
bool Destination(uint64_t address, uint64_t size, Check&& check, Report&& report) {
    // No access policy change: this observes the complete destination and the
    // original packet handler still performs precisely its original access.
    if (!size) return true;
    const bool valid = size <= UINT64_MAX - address && check(address, size);
    if (!valid) {++invalid_destinations; report(address, size);}
    return valid;
}
}
