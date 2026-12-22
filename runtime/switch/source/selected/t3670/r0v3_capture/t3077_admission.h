// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "t2736_hooks.h"
#include "lift_videocore_abi.h"
#include <atomic>
#include <vector>
#include <cstdio>
#include <cstring>
namespace T3077 {
inline constexpr unsigned Session=30771,Admission=30772;
inline std::atomic<uint64_t> ids{},frame{1},asc{},external{};
inline std::atomic<bool> armed{};
inline void External(bool compute){(compute?asc:external).fetch_add(1);}
inline void Frame(){frame.fetch_add(1);}
inline void Scene(const void* p,size_t n){
 armed=false;if(!T2736::On())return;
 if(n>4096 || (n&&!p)){T2736::Fail(5);return;}
 T2736::Emit(Session,nullptr,nullptr,nullptr,0,nullptr,0,0,0,0,p,n);
 ids=0;armed=true; // Missing/invalid witness is retained; reader refuses eligibility.
 std::fprintf(stderr,"T3077 admission capture scene_bytes=%zu frame=%llu (witness validated offline)\n",n,(unsigned long long)frame.load());
}
inline void SceneFile(const char* path){
 unsigned char bytes[4097];size_t n=0;FILE* f=std::fopen(path,"rb");
 if(f){n=std::fread(bytes,1,sizeof bytes,f);if(std::ferror(f))n=sizeof bytes;std::fclose(f);}
 Scene(bytes,n);
}
inline void Put(std::vector<unsigned char>& b,size_t at,uint64_t v){for(unsigned i=0;i<8;i++)b[at+i]=v>>(8*i);}
// Pure inline markers only; anything else has unknown guest-read/write dependencies.
inline bool Inline(const LiftVcSpan& s){
 size_t i=0;while(i<s.dwords){uint32_t h=s.words[i];if(h>>30==2){++i;continue;}
  if(h>>30!=3 || ((h>>8)&255)!=0x10)return false;
  size_t c=(h>>16)&0x3fff,n=c+2;if(n>s.dwords-i)return false;
  uint32_t tag=s.words[i+1];if(tag==0x68750001u){if(!c||c*2>(n-2)*4)return false;}
  else if(tag!=0x68750002u || !c)return false;i+=n;
 }return s.dwords!=0;
}
struct Record {
 std::vector<unsigned char> bytes;uint64_t id{};bool sent{};
 Record(const LiftVcSpan* d,unsigned nd,const LiftVcSpan* c,unsigned nc,size_t cap=65536) noexcept {
  if(!armed.load()||!T2736::On())return;
  try {
   id=ids.fetch_add(1)+1;uint64_t total=0,copied=0,flags=0,ce=0;
   // Descriptor list never truncated; payload cap is explicit, never silent.
   const size_t base=96+48*(size_t(nd)+nc);bytes.resize(base);
   for(unsigned k=0;k<nd+nc;++k){const auto& s=k<nd?d[k]:c[k-nd];uint64_t n=uint64_t(s.dwords)*4;
    total+=n;if(k>=nd&&n)ce=1;if(n&&!Inline(s))flags|=2;
    const size_t take=size_t(n<cap-copied?n:cap-copied),off=bytes.size();bytes.resize(off+take);
    if(take)std::memcpy(bytes.data()+off,s.words,take);size_t pos=96+48*k;
    uint64_t row[]={k<nd?0ull:1ull,k<nd?k:k-nd,s.guest_addr,n,take,off};
    for(unsigned j=0;j<6;j++)Put(bytes,pos+8*j,row[j]);copied+=take;
   }
   if(copied!=total)flags|=1;const auto a=asc.load(),e=external.load();if(a||e||ce)flags|=4;
   uint64_t h[]={1,id,frame.load(),nd,nc,total,copied,flags,a,e,ce,nd+nc};
   for(unsigned j=0;j<12;j++)Put(bytes,8*j,h[j]);
  }catch(...){bytes.clear();T2736::Fail(5);}
 }
 void Publish(uint64_t ticket) noexcept {if(bytes.empty()||sent)return;sent=true;T2736::Emit(Admission,nullptr,nullptr,nullptr,ticket,nullptr,0,0,0,id,bytes.data(),bytes.size());}
 ~Record(){if(!bytes.empty()&&!sent)Publish(0);} // Partial publication cannot masquerade as success.
};
}
