#pragma once
#include <cstdio>
#include <cstddef>
extern "C" int lift_session_mark(const char*) __attribute__((weak));
namespace T791 {
// Constructor-thread only; no guest or compiler worker has started.
struct Progress;
using Observer = void (*)(void*, const Progress&, const char*) noexcept;
inline Observer observer{};
inline void* observer_context{};
struct Observe {
 Observe(Observer fn,void* ctx){observer=fn;observer_context=ctx;}
 ~Observe(){observer=nullptr;observer_context=nullptr;}
 Observe(const Observe&)=delete;
 Observe& operator=(const Observe&)=delete;
};
struct Progress {
 size_t total{}, done{}, prepared{}, rejected{}, failed{};
 void Emit(const char* phase) const {
  char line[384];
  std::snprintf(line,sizeof line,"CACHE_PREP phase=%s keys=%zu/%zu prepared=%zu rejected=%zu failed=%zu uncovered=unknown fallback=enabled",phase,done,total,prepared,rejected,failed);
  std::fprintf(stderr,"%s\n",line);std::fflush(stderr);
  if(lift_session_mark)lift_session_mark(line);
  if(observer)observer(observer_context,*this,phase);
 }
};
inline Progress progress;
}
