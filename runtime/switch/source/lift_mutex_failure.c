/* Error-only SVC observer. Link with --wrap=svcArbitrateLock.
 * T4051: libnx stores the owner tag in the single _LOCK_T word (bits 0..29; bit 30
 * is libnx's contention flag). A worker can die while still owning a LiftMutex and
 * its KThread handle is closed afterwards, so the next contender passes that dead
 * handle as wait_tag and svcArbitrateLock returns KernelError_InvalidHandle (0xE401);
 * mutexLock then svcBreaks. On exactly that result we do in user space what libnx's
 * uncontended fast path does (mutex.c): CAS the word to requester|bit30 and return
 * success, then emit mutex_recovered. Re-arbitrating through the SVC with wait_tag 0
 * is wrong: the kernel does not acquire on tag 0, it reports a bad owner again.
 * If another contender wins that CAS first, we re-read the published tag and retry
 * the SVC with it, up to four rounds.
 * The retained snapshot names the slot/handle that lift_mutex_watch_* last saw
 * acquiring the mutex. Any other failure keeps the old first-failure retention and
 * lets libnx abort. Frame-pointer trace is bounded and may be incomplete for
 * frameless callers. */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#ifdef LIFT_MUTEX_DIAG_TEST
#include "switch_stub.h"
#else
#include <switch.h>
#endif
extern Result __real_svcArbitrateLock(Handle,u32*,Handle);
extern void lift_terminal_values(const char*,uint64_t,uint64_t,uint64_t,uint64_t);
extern int me1_current_slot(void) __attribute__((weak));
/* T4065: the opt-in host wait graph records the native tid owning a mutex.
 * Switch builds do not compile it, so the reference is weak there and the
 * retained watch entry (slot + KThread handle) names the dead owner instead. */
extern uint64_t lift_wg_owner(const void*) __attribute__((weak));
#define LIFT_MUTEX_INVALID_HANDLE 0xE401u
#define LIFT_MUTEX_CONTENTION 0x40000000u
#define LIFT_MUTEX_TAG_MASK 0x3FFFFFFFu
#define LIFT_MUTEX_WATCH_MAX 4
#define LIFT_MUTEX_RECOVERED_REPORTS 8
static unsigned reporting; /* First unrecovered failure only: also prevents sink recursion. */
/* Retained even if the terminal sink fails/reenters. Read from a crash dump. */
volatile struct {
 uint64_t sequence,mutex,caller,tid,fp[12],lr[12];
 uint32_t result,owner,requester,state,state_valid,frames,stop;
 /* T4051: last successful stale-owner recovery. */
 uint32_t recovered,recovered_slot,recovered_owner,recovered_requester;
 uint64_t recovered_mutex;
 /* T4065: who the failing lock names as owner. */
 uint64_t wg_owner;
 uint32_t holder,holder_slot;
} lift_mutex_failure;
/* Last holder seen by the sema_lock acquire/release hooks; the holder updates it
 * while it owns the mutex, so entries for the same address never race. */
