#ifndef LIFT_FIXED720_DECODE_H
#define LIFT_FIXED720_DECODE_H
#include "lift_fixed720.h"
/* UINT64_MAX means unreadable; values are raw bits, never guessed defaults.
 * v[0..2]=Enabled/UseFixedScale/percentage; v3=RAX getter return;
 * v4..6=reader object fields; v7=option; v8=RBX proposed Enabled;
 * v9=global outer gate; v10=view flag; v11=R15 gate;
 * v12=R12 width; v13=stack height; v14=RCX output width; v15=RBP.
 * Site identifies before/after and actual bypass branch, including outer gate.
 * Correlation uses thread+sequence+site, not adjacent events across threads.
 */
static uint64_t fixed720_read(const unsigned char *g,uint64_t size,uint64_t at,unsigned n) {
 uint64_t v=0;if(!g||at>size||n>size-at)return UINT64_MAX;
 memcpy(&v,g+at,n);return v;
}
static uint64_t fixed720_field(const unsigned char *g,uint64_t size,uint64_t base,uint64_t off,unsigned n) {
 if(base>size||off>size-base)return UINT64_MAX;
 return fixed720_read(g,size,base+off,n);
}
static Fixed720Event fixed720_decode(uint64_t site,const uint64_t *f,
 const unsigned char *g,uint64_t size,uint64_t us,uint64_t thread) {
 Fixed720Event e={0};e.site=site;e.us=us;e.thread=thread;
 e.v[0]=fixed720_read(g,size,0x2770330,4);e.v[1]=fixed720_read(g,size,0x2770324,4);
 e.v[2]=fixed720_read(g,size,0x2770328,4);e.v[3]=f[19];
 for(unsigned i=0;i<3;i++)e.v[4+i]=fixed720_field(g,size,f[20],(i==2?0x590:0x584+4*i),4);
 e.v[7]=fixed720_field(g,size,(site==0x179aa44?f[24]:f[14]),0x264,4);e.v[8]=f[20];
 e.v[9]=fixed720_read(g,size,0x27569a0,8);
 uint64_t view=fixed720_read(g,size,f[25]-0x218,8);
 e.v[10]=view==UINT64_MAX?UINT64_MAX:fixed720_field(g,size,view,0x20,1);
 e.v[11]=f[15];e.v[12]=site==0xe47c15?f[21]:f[12];e.v[13]=fixed720_read(g,size,f[25]-0x140,4);
 e.v[14]=f[21];e.v[15]=f[25];return e;
}
#endif
