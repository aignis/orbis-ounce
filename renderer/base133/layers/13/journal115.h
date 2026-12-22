#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cerrno>
#include <fcntl.h>
#include <thread>
#include <unistd.h>

namespace Journal115 {
inline constexpr size_t Width=16;
inline std::array<std::atomic<uint64_t>,Width> values{};
inline std::atomic<uint64_t> sequence{}, published_ms{}, records{}, io_errors{};
inline int fd=-1, fatal_fd=-1;
inline uint64_t Millis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Single GPU recording thread publishes; the journal never reads its mutable
// renderer counters directly. Odd/even sequence protects the atomic payload.
inline void Publish(const std::array<uint64_t,Width>& next) {
    sequence.fetch_add(1);
    for(size_t i=0;i<Width;++i) values[i].store(next[i]);
    published_ms.store(Millis());
    sequence.fetch_add(1);
}
inline bool Write(int target,const char* bytes,size_t size) {
    if(target<0) {++io_errors;return false;}
    while(size) {
        const auto n=::write(target,bytes,size);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) {++io_errors;return false;}
        bytes+=n;size-=size_t(n);
    }
    return true;
}
inline void Record(int target,const char* kind) {
    std::array<uint64_t,Width> snapshot{};
    uint64_t seq=0,stamp=0;bool coherent=false;
    for(unsigned attempt=0;attempt<4;++attempt) {
        seq=sequence.load();if(seq&1) continue;
        for(size_t i=0;i<Width;++i) snapshot[i]=values[i].load();
        stamp=published_ms.load();
        if(sequence.load()==seq) {coherent=true;break;}
    }
    char line[1024];
    int length=std::snprintf(line,sizeof(line),"115 journal kind=%s record=%llu ms=%llu seq=%llu published_ms=%llu coherent=%u io_errors=%llu values=",
        kind,(unsigned long long)++records,(unsigned long long)Millis(),(unsigned long long)seq,
        (unsigned long long)stamp,coherent,(unsigned long long)io_errors.load());
    for(auto v:snapshot) length+=std::snprintf(line+length,sizeof(line)-size_t(length),"%llu,",(unsigned long long)v);
    line[length++]='\n';Write(target,line,size_t(length));
}
inline std::jthread worker;
inline void Start(const char* periodic,const char* final) {
    fd=::open(periodic,O_WRONLY|O_CREAT|O_APPEND,0666);
    fatal_fd=::open(final,O_WRONLY|O_CREAT|O_APPEND,0666);
    Record(fd,"boot");
    worker=std::jthread([](std::stop_token stop) {
        unsigned slices=0;
        while(!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if(++slices==10) {
                slices=0;Record(fd,"periodic");
                // Periodic durability checkpoint, never a normal GPU event.
                if(fd>=0 && ::fsync(fd)!=0) ++io_errors;
            }
        }
    });
}
inline void Fatal() {
    // Independent preopened descriptor; no renderer/logger lock or allocation.
    Record(fatal_fd,"failure");
    if(fatal_fd>=0 && ::fsync(fatal_fd)!=0) ++io_errors;
}
}