static struct { const void *mutex; int slot; uint32_t handle,valid; } lift_mutex_watch[LIFT_MUTEX_WATCH_MAX];
static uint32_t lift_mutex_recoveries;
static int readable(uintptr_t p,size_t n){
 MemoryInfo m;u32 page;
 if(!p || p+n<p || R_FAILED(svcQueryMemory(&m,&page,p)))return 0;
 return (m.perm&Perm_R) && p>=m.addr && p-m.addr<=m.size && n<=m.size-(p-m.addr);
}
static const void *watch_mutex(unsigned i){ return __atomic_load_n(&lift_mutex_watch[i].mutex,__ATOMIC_ACQUIRE); }
static unsigned watch_slot(const void *mutex){
 for(unsigned i=0;i<LIFT_MUTEX_WATCH_MAX;i++)if(watch_mutex(i)==mutex)return i;
 for(unsigned i=0;i<LIFT_MUTEX_WATCH_MAX;i++){
  const void *empty=NULL;
  if(!watch_mutex(i) && __atomic_compare_exchange_n(&lift_mutex_watch[i].mutex,&empty,mutex,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return i;
 }
 return LIFT_MUTEX_WATCH_MAX;
}
/* Called by the owner right after it acquired the mutex. */
void lift_mutex_watch_acquire(const void *mutex,int slot,uint32_t handle){
 unsigned i=watch_slot(mutex);if(i==LIFT_MUTEX_WATCH_MAX)return;
 __atomic_store_n(&lift_mutex_watch[i].slot,slot,__ATOMIC_RELAXED);
 __atomic_store_n(&lift_mutex_watch[i].handle,handle,__ATOMIC_RELAXED);
 __atomic_store_n(&lift_mutex_watch[i].valid,1u,__ATOMIC_RELEASE);
}
/* Called by the owner right before it releases the mutex. */
void lift_mutex_watch_release(const void *mutex,uint32_t handle){
 unsigned i=watch_slot(mutex);if(i==LIFT_MUTEX_WATCH_MAX)return;
 if(__atomic_load_n(&lift_mutex_watch[i].valid,__ATOMIC_ACQUIRE) &&
    __atomic_load_n(&lift_mutex_watch[i].handle,__ATOMIC_RELAXED)==handle)
  __atomic_store_n(&lift_mutex_watch[i].valid,0u,__ATOMIC_RELEASE);
}
static int watch_holder(const void *mutex,uint32_t *handle){
 unsigned i=watch_slot(mutex);if(i==LIFT_MUTEX_WATCH_MAX)return -1;
 if(!__atomic_load_n(&lift_mutex_watch[i].valid,__ATOMIC_ACQUIRE))return -1;
 *handle=__atomic_load_n(&lift_mutex_watch[i].handle,__ATOMIC_RELAXED);
 return __atomic_load_n(&lift_mutex_watch[i].slot,__ATOMIC_RELAXED);
}
static void report_recovered(const void *mutex,Handle owner,Handle requester){
 uint32_t stale_owner=0;int slot=watch_holder(mutex,&stale_owner);
 if(stale_owner!=owner)slot=-1; /* Holder already changed hands: only the raw handle is certain. */
 uint32_t n=__atomic_add_fetch(&lift_mutex_recoveries,1,__ATOMIC_RELAXED);
 lift_mutex_failure.recovered=n;
 lift_mutex_failure.recovered_slot=(uint32_t)slot;
 lift_mutex_failure.recovered_owner=owner;
 lift_mutex_failure.recovered_requester=requester;
 lift_mutex_failure.recovered_mutex=(uintptr_t)mutex;
 if(n<=LIFT_MUTEX_RECOVERED_REPORTS)
  lift_terminal_values("mutex_recovered",slot<0?UINT32_MAX:(uint32_t)slot,owner,requester,(uintptr_t)mutex);
}
__attribute__((noinline)) Result __wrap_svcArbitrateLock(Handle owner,u32 *mutex,Handle requester){
 Result rc=__real_svcArbitrateLock(owner,mutex,requester);
 if(R_SUCCEEDED(rc))return rc;
 if(mutex && rc==LIFT_MUTEX_INVALID_HANDLE && owner){
  int saved=errno;
  /* T4059: two contenders can arbitrate on the same dead tag. Repeat a few times:
   * steal the exact stale word with libnx's fast-path store (requester tag plus the
   * existing contention bit, so a queued waiter is still handed off by the next
   * mutexUnlock); if another thread won that CAS first, re-read the published tag
   * and arbitrate again through the SVC with it. Give up after four rounds. */
  for(unsigned attempt=0;attempt<4 && rc==LIFT_MUTEX_INVALID_HANDLE;attempt++){
   u32 word=__atomic_load_n(mutex,__ATOMIC_ACQUIRE);
   u32 current=word&LIFT_MUTEX_TAG_MASK;
   if(current==0 || current==(u32)owner){
    u32 desired=(u32)requester|(word&LIFT_MUTEX_CONTENTION);
    if(__atomic_compare_exchange_n(mutex,&word,desired,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){
     if(current)report_recovered(mutex,owner,requester);
     errno=saved;return 0;
    }
    continue; /* another thread recovered or released first: re-read the word */
   }
   rc=__real_svcArbitrateLock(current,mutex,requester);
   if(R_SUCCEEDED(rc)){errno=saved;return rc;}
  }
  errno=saved;
 }
 if(__atomic_exchange_n(&reporting,1,__ATOMIC_ACQ_REL))return rc;
 /* Reporting block: only the first unrecovered failure is retained/reported. */
 int saved=errno;
 /* No mutex/heap/stdio needed to retain the original failure. */
 lift_mutex_failure.sequence++;
 lift_mutex_failure.result=rc;lift_mutex_failure.owner=owner;
 lift_mutex_failure.requester=requester;lift_mutex_failure.mutex=(uintptr_t)mutex;
 lift_mutex_failure.caller=(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0));
 u64 tid=0;svcGetThreadId(&tid,CUR_THREAD_HANDLE);lift_mutex_failure.tid=tid;
 lift_mutex_failure.state_valid=readable((uintptr_t)mutex,sizeof(*mutex));
 lift_mutex_failure.state=lift_mutex_failure.state_valid?__atomic_load_n(mutex,__ATOMIC_RELAXED):0;
 uintptr_t *fp=__builtin_frame_address(0);unsigned n=0,stop=0;
 while(n<12){
  uintptr_t a=(uintptr_t)fp;
  if((a&15) || !readable(a,2*sizeof(*fp))){stop=1;break;}
  uintptr_t next=fp[0],lr=fp[1];lift_mutex_failure.fp[n]=a;lift_mutex_failure.lr[n++]=lr;
  if(next<=a || next-a>1024*1024){stop=2;break;}fp=(uintptr_t*)next;
 }
 lift_mutex_failure.frames=n;lift_mutex_failure.stop=stop;
 /* T4067: name the owner the lock still carries, computed inside the reporting
  * block right before its sink event. lift_wg_owner (host wait graph) gives its
  * native tid; the T4051 watch record gives slot + KThread handle on Switch,
  * where the wait graph is not compiled. */
 u32 holder_handle=0;int holder_slot=watch_holder(mutex,&holder_handle);
 uint64_t wg_owner=lift_wg_owner?lift_wg_owner(mutex):0;
 lift_mutex_failure.wg_owner=wg_owner;
 lift_mutex_failure.holder=holder_handle;
 lift_mutex_failure.holder_slot=holder_slot<0?UINT32_MAX:(uint32_t)holder_slot;
 svcOutputDebugString("ME1 mutex arbitration failed; retained lift_mutex_failure",56);
 lift_terminal_values("mutex_failure",rc,(uintptr_t)mutex,owner,requester);
 lift_terminal_values("mutex_state",lift_mutex_failure.state,lift_mutex_failure.state_valid,tid,lift_mutex_failure.caller);
 lift_terminal_values("mutex_wg_owner",wg_owner,lift_mutex_failure.holder_slot,holder_handle,(uintptr_t)mutex);
 for(unsigned i=0;i<n;i++)lift_terminal_values("mutex_frame",i,lift_mutex_failure.fp[i],lift_mutex_failure.lr[i],0);
 lift_terminal_values("mutex_trace_end",n,stop,12,0);
 errno=saved;return rc; /* mutexLock still performs its original svcBreak. */
}
