/* SPDX-License-Identifier: MIT */
#include "lift_trace_capture.h"
#include "lift_session.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <inttypes.h>
#if LIFT_RUNTIME_TRACE
extern uint64_t t2217_trace_status(uint64_t*,uint64_t);
extern int t2217_trace_arm(void);
extern int t2217_trace_read(uint64_t,LiftRtEvent*);
extern void t2217_trace_stop(void);
extern void lift_threads_trace_snapshot_final(void);
#define DURATION UINT64_C(60000000000)
#define SEAL_TIMEOUT UINT64_C(2000000000)
enum { OFF, ACTIVE, STOPPING, DONE, FAILED };
static unsigned state,request,stop_request;
void lift_trace_capture_worker_failed(void){__atomic_store_n(&state,FAILED,__ATOMIC_RELEASE);}
int lift_trace_capture_visible(void){return __atomic_load_n(&state,__ATOMIC_ACQUIRE)!=OFF;}
static int binfd=-1,jsonfd=-1,io_error,armed,stopped;
static uint64_t initial[11],on[11],off[11],status[11],start,end,stop_time,cursor,written;
static uint64_t digest=UINT64_C(14695981039346656037);
static char binpath[512],jsonpath[512],partialpath[512];
static int status_ok(void){return t2217_trace_status(status,11)==11 && status[0]==2 && status[1]==1 && status[2]==64 && status[3]==16384;}
static void fail(int error){if(!io_error)io_error=error?error:EIO;}
static int full_write(int fd,const void *data,size_t size){const char *p=data;while(size){ssize_t n=write(fd,p,size);if(n<0 && errno==EINTR)continue;if(n<=0){fail(n<0?errno:EIO);return 0;}p+=n;size-=(size_t)n;}return 1;}
static uint64_t hash_bytes(uint64_t h,const void *p,size_t n){const unsigned char *b=p;while(n--){h^=*b++;h*=UINT64_C(1099511628211);}return h;}
static int safe_id(const char *s){if(!s||!*s)return 0;for(;*s;s++)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='-'||*s=='_'||*s=='.'))return 0;return 1;}
static void words(char *out,size_t n,const uint64_t *s){snprintf(out,n,"[""%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64",%"PRIu64"]",s[0],s[1],s[2],s[3],s[4],s[5],s[6],s[7],s[8],s[9],s[10]);}
static void begin(uint64_t now){
 if(!status_ok()||status[6]||status[7]||status[8]||!safe_id(lift_session_build())||!safe_id(lift_session_run())){fail(EINVAL);goto failed;}
 memcpy(initial,status,sizeof status);
 if(!lift_session_path(binpath,sizeof binpath,"trace-abi2.bin")||!lift_session_path(jsonpath,sizeof jsonpath,"trace-abi2.json")||!lift_session_path(partialpath,sizeof partialpath,"trace-abi2.json.partial")){fail(ENAMETOOLONG);goto failed;}
 binfd=open(binpath,O_WRONLY|O_CREAT|O_EXCL,0666);if(binfd<0){fail(errno);goto failed;}
 jsonfd=open(partialpath,O_WRONLY|O_CREAT|O_EXCL,0666);if(jsonfd<0){fail(errno);goto failed;}
 if(!t2217_trace_arm()){fail(EBUSY);goto failed;}
 armed=1;start=now;__atomic_store_n(&state,ACTIVE,__ATOMIC_RELEASE);
 if(!status_ok()){fail(EPROTO);}memcpy(on,status,sizeof status);
 lift_threads_trace_snapshot_final();
 lift_session_log_line("TRACE_ABI2 ON explicit=1 duration_s=60 selfcheck=arm_status_read export=trace-abi2.bin");return;
failed:
 if(binfd>=0){close(binfd);binfd=-1;}if(jsonfd>=0){close(jsonfd);jsonfd=-1;}
 (void)lift_session_failure("trace_abi2","activation_failed",io_error,0,-1,0);
 __atomic_store_n(&state,FAILED,__ATOMIC_RELEASE);
}
static void stop(uint64_t now){
 lift_threads_trace_snapshot_final();t2217_trace_stop();stopped=1;end=now;stop_time=now;
 (void)status_ok();memcpy(off,status,sizeof status);__atomic_store_n(&state,STOPPING,__ATOMIC_RELEASE);
}
static void drain(void){
 /* Bounded work per pass, copy from ring before any filesystem call. */
 LiftRtEvent block[64];unsigned n=0;
 while(n<64 && t2217_trace_read(cursor,&block[n])){cursor++;n++;}
 if(!n||io_error)return;
 if(full_write(binfd,block,n*sizeof block[0])){written+=n;digest=hash_bytes(digest,block,n*sizeof block[0]);}
}
static int verify_binary(void){
 if(fsync(binfd)){fail(errno);return 0;}if(close(binfd)){fail(errno);}binfd=-1;
 int fd=open(binpath,O_RDONLY);if(fd<0){fail(errno);return 0;}
 char b[4096];uint64_t h=UINT64_C(14695981039346656037),bytes=0;ssize_t n;
 while((n=read(fd,b,sizeof b))>0){bytes+=(uint64_t)n;h=hash_bytes(h,b,(size_t)n);}
 if(n<0)fail(errno);
 if(close(fd))fail(errno);
 if(bytes!=written*64||h!=digest)fail(EIO);
 return !io_error;
}
static void finish(void){
 int verified=0;if(!io_error)verified=verify_binary();if(binfd>=0){if(close(binfd))fail(errno);binfd=-1;}
 char a[300],b[300],c[300],d[300],json[3000];words(a,sizeof a,initial);words(b,sizeof b,on);words(c,sizeof c,off);words(d,sizeof d,status);
 int n=snprintf(json,sizeof json,"{\"schema\":2,\"build\":\"%s\",\"run\":\"%s\",\"configuration\":{\"explicit_activation\":true,\"default_off\":true,\"duration_s\":60,\"runtime_trace\":1,\"native_coverage\":\"wrapped_libnx_create_close_and_explicit_self_only_256_lifetime_registrations_no_process_census\",\"renderer_trace\":1},\"status\":%s,\"cursor\":%"PRIu64",\"arm\":%s,\"stop\":%s,\"window\":{\"start_ns\":%"PRIu64",\"end_ns\":%"PRIu64",\"required_ns\":%"PRIu64"},\"persistence_verified\":%s,\"persisted_records\":%"PRIu64",\"io_errno\":%d,\"errors\":%s,\"lost\":%"PRIu64",\"binary\":\"trace-abi2.bin\",\"binary_fnv1a64\":\"%016"PRIx64"\",\"status_history\":[{\"phase\":\"initial\",\"status\":%s},{\"phase\":\"armed\",\"status\":%s},{\"phase\":\"stopped\",\"status\":%s},{\"phase\":\"sealed\",\"status\":%s}]}\n",lift_session_build(),lift_session_run(),d,cursor,armed?"true":"false",stopped?"true":"false",start,end,DURATION,verified?"true":"false",written,io_error,io_error?"[\"capture_or_persistence_failed\"]":"[]",status[5],digest,a,b,c,d);
 int metadata_ok=0;
 if(n<=0||(size_t)n>=sizeof json)fail(EOVERFLOW);
 else if(full_write(jsonfd,json,(size_t)n)){if(fsync(jsonfd))fail(errno);else metadata_ok=1;}
 if(close(jsonfd)){fail(errno);metadata_ok=0;}
 jsonfd=-1;
 /* Publish the canonical envelope only after its complete durable write. */
 if(metadata_ok && rename(partialpath,jsonpath))fail(errno);
 if(io_error)(void)lift_session_failure("trace_abi2","export_failed",io_error,written*64,-1,0);
 lift_session_log_line(io_error?"TRACE_ABI2 OFF ERROR export incomplete; see failure record":"TRACE_ABI2 OFF sealed export written and readback verified");
 __atomic_store_n(&state,io_error?FAILED:DONE,__ATOMIC_RELEASE);
}
void lift_trace_capture_step(uint64_t now){
 unsigned s=__atomic_load_n(&state,__ATOMIC_ACQUIRE);
 if(s==OFF && __atomic_exchange_n(&request,0,__ATOMIC_ACQ_REL)){begin(now);s=__atomic_load_n(&state,__ATOMIC_ACQUIRE);}
 if(s==ACTIVE){
  if(now-start>=DURATION||io_error||__atomic_load_n(&stop_request,__ATOMIC_ACQUIRE))stop(now);
  else lift_threads_trace_snapshot();
 }
 s=__atomic_load_n(&state,__ATOMIC_ACQUIRE);
 if(s==ACTIVE||s==STOPPING){
  drain();if(!status_ok())fail(EPROTO);
  if(s==STOPPING && ((status[10]&&status[9]==0&&status[7]==status[8])||now-stop_time>=SEAL_TIMEOUT)){
   if(!status[10]||status[9]||status[7]!=status[8])fail(ETIMEDOUT);
   finish();
  }
 }
}
void lift_trace_capture_action(void){if(__atomic_load_n(&state,__ATOMIC_ACQUIRE)==OFF)__atomic_store_n(&request,1,__ATOMIC_RELEASE);}
void lift_trace_capture_request_stop(void){__atomic_store_n(&stop_request,1,__ATOMIC_RELEASE);}
void lift_trace_capture_line(char *out,size_t n){static const char *names[]={"OFF [A] iniciar 60s","ON captura 60s","OFF sellando","OFF guardado; reiniciar","OFF ERROR; ver registro"};unsigned s=__atomic_load_n(&state,__ATOMIC_ACQUIRE);snprintf(out,n,"Captura runtime %s",names[s]);}
#else
void lift_trace_capture_worker_failed(void){}
int lift_trace_capture_visible(void){return 0;}
void lift_trace_capture_step(uint64_t now){(void)now;}
void lift_trace_capture_action(void){}
void lift_trace_capture_request_stop(void){}
void lift_trace_capture_line(char *out,size_t n){snprintf(out,n,"Captura runtime OFF (sin instrumentacion)");}
#endif
