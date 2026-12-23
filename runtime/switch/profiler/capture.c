#include "capture.h"
#include <string.h>
#include <limits.h>
_Static_assert(sizeof(PfSample)==72,"wire ABI");
_Static_assert(sizeof(PcMeta)==18*8,"metadata ABI");
int pc_configure(PfCapture*c,int on,uint64_t delay,uint64_t duration){
 if(c->frozen || (on!=0&&on!=1) || duration<30*PF_SECOND || duration>3600*PF_SECOND || delay>3600*PF_SECOND)return -1;
 if(pf_configure(on))return -1;
 memset(c,0,sizeof(*c));c->frozen=1;
 c->meta=(PcMeta){.magic=0x32314650,.version=2,.record_size=72,.depth=PF_DEPTH,.capacity=PF_RECORDS,.hz=PF_HZ,.start_ns=delay,.duration_ns=duration,.state=on?PC_ARMED:PC_OFF};return 0;
}
int pc_bind(PfCapture*c,uint64_t owner,uint64_t ns){
 if(!c->frozen || !owner || c->meta.owner || UINT64_MAX-ns<c->meta.start_ns || UINT64_MAX-ns-c->meta.start_ns<c->meta.duration_ns)return -1;
 c->meta.owner=owner;c->meta.guest_ns=ns;c->meta.start_ns+=ns;c->next=c->meta.start_ns;return 0;
}
void pc_finish(PfCapture*c,uint64_t now,unsigned reason){
 if(c->finished || c->meta.state==PC_OFF)return;
 c->finished=1;c->meta.end_ns=now;c->meta.reason=reason;
 const PfSample*s;c->meta.count=pf_records(&s);c->meta.lost=pf_lost();
 c->meta.state=reason==PC_IO||reason==PC_START?PC_FAILED:reason||c->meta.lost?PC_PARTIAL:PC_COMPLETE;
 if(c->meta.lost&&!reason)c->meta.reason=PC_LIMIT;
}
void pc_tick(PfCapture*c,uint64_t now){
 if(c->finished || c->meta.state==PC_OFF || !c->meta.owner || now<c->next)return;
 if(now>=c->meta.start_ns+c->meta.duration_ns){pc_finish(c,now,PC_NORMAL);return;}
 if(!c->meta.actual_start_ns)c->meta.actual_start_ns=now;
 c->meta.state=PC_RUNNING;
 uint64_t skipped=(now-c->next)/PF_NS;c->meta.missed+=skipped;c->next+=(skipped+1)*PF_NS;
 pf_sample_thread(now,c->meta.owner);c->meta.ticks++;
}
int pc_drain(PfCapture*c,PcSink sink,void*ctx){
 const PfSample*s;size_t n=pf_records(&s);
 while(c->persisted<n){size_t count=n-c->persisted;if(count>64)count=64;
  /* Framing permits recovery of whole records after an interrupted write.
   * A block is committed only with its trailing marker. No retry after error. */
  uint64_t h[]={0x424b4650,c->persisted,count,72};uint64_t end=0x454e4650;
  if(!sink(h,sizeof h,ctx)||!sink(s+c->persisted,count*sizeof(*s),ctx)||!sink(&end,sizeof end,ctx))return 0;
  c->persisted+=count;
 }
 return 1;
}
int pc_seal(PfCapture*c,PcSink sink,void*ctx){
 if(!c->finished)return 0;
 if(!pc_drain(c,sink,ctx)){c->meta.state=PC_FAILED;c->meta.reason=PC_IO;return 0;}
 if(!sink(&c->meta,sizeof(c->meta),ctx)){c->meta.state=PC_FAILED;c->meta.reason=PC_IO;return 0;}
 return 1;
}
