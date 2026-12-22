/* Observational fixed-scale probes. No guest writes or producer I/O. */
#ifndef LIFT_FIXED720_H
#define LIFT_FIXED720_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
typedef struct { uint64_t us, thread, seq, site, v[16]; } Fixed720Event;
static struct {
 unsigned lock, n, transitions, bytes, truncated;
 uint64_t window, seq, seen, suppressed, lost, io_lost;
 Fixed720Event last[16], events[4];
 unsigned valid[16]; uint64_t counts[16];
} fixed720;
static const uint32_t fixed720_sites[]={0x1490e01,0x1490e29,0x1490e79,
 0xe47c15,0xe47c28,0xe47c45,0xe47c51,0xe47c9c,0xe47ca5,0xe47cb3,
 0x179aa44,0x179aa92,0x179aa98,0x16c659a,0x16c65a4};
/* Try once: concurrent producers and the writer never wait for each other. */
static void fixed720_note(Fixed720Event e) {
 if(__atomic_exchange_n(&fixed720.lock,1,__ATOMIC_ACQUIRE)) {
  __atomic_fetch_add(&fixed720.lost,1,__ATOMIC_RELAXED);return;
 }
 unsigned i;for(i=0;i<15&&fixed720_sites[i]!=e.site;i++); 
 if(i==15) {__atomic_store_n(&fixed720.lock,0,__ATOMIC_RELEASE);return;}
 e.seq=++fixed720.seq; ++fixed720.seen;++fixed720.counts[i];
 if(!fixed720.valid[i]||memcmp(e.v,fixed720.last[i].v,sizeof e.v)) {
  fixed720.last[i]=e;fixed720.valid[i]=1;
  if(fixed720.transitions<4&&fixed720.n<4) {
   fixed720.events[fixed720.n++]=e;++fixed720.transitions;
  } else ++fixed720.suppressed;
 }
 __atomic_store_n(&fixed720.lock,0,__ATOMIC_RELEASE);
}
/* Called only by the existing asynchronous sampler. At most 512 KiB including
 * summaries, transitions and loss markers. Snapshot copied before sink I/O. */
static void fixed720_drain(uint64_t us,int (*sink)(const char*,size_t)) {
 Fixed720Event events[19];unsigned n,transition_count;uint64_t counts[15];uint64_t seq,seen,suppressed,lost,io;
 if(__atomic_exchange_n(&fixed720.lock,1,__ATOMIC_ACQUIRE))return;
 if(us-fixed720.window<5000000) {__atomic_store_n(&fixed720.lock,0,__ATOMIC_RELEASE);return;}
 fixed720.window=us;n=fixed720.n;memcpy(events,fixed720.events,n*sizeof *events);
 transition_count=n;memcpy(counts,fixed720.counts,sizeof counts);
 for(unsigned i=0;i<15;i++)if(fixed720.valid[i])events[n++]=fixed720.last[i];
 fixed720.n=0;fixed720.transitions=0;seq=fixed720.seq;seen=fixed720.seen;
 suppressed=fixed720.suppressed;lost=__atomic_load_n(&fixed720.lost,__ATOMIC_RELAXED);io=fixed720.io_lost;
 __atomic_store_n(&fixed720.lock,0,__ATOMIC_RELEASE);
 char b[16384];int k=snprintf(b,sizeof b,"FIXED720 summary clock=monotonic_us us=%llu seq=%llu seen=%llu suppressed=%llu lost=%llu io_lost=%llu session_limit=524288\n",
 (unsigned long long)us,(unsigned long long)seq,(unsigned long long)seen,(unsigned long long)suppressed,(unsigned long long)lost,(unsigned long long)io);
 for(unsigned i=0;i<15;i++)k+=snprintf(b+k,sizeof b-(size_t)k,"FIXED720 site=%x count=%llu\n",fixed720_sites[i],(unsigned long long)counts[i]);
 for(unsigned i=0;i<n;i++) {
  Fixed720Event *e=&events[i];
  k+=snprintf(b+k,sizeof b-(size_t)k,"FIXED720 sample kind=%s us=%llu thread=%llu seq=%llu site=%llx values=",
   i<transition_count?"transition":"latest",(unsigned long long)e->us,(unsigned long long)e->thread,(unsigned long long)e->seq,(unsigned long long)e->site);
  for(unsigned j=0;j<16;j++)k+=snprintf(b+k,sizeof b-(size_t)k,"%s%llx",j?",":"",(unsigned long long)e->v[j]);
  b[k++]='\n';
 }
 if(fixed720.truncated)return;
 if(fixed720.bytes+(unsigned)k>524288-128) {
  const char *marker="FIXED720 truncated session_limit=524288 further_observations_unavailable\n";
  size_t len=strlen(marker);fixed720.bytes+=(unsigned)len;fixed720.truncated=1;
  if(!sink(marker,len))++fixed720.io_lost;
  return;
 }
 fixed720.bytes+=(unsigned)k;if(!sink(b,(size_t)k))++fixed720.io_lost;
}
#endif
