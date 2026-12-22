// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "lift_renderer_settings.h"

namespace T3312 {
struct Observed {uint32_t pass_width{},pass_height{},pass_origin{},output_width{},output_height{};uint64_t pass_ns{},output_ns{};};
template<class Diag,class Runtime,class Observe>
int Read(LiftRendererSettings* out,uint64_t now,Diag diag,Runtime runtime,Observe observe){
 if(!out||out->size!=sizeof(*out)||out->version!=1)return 0;
 LiftRendererSettings s{};s.size=sizeof(s);s.version=1;s.sampled_ns=now;
 LiftRendererDiagSettings a{},b{};bool da=diag(&a);
 LiftRendererRuntimeSettings ra{},rb{};ra.size=rb.size=sizeof(ra);ra.version=rb.version=1;
 bool r1=runtime(&ra);auto p=observe();bool r2=runtime(&rb);bool db=diag(&b);
 bool runtime_ok=r1&&r2&&ra.size==sizeof(ra)&&rb.size==sizeof(rb)&&ra.version==1&&rb.version==1&&ra.revision&&rb.revision;
 if(da&&db){s.diag=b;if(a.revision==b.revision)s.flags|=LRS_COHERENT;else s.flags|=LRS_CHANGED;}
 if(runtime_ok){s.runtime=rb;s.flags|=LRS_RUNTIME_AVAILABLE;
  if(ra.revision!=rb.revision||ra.request_ns!=rb.request_ns||ra.valid!=rb.valid||ra.diagnostic!=rb.diagnostic||ra.fps_requested!=rb.fps_requested||ra.fps_effective!=rb.fps_effective||ra.hud!=rb.hud||ra.requested_width!=rb.requested_width||ra.requested_height!=rb.requested_height||ra.boot_height!=rb.boot_height||ra.config_status!=rb.config_status){s.flags|=LRS_CHANGED;s.flags&=~LRS_COHERENT;}
 }else if(r1||r2){s.flags|=LRS_CHANGED;s.flags&=~LRS_COHERENT;}
 // Preserve cached values and timestamps even when stale; flags define validity.
 s.pass_width=p.pass_width;s.pass_height=p.pass_height;s.pass_origin=p.pass_origin;s.pass_ns=p.pass_ns;
 s.output_width=p.output_width;s.output_height=p.output_height;s.output_ns=p.output_ns;
 if(p.pass_ns&&now>=p.pass_ns&&now-p.pass_ns<=15000000000ull&&p.pass_width&&p.pass_height)s.flags|=LRS_PASS_VALID;
 if(p.output_ns&&now>=p.output_ns&&now-p.output_ns<=3000000000ull&&p.output_width&&p.output_height)s.flags|=LRS_OUTPUT_VALID;
 if(runtime_ok&&(rb.valid&LRS_RESOLUTION)&&rb.requested_height){
  s.dimension_state=LRS_PENDING;
  if((s.flags&LRS_PASS_VALID)&&(rb.valid&LRS_REQUEST_TIME)&&p.pass_ns>=rb.request_ns)
   s.dimension_state=p.pass_height==rb.requested_height&&(!rb.requested_width||p.pass_width==rb.requested_width)?LRS_OBSERVED_MATCH:LRS_OBSERVED_OTHER;
 }
 if(s.flags&LRS_CHANGED)s.dimension_state=LRS_UNKNOWN;
 *out=s;return 1;
}
}
