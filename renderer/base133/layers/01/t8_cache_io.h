// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>
#include <thread>
#include <algorithm>
#define XXH_INLINE_ALL
#include <xxhash.h>
#include <unistd.h>
#include <fcntl.h>
#include "t8_cache_identity.h"
#include "t8_build_cache.h"
namespace T8::Cache {
inline constexpr size_t MaxBlob = 64u * 1024 * 1024;
#ifdef T8_CACHE_IO_TEST
extern bool Fail(const char*);
extern int Rename(const char*,const char*);
#else
inline bool Fail(const char*) { return false; }
inline int Rename(const char* from,const char* to) {
#ifdef T8_CACHE_HORIZON_TEST
 if(std::getenv("T8_TEST_HORIZON_RENAME") && std::filesystem::exists(to)) {
  std::fprintf(stderr,"T8_TEST_RENAME_EEXIST %s\n",to);errno=EEXIST;return -1;
 }
#endif
 return std::rename(from,to);
}
#endif
struct Header { char identity[65]; unsigned char reserved[7]; uint64_t bytes; uint64_t build_hash; };
inline uint64_t BuildHash(){uint64_t h=14695981039346656037ull;for(unsigned char c:BuildComponent()){h^=c;h*=1099511628211ull;}return h;}
inline Header MakeHeader(size_t bytes) { Header h{}; std::memcpy(h.identity,T8_CACHE_ID,65);h.bytes=bytes;h.build_hash=BuildHash();return h; }
enum class ReadStatus { Hit, Absent, Identity, Size, IoError };
inline const char* StatusName(ReadStatus s) {
 switch(s) {case ReadStatus::Hit:return "hit";case ReadStatus::Absent:return "absent";
 case ReadStatus::Identity:return "identity";case ReadStatus::Size:return "size";default:return "io_error";}
}
inline std::atomic<uint64_t> read_counts[5]{}, read_bytes{}, write_ok{}, write_failed{};
inline void Report() {
 std::fprintf(stderr,"T171_CACHE hit=%llu absent=%llu identity=%llu size=%llu io_error=%llu read_bytes=%llu write_ok=%llu write_failed=%llu\n",
 (unsigned long long)read_counts[0].load(),(unsigned long long)read_counts[1].load(),
 (unsigned long long)read_counts[2].load(),(unsigned long long)read_counts[3].load(),
 (unsigned long long)read_counts[4].load(),(unsigned long long)read_bytes.load(),
 (unsigned long long)write_ok.load(),(unsigned long long)write_failed.load());
}
inline ReadStatus ReadDetailed(const std::filesystem::path& original,std::vector<unsigned char>& out) {
 const auto& path=original;
 if(!HasBuild()){out.clear();return ReadStatus::Identity;}
 out.clear();FILE* f=std::fopen(path.string().c_str(),"rb");
 ReadStatus status=ReadStatus::Hit;
 if(!f)status=errno==ENOENT?ReadStatus::Absent:ReadStatus::IoError;
 else {
  Header h{};const auto got=std::fread(&h,1,sizeof(h),f);
  if(got!=sizeof(h))status=std::ferror(f)?ReadStatus::IoError:ReadStatus::Size;
  else if((std::memcmp(h.identity,T8_CACHE_ID,65) || h.build_hash!=BuildHash()))status=ReadStatus::Identity;
  else if(!h.bytes || h.bytes>MaxBlob)status=ReadStatus::Size;
  if(status==ReadStatus::Hit) {
   if(std::fseek(f,0,SEEK_END))status=ReadStatus::IoError;
   else {
    const long total=std::ftell(f);
    if(total<0)status=ReadStatus::IoError;
    else if(static_cast<uint64_t>(total)!=sizeof(h)+h.bytes)status=ReadStatus::Size;
    else if(std::fseek(f,sizeof(h),SEEK_SET))status=ReadStatus::IoError;
   }
  }
  if(status==ReadStatus::Hit) {
   out.resize(static_cast<size_t>(h.bytes));
   if(std::fread(out.data(),1,out.size(),f)!=out.size())status=std::ferror(f)?ReadStatus::IoError:ReadStatus::Size;
  }
  if(std::fclose(f))status=ReadStatus::IoError;
 }
 ++read_counts[static_cast<unsigned>(status)];
 if(status==ReadStatus::Hit)read_bytes+=out.size();
 else {out.clear();std::fprintf(stderr,"T171_CACHE_READ status=%s path=%s\n",StatusName(status),path.string().c_str());}
 return status;
}
inline bool Read(const std::filesystem::path& path,std::vector<unsigned char>& out) {
 return ReadDetailed(path,out)==ReadStatus::Hit;
}
// Destination is never removed. A filesystem unable to replace atomically keeps its old cache.
using Cancel = bool (*)(void*);
inline bool WriteImpl(const std::filesystem::path& dst,const void* data,size_t bytes,Cancel cancel=nullptr,void* ctx=nullptr) {
 if(!bytes || bytes>MaxBlob)return false;
 std::filesystem::path tmp; int fd=-1;
 for(unsigned n=0;n<100000;n++) {
  tmp=dst;tmp+="."+std::to_string(n)+".tmp";
  fd=::open(tmp.string().c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
  if(fd>=0)break;
  if(errno!=EEXIST)return false;
 }
 if(fd<0)return false;
 FILE* f=::fdopen(fd,"wb");
 if(!f){::close(fd);std::error_code ec;std::filesystem::remove(tmp,ec);return false;}
 const auto h=MakeHeader(bytes);
 bool ok=std::fwrite(&h,1,sizeof(h),f)==sizeof(h);
 for(size_t offset=0;ok && offset<bytes;) {
  if((cancel && cancel(ctx)) || Fail("write")){ok=false;break;}
  const size_t chunk=cancel?std::min(bytes-offset,size_t(256*1024)):bytes-offset;
  ok=std::fwrite(static_cast<const unsigned char*>(data)+offset,1,chunk,f)==chunk;
  offset+=chunk;if(cancel)std::this_thread::yield();
 }
 if(std::fflush(f) || Fail("flush"))ok=false;
 if(::fsync(fileno(f)) || Fail("sync"))ok=false;
 if(std::fclose(f))ok=false;
 if(Fail("close"))ok=false;
 if(cancel && cancel(ctx))ok=false;
 if(ok) {
  if(Fail("replace")) ok=false;
  else if(Rename(tmp.string().c_str(),dst.string().c_str())!=0) {
   ok=false;
   if(errno==EEXIST) {
    for(unsigned n=0;n<100000;n++) {
     auto old=dst;old += ".old-"+std::to_string(n);
     std::error_code ec;
     const auto status=std::filesystem::symlink_status(old,ec);
     if(ec && ec!=std::errc::no_such_file_or_directory)break;
     if(std::filesystem::exists(status))continue;
     if(Rename(dst.string().c_str(),old.string().c_str())!=0) { if(errno==EEXIST)continue; break; }
     if(Rename(tmp.string().c_str(),dst.string().c_str())==0) ok=true;
     else if(Rename(old.string().c_str(),dst.string().c_str())!=0)
      std::fprintf(stderr,"T8 cache restore failed; previous file retained at %s\n",old.string().c_str());
     break;
    }
   }
  }
 }
 if(!ok){std::error_code ec;std::filesystem::remove(tmp,ec);}
 return ok;
}

inline bool Write(const std::filesystem::path& original,const void* data,size_t bytes,Cancel cancel=nullptr,void* ctx=nullptr) {
 if(!HasBuild()) return false;
 const auto& dst=original;
 std::error_code build_ec;std::filesystem::create_directories(dst.parent_path(),build_ec);if(build_ec)return false;
 const bool ok=WriteImpl(dst,data,bytes,cancel,ctx);
 if(ok)++write_ok;else {++write_failed;std::fprintf(stderr,"T171_CACHE_WRITE status=failed path=%s bytes=%zu\n",dst.string().c_str(),bytes);}
 return ok;
}

enum class ProfileStatus : unsigned { Ready, MissingBuild, MissingProfile, FamilyDirectory, GenerationDirectory, ProfileWrite, Exhausted };
inline std::atomic<ProfileStatus> profile_status{ProfileStatus::Ready};
inline std::atomic<int> profile_errno{};
inline const char* ProfileStatusName() {
 switch(profile_status.load(std::memory_order_relaxed)) {case ProfileStatus::Ready:return "ready";case ProfileStatus::MissingBuild:return "missing_build";case ProfileStatus::MissingProfile:return "missing_profile";case ProfileStatus::FamilyDirectory:return "family_directory";case ProfileStatus::GenerationDirectory:return "generation_directory";case ProfileStatus::ProfileWrite:return "profile_write";default:return "exhausted";}
}
inline std::filesystem::path ProfileFailure(ProfileStatus status,int error=0) {profile_errno.store(error,std::memory_order_relaxed);profile_status.store(status,std::memory_order_relaxed);return {};}
// Each generation must prove its profile before any shader blob can be read.
inline std::filesystem::path SelectProfile(const std::filesystem::path& root,const void* profile,size_t bytes) {
 if(!HasBuild())return ProfileFailure(ProfileStatus::MissingBuild);
 if(!profile || !bytes || bytes>MaxBlob)return ProfileFailure(ProfileStatus::MissingProfile);
 const auto hash=XXH3_128bits(profile,bytes);char name[48];
 std::snprintf(name,sizeof(name),"profile-%016llx%016llx",(unsigned long long)hash.high64,(unsigned long long)hash.low64);
 const auto family=root/BuildComponent()/T8_CACHE_ID/name;std::error_code ec;
 std::filesystem::create_directories(family,ec);if(ec)return ProfileFailure(ProfileStatus::FamilyDirectory,ec.value());
 for(unsigned generation=0;generation<4096;generation++) {
  const auto dir=family/("generation-"+std::to_string(generation));
  const bool fresh=std::filesystem::create_directory(dir,ec);if(ec)return ProfileFailure(ProfileStatus::GenerationDirectory,ec.value());
  const auto file=dir/"profile.bin";
  if(fresh) {
   if(Write(file,profile,bytes)){profile_status.store(ProfileStatus::Ready);profile_errno.store(0);return dir;}
   return ProfileFailure(ProfileStatus::ProfileWrite,errno); // Leave this failed generation quarantined; never populate it.
  }
  std::vector<unsigned char> previous;
  if(Read(file,previous) && previous.size()==bytes && !std::memcmp(previous.data(),profile,bytes)){profile_status.store(ProfileStatus::Ready);profile_errno.store(0);return dir;}
 }
 return ProfileFailure(ProfileStatus::Exhausted); // Bounded enumeration, never adopt unverified entries.
}
}
