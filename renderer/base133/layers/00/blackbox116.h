#include "va1354.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include "journal115.h"

#ifndef T3367_BLACKBOX_GUARD
#define T3367_BLACKBOX_GUARD 0
#endif
#if T3367_BLACKBOX_GUARD
extern "C" int lift_diag_enabled(void);
#endif
namespace Blackbox116 {
inline bool Recording() {
#if T3367_BLACKBOX_GUARD
 return lift_diag_enabled()!=0;
#else
 return true;
#endif
}

inline uint64_t ClockNs() {return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
constexpr size_t Capacity=512, MaxBindings=256, PushBytes=256, RegistrySize=16384;
enum Incomplete : uint64_t { Overflow=1, UnknownResource=2, RegistryBusy=4, DirectAddresses=8, PushOverflow=16 };
template<class H> uint64_t Id(H h) { return uint64_t((typename H::CType)h); }
struct Resource { uint64_t kind{}, handle{}, generation{}, parent{}, offset{}, size{}, address{}, last{}, current{}, completed{}, parent_generation{}, extent{}; };
struct Binding { uint64_t binding{}, element{}, type{}, layout{}, sampler{}; Resource resource{}; };
struct Dispatch {
 uint64_t serial{}, tick{}, completed{}, pipeline{}, shader{}, indirect{}, x{}, y{}, z{}, count{}, flags{}, push_size{};
 Resource arguments{};
 std::array<unsigned char,PushBytes> push{};
 std::array<Binding,MaxBindings> bindings{};
 uint64_t cpu_ns{};
};
struct Event { uint64_t serial{}, action{}; Resource resource{}; uint64_t flags{},cpu_ns{}; };
template<class T> struct Ring {
 struct Slot { std::atomic_flag busy{}; T value{}; };
 std::array<Slot,Capacity> slots{};
 std::atomic<uint64_t> next{}, dropped{};
 void Publish(T& value) {
 if(!Recording())return;
  value.serial=next.fetch_add(1)+1; auto& s=slots[(value.serial-1)%Capacity];
  if(s.busy.test_and_set(std::memory_order_acquire)) {++dropped;return;}
  // A delayed publisher may never overwrite a newer generation of this slot.
  if(s.value.serial<value.serial) s.value=value; else ++dropped;
  s.busy.clear(std::memory_order_release);
 }
 bool Read(size_t i,T& out) {
  auto& s=slots[i];if(s.busy.test_and_set(std::memory_order_acquire)) return false;
  out=s.value;s.busy.clear(std::memory_order_release);return true;
 }
};
inline Ring<Dispatch> dispatches;
inline Ring<Event> events;
struct Observation {uint64_t serial{},tick{},cpu_ns{},source{};};
struct CommandRow {uint64_t serial{},cpu_ns{},tick{},completed{},opcode{},flags{},bytes{};Resource src{},dst{};std::array<unsigned char,128> parameters{};};
inline Ring<Observation> observations;
inline Ring<CommandRow> commands;
inline std::array<Resource,RegistrySize> registry{};
inline std::atomic_flag registry_lock{};
inline std::atomic<uint64_t> generations{}, registry_misses{}, dump_busy{};
inline std::atomic<uint64_t> current_tick{}, completed_tick{};
inline void Observed(uint64_t tick,uint64_t source) {
 if(!Recording())return;Observation o{.tick=tick,.cpu_ns=ClockNs(),.source=source};observations.Publish(o);}
// Registry is a bounded probe table. Failure is explicit, never an invented generation.
inline Resource Lookup(uint64_t kind,uint64_t handle,bool create=false,Resource seed={}) {
 Resource out{.kind=kind,.handle=handle};
 if(!Recording())return out;
 if(!handle) return out;
 if(registry_lock.test_and_set(std::memory_order_acquire)) {++registry_misses;return out;}
 const auto start=((handle>>3)^(kind*131))%RegistrySize;
 for(size_t p=0;p<64;++p) {
  auto& r=registry[(start+p)%RegistrySize];
  if((r.handle==handle && r.kind==kind) || !r.handle) {
   if(create) {seed.kind=kind;seed.handle=handle;seed.generation=++generations;r=seed;}
   if(r.handle==handle && r.kind==kind) out=r;
   break;
  }
 }
 if(!out.generation) ++registry_misses;
 registry_lock.clear(std::memory_order_release);return out;
}
inline void EventFor(uint64_t action,Resource r,uint64_t tick=0,uint64_t done=0) {
 if(!Recording())return;
 r.current=tick ? tick:current_tick.load();r.completed=done ? done:completed_tick.load();
 Event e{.action=action,.resource=r,.flags=uint64_t(!tick)|uint64_t(!r.generation)*2,.cpu_ns=ClockNs()};events.Publish(e);
}
inline void Create(uint64_t kind,uint64_t h,uint64_t size=0,uint64_t address=0,uint64_t parent=0,uint64_t offset=0,uint64_t extent=0) {
 if(!Recording())return;
 auto pg=parent?Lookup(3,parent).generation:0;
 auto r=Lookup(kind,h,true,Resource{.parent=parent,.offset=offset,.size=size,.address=address,.parent_generation=pg,.extent=extent});EventFor(1,r);
}
inline void Address(uint64_t h,uint64_t address) {
 if(!Recording())return;
 auto r=Lookup(1,h);r.address=address;
 if(!registry_lock.test_and_set(std::memory_order_acquire)) {
  auto start=((h>>3)^131)%RegistrySize;
  for(size_t p=0;p<64;++p){auto& v=registry[(start+p)%RegistrySize];if(v.handle==h && v.kind==1){v.address=address;break;}}
  registry_lock.clear(std::memory_order_release);
 } else ++registry_misses;
 EventFor(5,r);
}
inline void Life(uint64_t action,uint64_t kind,uint64_t h,uint64_t offset=0,uint64_t size=0,uint64_t tick=0,uint64_t done=0) {
 if(!Recording())return;
 auto r=Lookup(kind,h);r.offset=offset;if(size)r.size=size;EventFor(action,r,tick,done);
}
inline Resource Use(uint64_t kind,uint64_t h,uint64_t tick,uint64_t& flags) {
 if(!Recording())return {};
 auto r=Lookup(kind,h);if(h && !r.generation)flags|=UnknownResource;
 if(h && !registry_lock.test_and_set(std::memory_order_acquire)) {
  auto start=((h>>3)^(kind*131))%RegistrySize;
  for(size_t p=0;p<64;++p) {auto& v=registry[(start+p)%RegistrySize];if(v.handle==h && v.kind==kind){v.last=tick;r.last=tick;break;}}
  registry_lock.clear(std::memory_order_release);
 } else if(h) flags|=RegistryBusy;
 if(r.parent) {auto parent=Use(3,r.parent,tick,flags);if(parent.generation!=r.parent_generation)flags|=UnknownResource;}
 return r;
}
// One fatal owner includes VA, blackbox and the caller's diagnostics. Followers
// wait only on CPU; never release them merely because the dump lock was busy.
enum class DumpState : unsigned { Idle, Writing, Complete, Error };
enum class DumpResult : unsigned { Complete, Error, Timeout, Reentrant };
inline std::atomic<DumpState> dump_state{DumpState::Idle};
inline std::atomic<uintptr_t> dump_owner{};
inline thread_local unsigned owner_token;
inline constexpr auto FatalWait = std::chrono::seconds(10);
inline int fd=-1, status_fd=-1;
inline int dump_errno{};
inline uint64_t dump_offset{}, dump_ring{};
inline void Error(int e) { if(!dump_errno) dump_errno=e?e:EIO; ++Journal115::io_errors; }
inline bool Write(const void* data,size_t size) {
 if(dump_errno)return false;
 if(fd<0){Error(EBADF);return false;}
 auto* bytes=static_cast<const char*>(data);
 const auto deadline=std::chrono::steady_clock::now()+FatalWait;
 while(size) {
  auto n=::write(fd,bytes,size);
  if(n<0 && errno==EINTR) {
   if(std::chrono::steady_clock::now()<deadline)continue;
   Error(ETIMEDOUT);return false;
  }
  if(n<=0){Error(n<0?errno:EIO);return false;}
  bytes+=n;size-=size_t(n);dump_offset+=size_t(n);
 }
 return true;
}
template<class T> bool DumpRing(Ring<T>& ring,uint64_t kind) {
 dump_ring=kind;
 uint64_t header[]={kind,sizeof(T),ring.next.load(),ring.dropped.load()};
 if(!Write(header,sizeof(header)))return false;
 T row{};uint64_t busy=0;
 for(size_t i=0;i<Capacity;++i) {
  if(!ring.Read(i,row)){++busy;continue;} if(!row.serial)continue;
  uint64_t tag[]={kind,sizeof(T)};
  if(!Write(tag,sizeof(tag)) || !Write(&row,sizeof(row)))return false;
 }
 uint64_t footer[]={kind|0x80000000,0,busy,ring.dropped.load()};
 const bool ok=Write(footer,sizeof(footer));
 if(busy)Error(EBUSY); // Missing rows must never be certified complete.
 return ok;
}
inline void Start(const char* path) {
 fd=::open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
 char status[1024];auto n=std::snprintf(status,sizeof(status),"%s.status",path);
 if(n>0 && size_t(n)<sizeof(status))status_fd=::open(status,O_WRONLY|O_CREAT|O_APPEND,0666);
}
inline bool Persist(const char* state,int error,uint64_t offset,uint64_t ring,
                    const char* reason="device_lost",const char* phase="fatal") {
 char line[512];auto n=std::snprintf(line,sizeof(line),
 "116 fatal state=%s owner=%llu errno=%d offset=%llu ring=%llu busy=%llu reason=%.96s phase=%.48s\n",state,
 (unsigned long long)dump_owner.load(),error,(unsigned long long)offset,
 (unsigned long long)ring,(unsigned long long)dump_busy.load(),reason,phase);
 // Independent preopened descriptor survives failure of the binary output.
 bool ok=Journal115::Write(status_fd,line,size_t(n));
 int status_error=ok?0:(status_fd<0?EBADF:errno);
 if(status_fd>=0 && ::fsync(status_fd)!=0) {
  status_error=errno;++Journal115::io_errors;ok=false;
 }
 if(!ok) {
  // Do not report completion if the independent status channel failed.
  n=std::snprintf(line,sizeof(line),"116 fatal state=status_error errno=%d offset=%llu ring=%llu original=%s reason=%.96s phase=%.48s\n",
   status_error,(unsigned long long)offset,(unsigned long long)ring,state,reason,phase);
  Journal115::Write(Journal115::fatal_fd,line,size_t(n));
  if(Journal115::fatal_fd>=0 && ::fsync(Journal115::fatal_fd)!=0)++Journal115::io_errors;
 }
 return ok;
}
template<class Diagnostics> DumpResult Dump(const char* hook,Diagnostics diagnostics,bool recoverable=false) {
 const auto wait_deadline=std::chrono::steady_clock::now()+FatalWait;
 retry:
 const char* phase=recoverable?"before_recovery":"before_exit";
 auto expected=DumpState::Idle;
 if(!dump_state.compare_exchange_strong(expected,DumpState::Writing,std::memory_order_acq_rel)) {
  ++dump_busy;
  if(dump_owner.load(std::memory_order_acquire)==reinterpret_cast<uintptr_t>(&owner_token)) {
   Persist("reentrant",EDEADLK,0,0,hook,phase);return DumpResult::Reentrant;
  }
  const auto deadline=wait_deadline;
  while((expected=dump_state.load(std::memory_order_acquire))==DumpState::Writing) {
   if(std::chrono::steady_clock::now()>=deadline) {
    Persist("wait_timeout",ETIMEDOUT,0,0,hook,phase);return DumpResult::Timeout;
   }
   std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  if(expected==DumpState::Idle)goto retry;
  Persist("joined",expected==DumpState::Error?EIO:0,0,0,hook,phase);
  return expected==DumpState::Complete?DumpResult::Complete:DumpResult::Error;
 }
 dump_owner.store(reinterpret_cast<uintptr_t>(&owner_token),std::memory_order_release);
 dump_errno=0;dump_offset=0;dump_ring=0;
 const auto errors=Journal115::io_errors.load();
 if(!Persist("writing",0,0,0,hook,phase))Error(EIO);
 // Reserve failures are recoverable; never poison VA or freeze GPU telemetry.
 if(!recoverable){VA1354::lost=true;VA1354::Dump(hook);}
 char line[384];auto n=std::snprintf(line,sizeof(line),"116 dump hook=%s ms=%llu misses=%llu busy=%llu dispatch_bytes=%zu event_bytes=%zu cpu_ns=%llu command_bytes=%zu observation_bytes=%zu\n",hook,
 (unsigned long long)Journal115::Millis(),(unsigned long long)registry_misses.load(),(unsigned long long)dump_busy.load(),sizeof(Dispatch),sizeof(Event),(unsigned long long)ClockNs(),sizeof(CommandRow),sizeof(Observation));
 if(n<0 || size_t(n)>=sizeof(line))Error(EOVERFLOW);
 else if(Write(line,size_t(n)) && DumpRing(dispatches,1) && DumpRing(events,2) && DumpRing(commands,3))DumpRing(observations,4);
 if(fd>=0 && ::fsync(fd)!=0)Error(errno);
 Journal115::Record(Journal115::fatal_fd,hook);
 diagnostics();
 if(Journal115::fatal_fd>=0 && ::fsync(Journal115::fatal_fd)!=0)Error(errno);
 if(Journal115::io_errors.load()!=errors && !dump_errno)Error(EIO);
 if(!Persist(dump_errno?"error":"complete",dump_errno,dump_offset,dump_ring,hook,phase))Error(EIO);
 const auto result=dump_errno?DumpResult::Error:DumpResult::Complete;
 if(recoverable)dump_owner.store(0,std::memory_order_release);
 dump_state.store(recoverable?DumpState::Idle:(dump_errno?DumpState::Error:DumpState::Complete),std::memory_order_release);
 return result;
}
inline DumpResult Dump(const char* hook) {return Dump(hook,[]{});}
}
