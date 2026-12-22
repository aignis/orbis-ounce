/* SPDX-License-Identifier: MIT
 * ME1FRAMEv2 wire primitives. All integers little endian; no native structs on disk.
 * Header 128 bytes; event header 64 bytes followed by dependency seqs and payload.
 * SHA256 covers each BLOB and all bytes preceding END. See frame_v2_reader.h.
 */
#ifndef LIFT_FRAME_V2_H
#define LIFT_FRAME_V2_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
/* Coverage is an attestation from effective hooks, never inferred from events. */
enum { FV2_DIRECT=1, FV2_IB=2, FV2_RESOURCE=4, FV2_MEMORY=8,
 FV2_GPU=16, FV2_LIFETIME=32, FV2_INITIAL=64, FV2_ROUTES=128, FV2_ALL=255 };
enum { FV2_BLOB=1,FV2_SUBMIT,FV2_READ_VERSION,FV2_INVALIDATE,
 FV2_REGISTER,FV2_FLIP,FV2_CP_DONE,FV2_END };
static uint64_t fv2_get(const unsigned char *p,unsigned n) {
 uint64_t v=0; for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(8*i); return v;
}
static void fv2_put(unsigned char *p,uint64_t v,unsigned n) {
 for(unsigned i=0;i<n;++i)p[i]=(unsigned char)(v>>(8*i));
}
typedef struct { uint32_t s[8]; uint64_t bytes; size_t used; unsigned char b[64]; } Fv2Hash;
static uint32_t fv2_rotr(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void fv2_block(Fv2Hash *h,const unsigned char *p) {
 static const uint32_t k[64]={
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
 0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
 0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
 0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
 0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
 uint32_t w[64];for(unsigned i=0;i<16;++i)w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
 for(unsigned i=16;i<64;++i){uint32_t x=w[i-15],y=w[i-2];w[i]=w[i-16]+(fv2_rotr(x,7)^fv2_rotr(x,18)^(x>>3))+w[i-7]+(fv2_rotr(y,17)^fv2_rotr(y,19)^(y>>10));}
 uint32_t a=h->s[0],b=h->s[1],c=h->s[2],d=h->s[3],e=h->s[4],f=h->s[5],g=h->s[6],v=h->s[7];
 for(unsigned i=0;i<64;++i){uint32_t t=v+(fv2_rotr(e,6)^fv2_rotr(e,11)^fv2_rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];uint32_t u=(fv2_rotr(a,2)^fv2_rotr(a,13)^fv2_rotr(a,22))+((a&b)^(a&c)^(b&c));v=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;}
 h->s[0]+=a;h->s[1]+=b;h->s[2]+=c;h->s[3]+=d;h->s[4]+=e;h->s[5]+=f;h->s[6]+=g;h->s[7]+=v;
}
static void fv2_hash_init(Fv2Hash *h){static const uint32_t iv[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};memset(h,0,sizeof(*h));memcpy(h->s,iv,sizeof(iv));}
static void fv2_hash_add(Fv2Hash *h,const void *data,size_t n){const unsigned char *p=(const unsigned char*)data;h->bytes+=n;while(n){size_t k=64-h->used;if(k>n)k=n;memcpy(h->b+h->used,p,k);h->used+=k;p+=k;n-=k;if(h->used==64){fv2_block(h,h->b);h->used=0;}}}
static void fv2_hash_end(Fv2Hash h,unsigned char out[32]){uint64_t bits=h.bytes*8;unsigned char z[128]={0x80};size_t n=h.used<56?56-h.used:120-h.used;fv2_hash_add(&h,z,n);for(unsigned i=0;i<8;++i)z[i]=(unsigned char)(bits>>(56-8*i));fv2_hash_add(&h,z,8);for(unsigned i=0;i<32;++i)out[i]=(unsigned char)(h.s[i/4]>>(24-8*(i%4)));}
static void fv2_sha(const void *p,size_t n,unsigned char out[32]){Fv2Hash h;fv2_hash_init(&h);fv2_hash_add(&h,p,n);fv2_hash_end(h,out);}
/* Single externally synchronized producer. A sticky error leaves only .partial.
 * Caller owns writer lifetime and must close after removing observer. No backend calls.
 * Checkpoint/coverage and actual read/ticket hooks are deliberately external. */
typedef struct {FILE *f;Fv2Hash hash;uint64_t seq,blobs,submits,coverage,thread;int failed;char *partial,*final;} Fv2Writer;
static int fv2_write(Fv2Writer *w,const void *p,size_t n){if(w->failed||!w->f)return -1;if(fwrite(p,1,n,w->f)!=n){w->failed=1;return -1;}fv2_hash_add(&w->hash,p,n);return 0;}
static int fv2_open(Fv2Writer *w,const char *path,const unsigned char f4[32],const unsigned char backend[32],uint64_t coverage){
 memset(w,0,sizeof(*w));if(!path||!f4||!backend||(coverage&~(uint64_t)FV2_ALL))return -1;
 unsigned char identity=0,backend_identity=0;for(unsigned i=0;i<32;++i){identity|=f4[i];backend_identity|=backend[i];}if(!identity||!backend_identity)return -1;
 size_t n=strlen(path);w->partial=(char*)malloc(n+9);w->final=(char*)malloc(n+1);if(!w->partial||!w->final){free(w->partial);free(w->final);memset(w,0,sizeof(*w));return -1;}
 memcpy(w->final,path,n+1);memcpy(w->partial,path,n);memcpy(w->partial+n,".partial",9);
 /* Exclusive creation preserves earlier partial evidence. Publication never replaces a final. */
 FILE *old=fopen(path,"rb");if(old){fclose(old);w->failed=1;return -1;}
 w->f=fopen(w->partial,"wbx");if(!w->f){w->failed=1;return -1;}w->coverage=coverage;w->thread=1;fv2_hash_init(&w->hash);
 unsigned char h[128]={0};memcpy(h,"ME1FRAME",8);fv2_put(h+8,2,4);fv2_put(h+12,128,4);fv2_put(h+16,64,4);fv2_put(h+24,coverage,8);memcpy(h+32,f4,32);memcpy(h+64,backend,32);return fv2_write(w,h,sizeof h);
}
static int fv2_event(Fv2Writer *w,uint32_t type,uint64_t thread,uint64_t submit,uint32_t queue,uint32_t ordinal,const uint64_t *deps,uint32_t nd,const void *p,size_t n){
 if(w->failed||!w->f||!thread||type<1||type>8||nd>1024||n>0xffffffffu-64u-8u*nd||(n&&!p)||(nd&&!deps)){w->failed=1;return -1;}
 for(uint32_t i=0;i<nd;++i)if(!deps[i]||deps[i]>w->seq){w->failed=1;return -1;}
 unsigned char h[64]={0};fv2_put(h,type,4);fv2_put(h+4,64+8*nd+n,4);fv2_put(h+8,++w->seq,8);fv2_put(h+16,thread,8);fv2_put(h+24,submit,8);fv2_put(h+32,queue,4);fv2_put(h+36,ordinal,4);fv2_put(h+40,nd,4);fv2_put(h+48,n,8);
 if(fv2_write(w,h,64))return -1;for(uint32_t i=0;i<nd;++i){unsigned char d[8];fv2_put(d,deps[i],8);if(fv2_write(w,d,8))return -1;}return fv2_write(w,p,n);
}
static uint64_t fv2_blob(Fv2Writer *w,uint64_t thread,uint64_t submit,uint32_t ordinal,uint64_t va,const void *p,size_t n){
 if(!n||!p||n>0xffffffffu-144||va>UINT64_MAX-n){w->failed=1;return 0;}
 unsigned char *b=(unsigned char*)malloc(64+n);if(!b){w->failed=1;return 0;}uint64_t id=++w->blobs;fv2_put(b,id,8);fv2_put(b+8,va,8);fv2_put(b+16,n,8);fv2_put(b+24,id,8);fv2_sha(p,n,b+32);memcpy(b+64,p,n);
 uint64_t prev=w->seq;int rc=fv2_event(w,FV2_BLOB,thread,submit,0,ordinal,prev?&prev:NULL,prev?1:0,b,64+n);free(b);return rc?0:id;
}
static int fv2_close(Fv2Writer *w,int complete){
 int ok=!w->failed&&w->f;unsigned char end[80]={0};fv2_put(end,w->seq,8);fv2_put(end+8,w->blobs,8);fv2_put(end+16,w->submits,8);fv2_put(end+24,w->coverage,8);fv2_put(end+32,complete&&w->coverage==FV2_ALL,8);fv2_hash_end(w->hash,end+48);
 uint64_t prev=w->seq;if(ok&&fv2_event(w,FV2_END,w->thread,0,0,0,prev?&prev:NULL,prev?1:0,end,sizeof end))ok=0;
 if(w->f){if(fflush(w->f))ok=0;if(fclose(w->f))ok=0;w->f=NULL;}
 /* Read back the entire prefix and END before publication (checks media writes). */
 if(ok){FILE *f=fopen(w->partial,"rb");Fv2Hash h;fv2_hash_init(&h);uint64_t remain=0; /* prefix is file size minus END header/deps/payload */
  if(!f||fseek(f,0,SEEK_END))ok=0;else{long len=ftell(f);if(len<0||(uint64_t)len<144+(prev?8:0))ok=0;else remain=(uint64_t)len-144-(prev?8:0);rewind(f);}
  unsigned char b[4096],digest[32];while(ok&&remain){size_t n=remain>sizeof b?sizeof b:(size_t)remain;if(fread(b,1,n,f)!=n){ok=0;break;}fv2_hash_add(&h,b,n);remain-=n;}fv2_hash_end(h,digest);if(ok&&memcmp(digest,end+48,32))ok=0;
  if(ok){unsigned char tail[152];size_t n=144+(prev?8:0);unsigned char expected[72]={0};fv2_put(expected,FV2_END,4);fv2_put(expected+4,n,4);fv2_put(expected+8,prev+1,8);fv2_put(expected+16,w->thread,8);fv2_put(expected+40,prev?1:0,4);fv2_put(expected+48,80,8);if(prev)fv2_put(expected+64,prev,8);if(fread(tail,1,n,f)!=n||memcmp(tail,expected,n-80)||memcmp(tail+n-80,end,80))ok=0;}if(f)fclose(f);
 }
 if(ok&&complete&&w->coverage==FV2_ALL){FILE *exists=fopen(w->final,"rb");if(exists){fclose(exists);ok=0;}else if(link(w->partial,w->final))ok=0; /* atomic no-replace; unsupported filesystems fail closed */}
 else if(complete)ok=0;
 free(w->partial);free(w->final);w->partial=w->final=NULL;return ok?0:-1;
}
#endif
