#pragma once
#include "t249_oom_retry.h"
#include "t31_metrics.h"
extern "C" uint64_t t32_pending_bytes(void) __attribute__((weak));
namespace T32 {
inline thread_local bool in_drain=false;
inline constexpr uint64_t Trigger=1536ull<<20, Pressure=1792ull<<20, Critical=2048ull<<20, BufferTrigger=1400ull<<20, BufferCritical=1800ull<<20;
inline std::atomic<uint64_t> drains{}, freed{}, waits{}, image_bytes{};
template<class S,class Query,class Wait> void Drain(S& scheduler,Query query,Wait wait) {
    if(T249::callback_depth || T249::recovering || T249::submit_depth) return;
    const auto before=query();
    if(before<(64ull<<20))return;
    ++drains;
    const bool bound = T249::bind_epoch == T249::Epoch();
    scheduler.PopPendingOperations();
    if(bound) T249::bind_epoch=T249::Epoch();
    if(query()>=(64ull<<20) && !bound) {
        const auto target=scheduler.CurrentTick();
        struct Scope { Scope(){in_drain=true;} ~Scope(){in_drain=false;} } scope;
        scheduler.Flush();
        ++waits;
        wait(target,uint64_t(T249_WAIT_NS));
        scheduler.PopPendingOperations();
    }
    const auto after=query();
    if(before>after)freed+=before-after;
}
}
