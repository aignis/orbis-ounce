/* SPDX-License-Identifier: MIT
 * T626: bounded UE3 coalesced reader/serializer. No guest code or disk writes.
 * The original profile must be Orbis 1080p; only three values in the ordinary
 * DynamicResolution section change. FString lengths are serialized, not padded.
 */
#ifndef LIFT_RESOLUTION_CONFIG_H
#define LIFT_RESOLUTION_CONFIG_H
#include <stdint.h>
#include <stddef.h>
#define LIFT_RESOLUTION_MAX (1024u * 1024u)
typedef struct { const uint8_t *p; size_t bytes; int wide; } ResolutionString;
typedef struct { const uint8_t *src; size_t size, pos; uint8_t *dst; size_t cap, out, marker, marker_out; } ResolutionCodec;
static int resolution_copy(ResolutionCodec *c, const uint8_t *p, size_t n) {
    if (n > c->cap - c->out) return 0;
    uintptr_t src=(uintptr_t)c->src, at=(uintptr_t)p;
    if(at>=src && at-src<=c->size && c->marker>=at-src && c->marker-(at-src)<n)
        c->marker_out=c->out+c->marker-(at-src);
    for (size_t i=0;i<n;i++) c->dst[c->out+i]=p[i];
    c->out+=n; return 1;
}
static int resolution_count(ResolutionCodec *c, uint32_t *v, uint32_t max) {
    if (c->size-c->pos<4) return 0;
    const uint8_t *p=c->src+c->pos;
    *v=(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
    c->pos+=4;
    return *v<=max && resolution_copy(c,p,4);
}
static int resolution_string(ResolutionCodec *c, ResolutionString *s) {
    if(c->size-c->pos<4)return 0;
    const uint8_t *p=c->src+c->pos;
    uint32_t u=(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
    s->wide=(u>>31)!=0;
    uint32_t units=s->wide?0u-u:u;
    if(units> LIFT_RESOLUTION_MAX/2)return 0;
    s->bytes=(size_t)units*(s->wide?2u:1u);
    c->pos+=4;
    if(s->bytes>c->size-c->pos)return 0;
    s->p=c->src+c->pos;c->pos+=s->bytes;
    if(units) {
        unsigned step=s->wide?2:1;
        for(size_t i=0;i<s->bytes;i+=step) {
            int zero=s->p[i]==0 && (!s->wide || s->p[i+1]==0);
            if(zero!=(i+step==s->bytes))return 0;
        }
    }
    return 1;
}
static int resolution_equal(ResolutionString s,const char *a) {
    size_t n=0;while(a[n])n++;
    unsigned step=s.wide?2:1;
    if(s.bytes!=(n+1)*step)return 0;
    for(size_t i=0;i<n;i++)if(s.p[i*step]!=(uint8_t)a[i] || (s.wide && s.p[i*step+1]))return 0;
    return 1;
}
static int g_one_frame_thread_lag_ini = -1;
static int resolution_equal_ci(ResolutionString s,const char *a) {
    size_t n=0;while(a[n])n++;
    unsigned step=s.wide?2:1;
    if(s.bytes!=(n+1)*step)return 0;
    for(size_t i=0;i<n;i++) {
        uint8_t sc=s.p[i*step], ac=(uint8_t)a[i];
        if(sc>='A'&&sc<='Z')sc+=32;
        if(ac>='A'&&ac<='Z')ac+=32;
        if(sc!=ac || (s.wide && s.p[i*step+1]))return 0;
    }
    return 1;
}
static int resolution_one_frame_thread_lag_ini(void) {
    return __atomic_load_n(&g_one_frame_thread_lag_ini,__ATOMIC_ACQUIRE);
}
static int resolution_emit_string(ResolutionCodec *c,ResolutionString s,const char *replacement) {
    if(!replacement)return resolution_copy(c,s.p-4,s.bytes+4);
    size_t n=0;while(replacement[n])n++;
    uint32_t units=(uint32_t)n+1, encoded=s.wide?0u-units:units;
    uint8_t len[4]={(uint8_t)encoded,(uint8_t)(encoded>>8),(uint8_t)(encoded>>16),(uint8_t)(encoded>>24)};
    if(!resolution_copy(c,len,4))return 0;
    for(size_t i=0;i<=n;i++) {
        uint8_t ch[2]={(uint8_t)replacement[i],0};
        if(!resolution_copy(c,ch,s.wide?2:1))return 0;
    }
    return 1;
}
/* Returns 1 only after the entire archive and the expected unique profile pass.
 * On failure the caller MUST discard output (out_size is always zero). */
static int resolution_rewrite(const uint8_t *src,size_t size,uint8_t *dst,size_t cap,size_t *out_size,size_t *marker) {
    *out_size=0;
    if(!src || !dst || size>LIFT_RESOLUTION_MAX)return 0;
    ResolutionCodec c={src,size,0,dst,cap,0,marker?*marker:(size_t)-1,(size_t)-1};
    uint32_t nf,ns,np;unsigned engine=0,system=0,dynamic=0,seen=0;
    int lag_ini=-1;
    if(!resolution_count(&c,&nf,17) || nf!=17)return 0;
    for(uint32_t f=0;f<nf;f++) {
        ResolutionString file;
        if(!resolution_string(&c,&file) || !resolution_emit_string(&c,file,0) || !resolution_count(&c,&ns,4096))return 0;
        int target=resolution_equal(file,"..\\..\\BIOGame\\Config\\Orbis-BIOEngine.ini");
        if(target && ++engine!=1)return 0;
        for(uint32_t s=0;s<ns;s++) {
            ResolutionString section;
            if(!resolution_string(&c,&section) || !resolution_emit_string(&c,section,0) || !resolution_count(&c,&np,65536))return 0;
            int sys=target && resolution_equal(section,"SystemSettings");
            int dyn=target && resolution_equal(section,"DynamicResolution");
            if((sys && ++system!=1) || (dyn && ++dynamic!=1))return 0;
            for(uint32_t k=0;k<np;k++) {
                ResolutionString key,value;const char *replace=0,*expected=0;unsigned bit=0;
                if(!resolution_string(&c,&key) || !resolution_emit_string(&c,key,0) || !resolution_string(&c,&value))return 0;
                if(sys && resolution_equal(key,"OneFrameThreadLag")) {
                    if(resolution_equal_ci(value,"TRUE") || resolution_equal(value,"1")) lag_ini=1;
                    else if(resolution_equal_ci(value,"FALSE") || resolution_equal(value,"0")) lag_ini=0;
                    else lag_ini=-1;
                }
                if(sys && resolution_equal(key,"ResX")){bit=1;expected="1920";}
                if(sys && resolution_equal(key,"ResY")){bit=2;expected="1080";}
                if(sys && resolution_equal(key,"ScreenPercentage")){bit=4;expected="100.000000";}
                if(dyn && resolution_equal(key,"Enabled")){bit=8;expected="TRUE";replace="TRUE";}
                if(dyn && resolution_equal(key,"UseFixedScale")){bit=16;expected="FALSE";replace="TRUE";}
                if(dyn && resolution_equal(key,"FixedScreenPercentage")){bit=32;expected="66.66";replace="66.67";}
                if(bit){if((seen&bit) || !resolution_equal(value,expected))return 0;seen|=bit;}
                if(!resolution_emit_string(&c,value,replace))return 0;
            }
        }
    }
    if(c.pos!=size || engine!=1 || system!=1 || dynamic!=1 || seen!=63)return 0;
    __atomic_store_n(&g_one_frame_thread_lag_ini,lag_ini,__ATOMIC_RELEASE);
    *out_size=c.out;if(marker)*marker=c.marker_out;return 1;
}
#endif
