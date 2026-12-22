#include "t2736_hooks.h"
#include "t3077_admission.h"
#pragma once
#include "../../../../runtime/switch/source/lift_joint_capture.h"
#include <atomic>
#include <deque>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include "lift_videocore_abi.h"

namespace T2004 {
inline int CaptureCopy(void*,LiftVcSpan*,uint32_t,LiftVcSpan*,uint32_t,void**);
inline constexpr size_t MaxBatchBytes = 16u*1024u*1024u;
inline constexpr size_t MaxQueuedBytes = 64u*1024u*1024u;
inline constexpr size_t MaxBatches = 4;
inline constexpr unsigned MaxSpans = 256;

/* T4098: monotonic publication watermark. A batch takes the next value after its
 * ticket is published; a flip reads the counter at admission (guest thread, lock
 * free) and waits only the FIFO prefix with generation <= that value, i.e. every
 * batch published before the flip. Later submissions get a higher generation and
 * are deliberately not waited (PS4 SubmitFlip semantics, #143). */
inline std::atomic<uint64_t> publication_generation{0};

// CPU command storage only. GPU resources continue to use scheduler timelines.
template<class Gpu> class Queue {
    struct Batch {
        std::vector<LiftVcSpan> dcb, ccb;
        std::vector<typename Gpu::CmdBuffer> pairs;
        std::shared_ptr<void> owner;
        uint64_t ticket{};
        uint64_t generation{};   /* T4098: assigned after SubmitOwnedGfx, monotonic */
        size_t bytes{};
    };
    std::deque<Batch> batches;
    size_t bytes{};
public:
    bool empty() const { return batches.empty(); }
    size_t Size() const { return batches.size(); }
    size_t Bytes() const { return bytes; }
    std::vector<uint64_t> PendingTickets() const {
        std::vector<uint64_t> out;
        out.reserve(batches.size());
        for (const auto& b : batches) out.push_back(b.ticket);
        return out;
    }
    /* T4098: publication watermark read at flip admission. */
    static uint64_t Generation() { return publication_generation.load(std::memory_order_acquire); }
    /* FIFO prefix published at or before a flip admission. The queue is generation
     * ordered (assigned under api_mutex in Enqueue order), so the first higher
     * generation ends the prefix: this is exactly "submitted before the flip". */
    std::vector<uint64_t> PendingTicketsThrough(uint64_t max_generation) const {
        std::vector<uint64_t> out;
        out.reserve(batches.size());
        for (const auto& b : batches) {
            if (b.generation > max_generation) break;
            out.push_back(b.ticket);
        }
        return out;
    }
    /* Cheap post-wait invariant: no batch published before the flip is still queued. */
    bool HasTicketsThrough(uint64_t max_generation) const {
        return !batches.empty() && batches.front().generation <= max_generation;
    }
    void Retire(Gpu& gpu) {
        while (!batches.empty() && batches.front().ticket &&
               gpu.IsSubmitComplete(batches.front().ticket)) {
            bytes -= batches.front().bytes;
            batches.pop_front();
        }
    }
    void Wait(Gpu& gpu) { Wait(gpu,[](Gpu& g,uint64_t t){return g.WaitSubmitTicket(t);}); }
    template<class Waiter> void Wait(Gpu& gpu,Waiter&& wait) {
        while (!batches.empty()) {
            const auto ticket = batches.front().ticket;
            if (!ticket || !wait(gpu,ticket))
                throw std::runtime_error("CP ticket did not complete; retain command owners");
            Retire(gpu);
        }
    }
    template<class Range>
    void Enqueue(Gpu& gpu, bool& faulted, const LiftVcSpan* d, uint32_t nd,
                 const LiftVcSpan* c, uint32_t nc, LiftVcCapture capture,
                 LiftVcRelease release, void* opaque, Range range) {
        if (nd>MaxSpans || (nd && !d) || (nc && (!c || nc!=nd)) || !capture || !release)
            throw std::invalid_argument("DCB array required; CCB must retain every DCB index");
        size_t total=0;
        auto validate=[&](const LiftVcSpan& span, bool constant, unsigned i) {
            auto fail=[&](const char* reason) {
                throw std::invalid_argument(std::string(constant?"CCB[":"DCB[")+
                                            std::to_string(i)+"] "+reason);
            };
            if (!span.dwords) { if (constant) return; fail("Submitting a null DCB"); }
            if (span.dwords>0xfffff) fail("size exceeds upstream 0x3ffffc-byte limit");
            const size_t n=size_t(span.dwords)*4;
            if (!span.words || (capture==CaptureCopy && (reinterpret_cast<uintptr_t>(span.words)&3)) ||
                !range(span.guest_addr,n)) fail("invalid PM4 span");
            if (n>MaxBatchBytes-total) fail("aggregate batch exceeds 16 MiB");
            total+=n;
        };
        for (unsigned i=0;i<nd;++i) { validate(d[i],false,i); if(nc)validate(c[i],true,i); }
        if (!nd) return;
        Retire(gpu);
        while (batches.size()>=MaxBatches || total>MaxQueuedBytes-bytes) {
            const auto ticket=batches.front().ticket;
            if (!ticket || !gpu.WaitSubmitTicket(ticket))
                throw std::runtime_error("CP admission failed; retain command owners");
            Retire(gpu);
        }
        // Reserve budget and every descriptor before invoking the first word copy.
        batches.emplace_back();
        auto& batch=batches.back(); batch.bytes=total; bytes+=total;
        bool published=false;
        try {
            batch.dcb.assign(d,d+nd);
            if(nc)batch.ccb.assign(c,c+nc);
            batch.pairs.resize(nd);
            for(unsigned i=0;i<nd+nc;++i){const auto& r=i<nd?d[i]:c[i-nd];
                T2736::Emit(RV_SEND,nullptr,nullptr,&batch,0,r.words,r.dwords,r.guest_addr,i<nd?0:1,i,r.words,size_t(r.dwords)*4);}
            void* owner=nullptr;
            const int result=capture(opaque,batch.dcb.data(),nd,batch.ccb.data(),nc,&owner);
            batch.owner=std::shared_ptr<void>(owner,release);
            if(result || !owner)throw std::bad_alloc();
            for(unsigned i=0;i<nd;++i) {
                const auto& ds=batch.dcb[i];
                const LiftVcSpan cs=nc?batch.ccb[i]:LiftVcSpan{};
                if(ds.dwords!=d[i].dwords || ds.guest_addr!=d[i].guest_addr || !ds.words ||
                   (reinterpret_cast<uintptr_t>(ds.words)&3) ||
                   (nc && (cs.dwords!=c[i].dwords || cs.guest_addr!=c[i].guest_addr)) ||
                   (cs.dwords && (!cs.words || (reinterpret_cast<uintptr_t>(cs.words)&3))))
                    throw std::invalid_argument("Capture changed span metadata");
                T2736::Emit(RV_OWN,nullptr,nullptr,&batch,0,ds.words,ds.dwords,ds.guest_addr,0,i);
                if(cs.dwords)T2736::Emit(RV_OWN,nullptr,nullptr,&batch,0,cs.words,cs.dwords,cs.guest_addr,1,nd+i);
                batch.pairs[i]={{ds.words,ds.dwords},{cs.words,cs.dwords}};
            }
            T3077::Record admission(batch.dcb.data(),nd,batch.ccb.data(),nc);
            batch.ticket=gpu.SubmitOwnedGfx(batch.pairs,published);
            batch.generation=publication_generation.fetch_add(1,std::memory_order_acq_rel)+1;
            admission.Publish(batch.ticket);
            lift_joint_admit(batch.ticket);
        } catch (...) {
            if(published)faulted=true; // Ticketless partial publication: never release live spans.
            else {bytes-=batch.bytes;batches.pop_back();}
            throw;
        }
    }
};

struct CopyOwner { std::vector<std::vector<uint32_t>> words; };
inline void ReleaseCopy(void* p) { delete static_cast<CopyOwner*>(p); }
inline int CaptureCopy(void*,LiftVcSpan* d,uint32_t nd,LiftVcSpan* c,uint32_t nc,void** out) {
    auto owner=std::make_unique<CopyOwner>();
    owner->words.resize(size_t(nd)+nc);
    for(unsigned i=0;i<nd+nc;++i) {
        auto& span=i<nd?d[i]:c[i-nd];
        if(!span.dwords)continue;
        auto& copy=owner->words[i];copy.assign(span.words,span.words+span.dwords);
        span.words=copy.data();
    }
    *out=owner.release();return 0;
}
} // namespace T2004
