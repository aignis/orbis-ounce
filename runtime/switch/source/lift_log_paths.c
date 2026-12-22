#include "lift_terminal_runtime.h"
/* SPDX-License-Identifier: MIT
 * Link boundary for inherited renderer objects: only diagnostic output paths.
 * The emergency writer uses its preopened fd and never enters these wrappers. */
#include "lift_session.h"
#include "o2o_config.h"
#include <stdio.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
extern int __real_open(const char*,int,...);
extern FILE *__real_fopen(const char*,const char*);
extern FILE *__real_freopen(const char*,const char*,FILE*);
static int suffix(const char*s,const char*t){size_t a=strlen(s),b=strlen(t);return a>=b&&!strcmp(s+a-b,t);}
static const char *output_path(const char *path,int writing,char out[512]){
 if(!writing||!path||strncmp(path,"sdmc:/",6))return path;
 if(!strncmp(path,O2O_RUNS_PREFIX,sizeof(O2O_RUNS_PREFIX)-1u))return path;
 if(!strncmp(path,O2O_HOST_ROOT,sizeof(O2O_HOST_ROOT)-1u)||!strncmp(path,O2O_CACHE_PREFIX,sizeof(O2O_CACHE_PREFIX)-1u))return path;
 const char *name=strrchr(path,'/');name=name?name+1:path;
 int diagnostic=suffix(name,".log")||suffix(name,".partial")||suffix(name,".probe")||!strcmp(name,"t8-gc-trace.bin")||
   (strstr(path,"/t8-")&&suffix(name,".json"));
 if(!diagnostic)return path;
 if(!lift_session_directory()){errno=EAGAIN;return NULL;}
 /* Preserve the path components of diagnostic subfolders to avoid basename
  * collisions, but keep ordinary log names easy to collect. */
 const char *tail=!strncmp(path,O2O_DATA_ROOT,O2O_DATA_ROOT_LEN)?path+O2O_DATA_ROOT_LEN:path+6;
 char flat[128];size_t n=strlen(tail);if(n>=sizeof flat){errno=ENAMETOOLONG;return NULL;}
 for(size_t i=0;i<=n;i++)flat[i]=tail[i]=='/'?'_':tail[i];
 return lift_session_path(out,512,flat)?out:NULL;
}
int __wrap_open(const char*path,int flags,...){
 int mode=0;if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,int);va_end(ap);}
 char buf[512];const char*p=output_path(path,(flags&O_ACCMODE)!=O_RDONLY,buf);if(!p)return -1;
 return __real_open(p,flags,mode);
}
FILE *__wrap_fopen(const char*path,const char*mode){char buf[512];const char*p=output_path(path,mode&&(strchr(mode,'w')||strchr(mode,'a')||strchr(mode,'+')),buf);return p?__real_fopen(p,mode):NULL;}
FILE *__wrap_freopen(const char*path,const char*mode,FILE*stream){char buf[512];const char*p=output_path(path,mode&&(strchr(mode,'w')||strchr(mode,'a')||strchr(mode,'+')),buf);return p?__real_freopen(p,mode,stream):NULL;}
#ifdef __SWITCH__
struct _reent;
extern int __real__open_r(struct _reent*,const char*,int,int);
int __wrap__open_r(struct _reent*r,const char*path,int flags,int mode){char buf[512];const char*p=output_path(path,(flags&O_ACCMODE)!=O_RDONLY,buf);return p?__real__open_r(r,p,flags,mode):-1;}
#endif

#include "lift_abort_context.h"
#include "lift_abnormal_exit.h"
#include <unistd.h>
extern void __real_abort(void) __attribute__((noreturn));
extern void lift_tanda_fatal_exit(const char *kind, const char *motivo) __attribute__((weak));
/* Keep the original abort and earlier assert/terminate records. Reentry never
 * formats, queries services or waits on the reporter's state. */
__attribute__((used,noreturn,noinline)) void lift_abort_finish(const LiftAbortContext *ctx){
  lift_terminal_values("abort",ctx->pc,ctx->x[30],ctx->sp,0);
 static unsigned entered;
 static _Thread_local unsigned owner;
 unsigned expected=0;
 if(__atomic_compare_exchange_n(&entered,&expected,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
  owner=1;
#ifdef __SWITCH__
  lift_crash_report_abort(ctx);
#else
  (void)ctx;
#endif
  (void)lift_session_failure("abort","abort",INT64_MIN,0,-1,0);
  lift_abnormal_exit_capture();
  __atomic_store_n(&entered,2,__ATOMIC_RELEASE);
 } else if(!owner) {
  unsigned waits=0;
  while(__atomic_load_n(&entered,__ATOMIC_ACQUIRE)==1 && waits++<10000) usleep(1000);
  if(__atomic_load_n(&entered,__ATOMIC_ACQUIRE)!=2)
   (void)lift_session_failure("abort","chain_timeout",INT64_MIN,0,-1,0);
 }
 if(lift_tanda_fatal_exit)lift_tanda_fatal_exit("CRASH",NULL);
 __real_abort();
}
#if defined(__SWITCH__) && defined(__aarch64__)
_Static_assert(sizeof(LiftAbortContext)==272,"abort entry ABI");
/* Capture every GPR plus entry SP before using any scratch register. */
__asm__(
 ".pushsection .text.__wrap_abort,\"ax\",%progbits\n"
 ".balign 16\n.global __wrap_abort\n.type __wrap_abort,%function\n"
 "__wrap_abort:\n"
 "stp x0,x1,[sp,#-272]!\n"
 "stp x2,x3,[sp,#16]\n"
 "stp x4,x5,[sp,#32]\n"
 "stp x6,x7,[sp,#48]\n"
 "stp x8,x9,[sp,#64]\n"
 "stp x10,x11,[sp,#80]\n"
 "stp x12,x13,[sp,#96]\n"
 "stp x14,x15,[sp,#112]\n"
 "stp x16,x17,[sp,#128]\n"
 "stp x18,x19,[sp,#144]\n"
 "stp x20,x21,[sp,#160]\n"
 "stp x22,x23,[sp,#176]\n"
 "stp x24,x25,[sp,#192]\n"
 "stp x26,x27,[sp,#208]\n"
 "stp x28,x29,[sp,#224]\n"
 "str x30,[sp,#240]\n"
 "add x9,sp,#272\nstr x9,[sp,#248]\n"
 "adr x9,__wrap_abort\nstr x9,[sp,#256]\n"
 "mov x9,#1\nstr x9,[sp,#264]\n"
 "mov x0,sp\nbl lift_abort_finish\nbrk #0\n"
 ".size __wrap_abort,.-__wrap_abort\n.popsection\n");
#else
/* Host fixtures exercise persistence/reentry; no claim of host GPR capture. */
__attribute__((noreturn,noinline)) void __wrap_abort(void){
 LiftAbortContext ctx={0};
 ctx.x[29]=(uintptr_t)__builtin_frame_address(0);
 ctx.x[30]=(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0));
 ctx.sp=ctx.x[29];ctx.pc=(uintptr_t)&__wrap_abort;
 lift_abort_finish(&ctx);
}
#endif
