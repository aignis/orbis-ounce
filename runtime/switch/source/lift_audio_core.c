/* SPDX-License-Identifier: GPL-2.0-or-later
 * 8-to-2 matrix adapted from shadPS4 src/core/libraries/audio/sdl_audio_out.cpp:402-420
 * (shadPS4 project, GPL-2.0-or-later). LFE is omitted. */
#include "lift_audio_core.h"
#include <string.h>
int lift_audio_ring_push(LiftAudioRing *r, const int16_t *samples) {
    uint32_t w=__atomic_load_n(&r->write_pos,__ATOMIC_RELAXED);
    uint32_t rd=__atomic_load_n(&r->read_pos,__ATOMIC_ACQUIRE);
    if ((uint32_t)(w-rd)>=LIFT_AUDIO_RING_SIZE) return 0;
    memcpy(r->samples[w % LIFT_AUDIO_RING_SIZE],samples,sizeof r->samples[0]);
    __atomic_store_n(&r->write_pos,w+1,__ATOMIC_RELEASE); return 1;
}
int lift_audio_ring_pop(LiftAudioRing *r,int16_t *samples) {
    uint32_t rd=__atomic_load_n(&r->read_pos,__ATOMIC_RELAXED);
    uint32_t w=__atomic_load_n(&r->write_pos,__ATOMIC_ACQUIRE);
    if (rd==w) return 0;
    memcpy(samples,r->samples[rd % LIFT_AUDIO_RING_SIZE],sizeof r->samples[0]);
    __atomic_store_n(&r->read_pos,rd+1,__ATOMIC_RELEASE); return 1;
}
uint32_t lift_audio_ring_count(const LiftAudioRing *r) { return __atomic_load_n(&r->write_pos,__ATOMIC_ACQUIRE)-__atomic_load_n(&r->read_pos,__ATOMIC_ACQUIRE); }
uint32_t lift_audio_ring_produced(const LiftAudioRing *r) {return __atomic_load_n(&r->write_pos,__ATOMIC_ACQUIRE);}
static int32_t gain(int16_t v,int32_t vol) {if(vol<0)vol=0;if(vol>32768)vol=32768;return (int32_t)(((int64_t)v*vol)/32768);}
static int16_t sat(int64_t v) {return v>32767?32767:v< -32768?-32768:(int16_t)v;}
unsigned lift_audio_channels(unsigned fmt) { return fmt==0 || fmt==3 ? 1 : fmt==1 || fmt==4 ? 2 : fmt<=7 ? 8 : 0; }
unsigned lift_audio_sample_bytes(unsigned fmt) { return fmt==3 || fmt==4 || fmt==5 || fmt==7 ? 4 : fmt<=7 ? 2 : 0; }
void lift_audio_convert(int16_t *out,const void *input,unsigned frames,unsigned fmt,const int32_t volume[8]) {
    unsigned channels=lift_audio_channels(fmt), bytes=lift_audio_sample_bytes(fmt);
    const unsigned char *in=input;
    if (!channels) return;
    for(unsigned i=0;i<frames;i++) {
        int16_t v[8]={0};
        for(unsigned c=0;c<channels;c++,in+=bytes) {
            if(bytes==2) memcpy(&v[c],in,2);
            else { float f; memcpy(&f,in,4); if (!(f==f)) f=0; if(f>=1) v[c]=32767; else if(f<=-1) v[c]=-32768; else v[c]=(int16_t)(f*32768.0f); }
        }
        int64_t l=gain(v[0],volume[0]),r=channels==1?l:gain(v[1],volume[1]);
        if(channels==8) {
            int64_t center=gain(v[2],volume[2]);
            l=(32768*l+23170*(center+gain(v[4],volume[4])+gain(v[6],volume[6])))/102278;
            r=(32768*r+23170*(center+gain(v[5],volume[5])+gain(v[7],volume[7])))/102278;
        }
        out[2*i]=sat(l);out[2*i+1]=sat(r);
    }
}
