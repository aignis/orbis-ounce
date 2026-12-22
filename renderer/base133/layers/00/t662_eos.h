// SPDX-License-Identifier: GPL-2.0-or-later
// AMD SI/CI programming guide rev1, 2012-04-18, pp39-40 (EOS):
// https://www.x.org/docs/AMD/old/si_programming_guide_v2.pdf
// AMD CIK register reference, VGT_EVENT_INITIATOR CS_DONE=47 / PS_DONE=48:
// https://www.x.org/docs/AMD/old/CIK_3D_registers_v2.pdf
// EOS identifies shader completion; its GDS-store command copies the selected
// partition range, while command 2 writes a dword after earlier GDS writes have
// been confirmed. It is not an EOP/global CB/DB flush or a CPU cache invalidate.
// Deferred conservatively waits the entire submitted Vulkan batch. GdsStore
// retains the existing synchronous, one-dword staging path; larger GDS ranges
// and partition-base emulation remain unsupported (asserted, never fabricated).
// A HOST barrier + successful timeline wait establishes execution/availability.
// Noncoherent payload visibility still needs the resource's invalidate/readback;
// a release fence on the label alone does NOT supply that guarantee. In
// particular, arbitrary imported guest-arena GPU writes are not invalidated here.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <semaphore>
#include <utility>
namespace T662 {
enum Mode : unsigned { Immediate, Deferred, Finish };
inline std::atomic<unsigned> mode{Immediate};
inline std::atomic<uint64_t> cs_done{}, ps_done{}, other{}, signal{}, gds{}, null_gds{};
inline std::atomic<uint64_t> queued{}, published{}, pending{}, gds_sync{}, last_tick{};
inline const char* Name(unsigned v) { return v==Deferred?"Deferred":v==Finish?"Finish":"Immediate"; }
inline void Count(unsigned event,unsigned command) {
 (event==47?cs_done:event==48?ps_done:other).fetch_add(1,std::memory_order_relaxed);
 (command==1?gds:signal).fetch_add(1,std::memory_order_relaxed);
}
// All callbacks use the SAME FIFO as EOP/RELEASE_MEM. Register BEFORE Flush:
// CurrentTick() after Flush belongs to a new, possibly never submitted batch.
// Payloads/packets are values, never pointers into the guest command stream.
template<class Scheduler,class Flush,class Publish>
void Post(Scheduler& scheduler,Flush&& flush,Publish&& publish) {
 const auto tick=scheduler.CurrentTick();last_tick.store(tick,std::memory_order_relaxed);
 ++queued;++pending;
 scheduler.DeferPriorityOperation([tick,publish=std::forward<Publish>(publish)]() mutable {
  (void)tick; // The scheduler waits this exact tick before invoking this callback.
  publish();++published;--pending;
 });
 flush();
}
template<class Scheduler,class Flush>
void Drain(Scheduler& scheduler,Flush&& flush) {
 auto done=std::make_shared<std::binary_semaphore>(0);
 scheduler.DeferPriorityOperation([done]{done->release();});
 flush();done->acquire();
}
template<class Scheduler,class Flush,class FinishWork,class Publish>
void Signal(unsigned selected,Scheduler& scheduler,Flush&& flush,FinishWork&& finish,Publish&& publish) {
 if(selected==Deferred) {Post(scheduler,std::forward<Flush>(flush),std::forward<Publish>(publish));return;}
 // A hot switch back to the control must not let queued EOS write an older
 // value after the new immediate label. Finish also drains preceding EOPs.
 if(selected==Finish || pending.load(std::memory_order_acquire))Drain(scheduler,flush);
 if(selected==Finish)finish();
 publish();++published;
}
}
