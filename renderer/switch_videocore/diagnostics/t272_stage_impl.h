// SPDX-License-Identifier: GPL-2.0-or-later
// Included exactly once by t196_buffer_diag.cpp; no heap/VMA/scheduler lock.
#include "t272_stage_diag.h"
namespace {
int t272_fd=-1;
std::atomic<uint64_t> t272_seq{};
}
extern "C" int t272_mark(const char* stage,const char* reason,uintptr_t scheduler,int32_t result,uint64_t tick,uintptr_t caller){
#ifdef ME1_DISABLE_SD_LOGS
 (void)stage;(void)reason;(void)scheduler;(void)result;(void)tick;(void)caller;return 0;
#else
 char line[1024];int n=snprintf(line,sizeof line,"T272 build=%s run=%s seq=%llu stage=%s reason=%s scheduler=0x%llx result=%d tick=%llu caller_pc=0x%llx anchor_pc=0x%llx\n",lift_session_build(),lift_session_run(),(unsigned long long)++t272_seq,stage,reason,(unsigned long long)scheduler,int(result),(unsigned long long)tick,(unsigned long long)caller,(unsigned long long)reinterpret_cast<uintptr_t>(&t272_mark));
 int error=0;
 if(t272_fd<0)error=EBADF;
 else if(n<=0 || size_t(n)>=sizeof line)error=EOVERFLOW;
 else {size_t done=0;while(done<size_t(n)){ssize_t k=write(t272_fd,line+done,n-done);if(k<0&&errno==EINTR)continue;if(k<=0){error=k<0?errno:EIO;break;}done+=size_t(k);}
  if(!error){int rc;do{rc=fsync(t272_fd);}while(rc<0&&errno==EINTR);if(rc<0)error=errno;}}
 if(error)(void)lift_session_failure("t272_trace",stage,-error,0,-1,0);
 return error?-error:0;
#endif
}
extern "C" void t272_init(){
#ifndef ME1_DISABLE_SD_LOGS
 if(t272_fd>=0)return;
 char path[512];if(lift_session_path(path,sizeof path,"sdmc:/me1/t272-stages.log"))t272_fd=open(path,O_WRONLY|O_CREAT|O_APPEND,0666);
 if(t272_fd<0)(void)lift_session_failure("t272_trace","open",-errno,0,-1,0);
 (void)t272_mark("begin","diagnostic_only",0,0,0,0);
#endif
}
