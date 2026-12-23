/* SPDX-License-Identifier: GPL-2.0-or-later
 * Adapter around the upstream PSF memory codec; see psf_upstream and provenance. */
#include "lift_savedata_psf.h"
#include "psf_upstream/psf.h"
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <set>
#include <new>
#include <limits>
static uint32_t le32(const uint8_t*p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
static uint16_t le16(const uint8_t*p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
/* PSF::Open assumes valid offsets and terminated strings. Validate before invoking
 * it so corrupt guest data cannot trigger upstream assertions or out-of-bounds. */
static bool valid_psf(const uint8_t*p,size_t n){
 if(!p||n<20||n>1024*1024||memcmp(p,"\0PSF",4))return false;
 auto ver=le32(p+4),key=le32(p+8),data=le32(p+12),count=le32(p+16);
 if((ver!=0x100&&ver!=0x101)||count>1024||key<20+16ull*count||key>data||data>n)return false;
 std::set<std::string> seen;size_t aggregate=0;std::vector<std::pair<size_t,size_t>> ranges;
 for(uint32_t i=0;i<count;i++){
  const auto*e=p+20+16*i;size_t k=key+le16(e),len=le32(e+4),max=le32(e+8),d=le32(e+12);
  uint16_t fmt=le16(e+2);
  if(k>=data||!memchr(p+k,0,data-k)||d>n-data||max>n-data-d||len>max)return false;
  const void*key_end=memchr(p+k,0,data-k);if(static_cast<const uint8_t*>(key_end)-(p+k)>255)return false;
  aggregate+=max;if(aggregate>1024*1024)return false;
  for(auto [begin,end]:ranges)if(max&&d<end&&begin<d+max)return false;
  if(max)ranges.emplace_back(d,d+max);
  if(!seen.insert(reinterpret_cast<const char*>(p+k)).second)return false;
  if(fmt==0x0204){if(!len||!memchr(p+data+d,0,len))return false;}
  else if(fmt==0x0404){if(len!=4||max!=4||(data+d)%4)return false;}
  else if(fmt!=0x0004)return false;
  const char*name=reinterpret_cast<const char*>(p+k);
  if((!strcmp(name,"MAINTITLE")||!strcmp(name,"SUBTITLE")||!strcmp(name,"DETAIL")||!strcmp(name,"SAVEDATA_DIRECTORY")||!strcmp(name,"TITLE_ID"))&&fmt!=0x0204)return false;
  if(!strcmp(name,"SAVEDATA_LIST_PARAM")&&fmt!=0x0404)return false;
  if(!strcmp(name,"SAVEDATA_BLOCKS")&&(fmt!=0x0004||len!=8))return false;
 }
 return true;
}
static bool decode(PSF&s,const uint8_t*p,size_t n){return valid_psf(p,n)&&s.Open(std::vector<uint8_t>(p,p+n));}
static int encode(const PSF&s,uint8_t**out,size_t*length){auto bytes=s.Encode();auto*p=static_cast<uint8_t*>(malloc(bytes.size()));if(!p)return -2;memcpy(p,bytes.data(),bytes.size());*out=p;*length=bytes.size();return 0;}
static constexpr const char*keys[]={"","MAINTITLE","SUBTITLE","DETAIL"};
extern "C" int sd_psf_validate(const uint8_t*p,size_t n){try{return valid_psf(p,n)?0:-1;}catch(const std::bad_alloc&){return -2;}}
extern "C" int sd_psf_new(const char*slot,uint64_t blocks,uint8_t**out,size_t*length){try{
 PSF s;s.AddBinary("ACCOUNT_ID",uint64_t(0));s.AddString("MAINTITLE","Saved Data");s.AddString("SUBTITLE","");s.AddString("DETAIL","");s.AddString("SAVEDATA_DIRECTORY",slot);s.AddInteger("SAVEDATA_LIST_PARAM",0);s.AddString("TITLE_ID","CUSA19500");s.AddBinary("SAVEDATA_BLOCKS",blocks);return encode(s,out,length);
 }catch(const std::bad_alloc&){return -2;}}
extern "C" int sd_psf_get(const uint8_t*p,size_t n,uint32_t type,void*out,size_t cap,size_t*got,int64_t mtime){try{
 PSF s;if(type>5||!out||!decode(s,p,n))return -1;size_t written=0;
 if(type==0){if(cap!=1328)return -1;memset(out,0,1328);auto*b=static_cast<char*>(out);
  for(unsigned i=1;i<=3;i++){auto text=s.GetString(keys[i]).value_or(i==1?"Unknown":"");size_t offset=i==1?0:i==2?128:256,limit=i==3?1024:128;memcpy(b+offset,text.data(),std::min(text.size(),limit-1));}
  uint32_t user=s.GetInteger("SAVEDATA_LIST_PARAM").value_or(0);memcpy(b+1280,&user,4);memcpy(b+1288,&mtime,8);written=1328;
 }else if(type<=3){if(!cap)return -1;auto text=s.GetString(keys[type]).value_or("");written=std::min(text.size(),cap-1);memcpy(out,text.data(),written);static_cast<char*>(out)[written++]=0;
 }else if(type==4){if(cap<4)return -1;uint32_t user=s.GetInteger("SAVEDATA_LIST_PARAM").value_or(0);memcpy(out,&user,4);written=4;
 }else {if(cap<8)return -1;memcpy(out,&mtime,8);written=8;}
 if(got)*got=written;return 0;
 }catch(const std::bad_alloc&){return -2;}}
extern "C" int sd_psf_set(const uint8_t*p,size_t n,uint32_t type,const void*in,size_t cap,uint8_t**out,size_t*length){try{
 PSF s;if(type>4||!in||!decode(s,p,n))return -1;
 const char*b=static_cast<const char*>(in);
 if(type==0){if(cap!=1328)return -1;for(unsigned i=1;i<=3;i++){size_t offset=i==1?0:i==2?128:256,limit=i==3?1024:128;const char*end=static_cast<const char*>(memchr(b+offset,0,limit));if(!end)return -1;s.AddString(keys[i],std::string(b+offset,end),true);}uint32_t user;memcpy(&user,b+1280,4);s.AddInteger("SAVEDATA_LIST_PARAM",user,true);
 }else if(type<=3){size_t limit=type==3?1024:128;if(!cap||cap>limit)return -1;const char*end=static_cast<const char*>(memchr(b,0,cap));if(!end)return -1;s.AddString(keys[type],std::string(b,end),true);
 }else {if(cap!=4)return -1;uint32_t user;memcpy(&user,b,4);s.AddInteger("SAVEDATA_LIST_PARAM",user,true);}
 return encode(s,out,length);
 }catch(const std::bad_alloc&){return -2;}}

extern "C" int sd_psf_search(const uint8_t*p,size_t n,uint64_t*blocks,uint32_t*user){try{
 PSF s;if(!decode(s,p,n))return -1;
 auto value=s.GetBinary("SAVEDATA_BLOCKS");if(!value||value->size()!=8)return -1;
 memcpy(blocks,value->data(),8);*user=s.GetInteger("SAVEDATA_LIST_PARAM").value_or(0);return 0;
 }catch(const std::bad_alloc&){return -2;}}
