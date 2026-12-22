/* SPDX-License-Identifier: MIT; bounded Switch reader reused from T3117. */
#include "lift_calibration.h"
#include "lift_guest_arena.h"
#include "cal_layout.h"
#include <switch.h>
#include <string.h>
int lift_scene_read_guest(void *unused,uint64_t at,void *dst,size_t n){
 (void)unused;if(!guest || !at || at>=LIFT_GUEST_SIZE || n>LIFT_GUEST_SIZE-at)return 0;
 uintptr_t p=(uintptr_t)guest+(uintptr_t)at;if(p<(uintptr_t)guest)return 0;
 unsigned regions=0;unsigned char *out=dst;
 while(n){
  MemoryInfo mi;u32 page=0;if(++regions>4 || R_FAILED(svcQueryMemory(&mi,&page,p)) || !(mi.perm&Perm_R) || mi.addr>p || mi.size<=p-mi.addr)return 0;
  uint64_t available=mi.size-(p-mi.addr);size_t step=available<n?(size_t)available:n;
  memcpy(out,(const void*)p,step);out+=step;p+=step;n-=step;
 }
 return 1;
}

const LiftCalLayout* lift_scene_layout(void){return &cal_layout;}
int lift_scene_anchors(void){for(unsigned i=0;i<sizeof cal_anchors/sizeof cal_anchors[0];i++){unsigned char bytes[24];if(!lift_scene_read_guest(0,cal_anchors[i].pc,bytes,cal_anchors[i].n)||memcmp(bytes,cal_anchors[i].bytes,cal_anchors[i].n))return 0;}return 1;}
