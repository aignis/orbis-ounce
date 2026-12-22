#include "partial-mode.h"
/* Permanent terminal sink: bounded raw writes, no stdio/heap/diagnostic dependency. */
#include "lift_terminal_runtime.h"
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <pthread.h>
#include <time.h>
#endif
#define RECORD_SIZE LIFT_TERMINAL_RECORD_CAPACITY
#define PAYLOAD_SIZE LIFT_TERMINAL_PAYLOAD_CAPACITY
_Static_assert(LIFT_TERMINAL_GPU_CAPACITY + 768 <= PAYLOAD_SIZE,"heartbeat fields must fit payload");
_Static_assert(PAYLOAD_SIZE + 1024 <= RECORD_SIZE,"payload and metadata must fit record");
static int terminal_fd=-1;
static char terminal_build[65],terminal_run[65];
static uint64_t sequence,io_errors,reentries,short_writes;
static _Thread_local unsigned terminal_depth;
static _Thread_local struct { const char *name; uint64_t site,caller,arg0,result; unsigned returned,serial; } last_hle;
extern int me1_current_slot(void) __attribute__((weak));
extern uint64_t me1_terminal_generation(void) __attribute__((weak));
__attribute__((weak)) size_t lift_terminal_gpu_snapshot(char *out,size_t cap){(void)out;(void)cap;return 0;}
typedef struct {char data[RECORD_SIZE];size_t n;} Text;
static void byte(Text *t,char c){if(t->n<sizeof(t->data)-1)t->data[t->n++]=c;}
static void textn(Text *t,const char *s,size_t n){if(!s)return;for(size_t i=0;i<n && s[i];i++){unsigned char c=(unsigned char)s[i];byte(t,(c>=32 && c<127)?(char)c:' ');}}
static void text(Text *t,const char*s){textn(t,s,96);}
static void number(Text *t,uint64_t v){char b[24];unsigned n=0;do{b[n++]=(char)('0'+v%10);v/=10;}while(v);while(n)byte(t,b[--n]);}
static void hex(Text *t,uint64_t v){const char*h="0123456789abcdef";text(t,"0x");for(int n=60;n>=0;n-=4)byte(t,h[(v>>n)&15]);}
static void field(Text *t,const char *key,uint64_t v){byte(t,' ');text(t,key);byte(t,'=');number(t,v);}
static void xfield(Text *t,const char *key,uint64_t v){byte(t,' ');text(t,key);byte(t,'=');hex(t,v);}
uint64_t lift_terminal_clock_ns(void){
#ifdef __SWITCH__
 return armTicksToNs(armGetSystemTick());
#else
 struct timespec ts;if(clock_gettime(CLOCK_MONOTONIC,&ts))return 0;return (uint64_t)ts.tv_sec*1000000000ull+(uint64_t)ts.tv_nsec;
#endif
}
static uint64_t thread_id(void){
#ifdef __SWITCH__
 u64 id=0;Result rc=svcGetThreadId(&id,CUR_THREAD_HANDLE);return rc?0:id;
#else
 return (uint64_t)(uintptr_t)pthread_self();
#endif
}
#ifdef LIFT_TERMINAL_TEST
__attribute__((weak)) ssize_t lift_terminal_test_write(int fd,const void *p,size_t n){return write(fd,p,n);}
__attribute__((weak)) int lift_terminal_test_fsync(int fd){return fsync(fd);}
#define RAW_WRITE lift_terminal_test_write
#define RAW_SYNC lift_terminal_test_fsync
#else
#define RAW_WRITE write
#define RAW_SYNC fsync
#endif
static void emit(Text *t){
 int fd=__atomic_load_n(&terminal_fd,__ATOMIC_ACQUIRE);if(fd<0)return;
 byte(t,'\n');ssize_t n=-1;int attempts=0;
 do{n=RAW_WRITE(fd,t->data,t->n);}while(n<0 && errno==EINTR && ++attempts<2);
 if(n!=(ssize_t)t->n){__atomic_add_fetch(&io_errors,1,__ATOMIC_RELAXED);if(n>=0)__atomic_add_fetch(&short_writes,1,__ATOMIC_RELAXED);return;}
 attempts=0;int rc;do{rc=RAW_SYNC(fd);}while(rc<0 && errno==EINTR && ++attempts<2);
 if(rc<0)__atomic_add_fetch(&io_errors,1,__ATOMIC_RELAXED);
}
extern const char *lift_terminal_resolve_fast(uint64_t) __attribute__((weak));
static void save_hle(const char *name,uint64_t site,uint64_t ret,uint64_t arg0,uint64_t result,unsigned returned){
 __atomic_add_fetch(&last_hle.serial,1,__ATOMIC_ACQ_REL);
 __atomic_store_n(&last_hle.name,name,__ATOMIC_RELAXED);__atomic_store_n(&last_hle.site,site,__ATOMIC_RELAXED);__atomic_store_n(&last_hle.caller,ret,__ATOMIC_RELAXED);__atomic_store_n(&last_hle.arg0,arg0,__ATOMIC_RELAXED);__atomic_store_n(&last_hle.result,result,__ATOMIC_RELAXED);__atomic_store_n(&last_hle.returned,returned,__ATOMIC_RELAXED);
 __atomic_add_fetch(&last_hle.serial,1,__ATOMIC_RELEASE);
}
void lift_terminal_fast_enter(uint64_t site,uint64_t ret,uint64_t arg0){save_hle("fast_hle",site,ret,arg0,0,0);}
void lift_terminal_fast_leave(uint64_t result){save_hle(last_hle.name,last_hle.site,last_hle.caller,last_hle.arg0,result,1);}
void lift_terminal_record(const char *event,const void *payload,size_t length){
 int saved=errno;if(__atomic_load_n(&terminal_fd,__ATOMIC_ACQUIRE)<0)return;if(__atomic_exchange_n(&terminal_depth,1,__ATOMIC_ACQ_REL)){__atomic_add_fetch(&reentries,1,__ATOMIC_RELAXED);errno=saved;return;}
 Text t={{0},0};text(&t,"TERMINAL schema=1 build=");text(&t,terminal_build);text(&t," run=");text(&t,terminal_run);
 xfield(&t,"anchor",(uintptr_t)&lift_terminal_record);field(&t,"seq",__atomic_add_fetch(&sequence,1,__ATOMIC_RELAXED));field(&t,"ns",lift_terminal_clock_ns());field(&t,"tid",thread_id());
 int slot=me1_current_slot?me1_current_slot():-1;text(&t," slot=");if(slot<0)byte(&t,'-');number(&t,slot<0?(uint64_t)-(int64_t)slot:(uint64_t)slot);
 field(&t,"generation",me1_terminal_generation?me1_terminal_generation():0);text(&t," event=");textn(&t,event,64);
 field(&t,"io_errors",__atomic_load_n(&io_errors,__ATOMIC_RELAXED));field(&t,"reentries",__atomic_load_n(&reentries,__ATOMIC_RELAXED));field(&t,"short_writes",__atomic_load_n(&short_writes,__ATOMIC_RELAXED));
 unsigned hle_serial=__atomic_load_n(&last_hle.serial,__ATOMIC_ACQUIRE);
 const char *hle_name=__atomic_load_n(&last_hle.name,__ATOMIC_RELAXED);uint64_t hle_site=__atomic_load_n(&last_hle.site,__ATOMIC_RELAXED),hle_caller=__atomic_load_n(&last_hle.caller,__ATOMIC_RELAXED),hle_arg0=__atomic_load_n(&last_hle.arg0,__ATOMIC_RELAXED),hle_result=__atomic_load_n(&last_hle.result,__ATOMIC_RELAXED);unsigned returned=__atomic_load_n(&last_hle.returned,__ATOMIC_RELAXED);
 unsigned valid=!(hle_serial&1) && hle_serial==__atomic_load_n(&last_hle.serial,__ATOMIC_ACQUIRE);field(&t,"hle_valid",valid);
 if(!valid){hle_name="snapshot_interrupted";hle_site=hle_caller=hle_arg0=hle_result=0;returned=0;}
 text(&t," hle=");if(hle_name && !strcmp(hle_name,"fast_hle") && lift_terminal_resolve_fast){const char *resolved=lift_terminal_resolve_fast(hle_site);if(resolved)hle_name=resolved;}textn(&t,hle_name?hle_name:"none",80);xfield(&t,"site",hle_site);xfield(&t,"caller",hle_caller);xfield(&t,"arg0",hle_arg0);xfield(&t,"result",hle_result);field(&t,"returned",returned);
 field(&t,"payload_length",length);field(&t,"truncated",length>PAYLOAD_SIZE);text(&t," payload=");
 const unsigned char *p=payload;size_t count=length>PAYLOAD_SIZE?PAYLOAD_SIZE:length;
 for(size_t i=0;p && i<count;i++){unsigned char c=p[i];byte(&t,(c>=32 && c<127)?(char)c:' ');}emit(&t);__atomic_store_n(&terminal_depth,0,__ATOMIC_RELEASE);errno=saved;
}
int lift_terminal_init(const char *path,const char *build,const char *run){
 if(__atomic_load_n(&terminal_fd,__ATOMIC_ACQUIRE)>=0)return 1;
 size_t i=0;for(;build && i<64 && build[i];i++)terminal_build[i]=build[i];terminal_build[i]=0;
 i=0;for(;run && i<64 && run[i];i++)terminal_run[i]=run[i];terminal_run[i]=0;
 int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_APPEND,0666);if(fd<0)return 0;
 __atomic_store_n(&terminal_fd,fd,__ATOMIC_RELEASE);lift_terminal_record("sink_open",NULL,0);return 1;
}
void lift_terminal_values(const char *event,uint64_t a,uint64_t b,uint64_t c,uint64_t d){Text t={{0},0};xfield(&t,"a",a);xfield(&t,"b",b);xfield(&t,"c",c);xfield(&t,"d",d);lift_terminal_record(event,t.data,t.n);}
/* One bounded CPU record, independent of fragmented stderr formatting. */
void lift_terminal_indirect(const char *event,uint64_t rip,uint64_t from,uint64_t gsp,unsigned origin_valid,unsigned stop,const char *last){
 Text t={{0},0};xfield(&t,"target",rip);xfield(&t,"origin",from);xfield(&t,"guest_sp",gsp);field(&t,"origin_valid",origin_valid);field(&t,"stop_on_placeholder",stop);text(&t," last_shim=");const char *name=__atomic_load_n(&last_hle.name,__ATOMIC_RELAXED);uint64_t site=__atomic_load_n(&last_hle.site,__ATOMIC_RELAXED);
 if(name && !strcmp(name,"fast_hle") && lift_terminal_resolve_fast){const char *resolved=lift_terminal_resolve_fast(site);if(resolved)name=resolved;}
 textn(&t,name?name:"none",128);text(&t," global_last_shim=");textn(&t,last?last:"none",128);lift_terminal_record(event,t.data,t.n);
}
void lift_terminal_fault(uint64_t pc,uint64_t lr,uint64_t far,uint64_t esr){Text t={{0},0};xfield(&t,"pc",pc);xfield(&t,"lr",lr);xfield(&t,"far",far);xfield(&t,"esr",esr);lift_terminal_record("cpu_exception",t.data,t.n);}
static int contains(const char *p,size_t n,const char *needle){size_t m=strlen(needle);for(size_t i=0;m<=n && i<=n-m;i++)if(!memcmp(p+i,needle,m))return 1;return 0;}
/* Stdio may deliver the tag, operation and numeric value in separate writes.
 * Accumulate per thread, without allocation or recursive stderr logging. */
static _Thread_local struct { char data[PAYLOAD_SIZE]; size_t n; unsigned busy, continued; } stderr_line;
static int critical_line(const char *p,size_t n){
 static const char *keys[]={"ERROR","Error","error","FATAL","fatal","abort","terminate","what():","assert","ASSERT","NO_ENTRY","HLE_LIMIT","UNMAPPED","STACK_CHK","DeviceLost","device lost","OutOf","OOM"};
 for(unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);i++)if(contains(p,n,keys[i]))return 1;
 return 0;
}
void lift_terminal_stderr(const char *p,size_t n){
 int saved=errno;
 if(!p || stderr_line.busy){errno=saved;return;}
 stderr_line.busy=1;
 for(size_t i=0;i<n;i++){
  if(p[i]=='\n'){
   if(stderr_line.continued || critical_line(stderr_line.data,stderr_line.n))
    lift_terminal_record(stderr_line.continued?"stderr_line_continuation":"stderr_critical",stderr_line.data,stderr_line.n);
   stderr_line.n=0;stderr_line.continued=0;
  }else{
   if(stderr_line.n==sizeof(stderr_line.data)){
    /* Explicit chunks preserve every byte of oversized lines; never silently truncate. */
    lift_terminal_record("stderr_line_overflow",stderr_line.data,stderr_line.n);
    stderr_line.n=0;stderr_line.continued=1;
   }
   stderr_line.data[stderr_line.n++]=p[i];
  }
 }
 stderr_line.busy=0;errno=saved;
}
static uint64_t caller(const uint64_t *a,const unsigned char *g,uint64_t size){uint64_t v=0;if(g && a[7]<=size && size-a[7]>=8)memcpy(&v,g+a[7],8);return v;}
static int selected(const char *name){return name && (!strncmp(name,"sceSaveData",11)||strstr(name,"Dialog")!=NULL);}
static int save_path(const char *name,const uint64_t *a,const unsigned char *g,uint64_t size,char path[160]){
 if(!name || (strcmp(name,"sceKernelOpen") && strcmp(name,"open") && strcmp(name,"open64") && strcmp(name,"fopen")))return 0;
 if(!g || a[5]>=size || size-a[5]<10 || memcmp(g+a[5],"/savedata0",10))return 0;
 size_t n=0;while(n<159 && n<size-a[5] && g[a[5]+n]){path[n]=(char)g[a[5]+n];n++;}path[n]=0;return 1;
}
void lift_terminal_hle_enter(const char *name,uint64_t site,const uint64_t *a,const unsigned char *g,uint64_t size){
 save_hle(name,site,caller(a,g,size),a[5],0,0);
 if(selected(name))lift_terminal_record("save_dialog_enter",name,strlen(name));
 char path[160];if(save_path(name,a,g,size,path))lift_terminal_record("savedata_open_enter",path,strlen(path));
}
void lift_terminal_hle_leave(const char *name,uint64_t site,const uint64_t *a,uint64_t result,const unsigned char *g,uint64_t size){
 save_hle(name,site,caller(a,g,size),a[5],result,1);
 if(selected(name))lift_terminal_record("save_dialog_leave",name,strlen(name));
 char path[160];if(save_path(name,a,g,size,path))lift_terminal_record("savedata_open_leave",path,strlen(path));
}
void lift_terminal_heartbeat_once(void){
 int saved=errno;Text t={{0},0};
#ifdef __SWITCH__
 u64 total=0,used=0,heap_base=0,heap_size=0;Result rt=svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0),ru=svcGetInfo(&used,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0),rh=svcGetInfo(&heap_base,InfoType_HeapRegionAddress,CUR_PROCESS_HANDLE,0),rs=svcGetInfo(&heap_size,InfoType_HeapRegionSize,CUR_PROCESS_HANDLE,0);
 field(&t,"process_total_rc",rt);field(&t,"process_used_rc",ru);field(&t,"process_total_bytes",total);field(&t,"process_used_bytes",used);field(&t,"heap_region_address_rc",rh);field(&t,"heap_region_size_rc",rs);xfield(&t,"heap_region_address",heap_base);field(&t,"heap_region_size_bytes",heap_size);
 text(&t," process_available_interpretation=not_free_memory");text(&t," heap_region_size_interpretation=virtual_region_not_allocator_free");
#else
 text(&t," process_counters=unavailable_host");
#endif
 char gpu[LIFT_TERMINAL_GPU_CAPACITY];size_t n=lift_terminal_gpu_snapshot(gpu,sizeof(gpu));if(n>sizeof(gpu))n=sizeof(gpu);text(&t," gpu=");for(size_t i=0;i<n;i++)byte(&t,gpu[i]);if(!n)text(&t,"unavailable");lift_terminal_record("heartbeat",t.data,t.n);errno=saved;
}
static unsigned heartbeat_run;
#ifdef __SWITCH__
static Thread heartbeat_thread;
#define HEARTBEAT_STACK_SIZE 0x10000u /* SDK adds TLS/reent to this usable stack. */
static void heartbeat_entry(void *arg){(void)arg;while(__atomic_load_n(&heartbeat_run,__ATOMIC_ACQUIRE)){lift_terminal_heartbeat_once();for(int i=0;i<10 && __atomic_load_n(&heartbeat_run,__ATOMIC_ACQUIRE);i++)svcSleepThread(100000000ll);}}
void lift_terminal_request_stop_heartbeat(void){__atomic_store_n(&heartbeat_run,0,__ATOMIC_RELEASE);}
#else
static pthread_t heartbeat_thread;
static void *heartbeat_entry(void *arg){(void)arg;while(__atomic_load_n(&heartbeat_run,__ATOMIC_ACQUIRE)){lift_terminal_heartbeat_once();struct timespec t={1,0};nanosleep(&t,NULL);}return NULL;}
#endif
int lift_terminal_start_heartbeat(void){
 if(__atomic_exchange_n(&heartbeat_run,1,__ATOMIC_ACQ_REL))return 1;
#ifdef __SWITCH__
 Result rc=threadCreate(&heartbeat_thread,heartbeat_entry,NULL,NULL,HEARTBEAT_STACK_SIZE,0x2e,-2);
 lift_terminal_values("heartbeat_create",rc,HEARTBEAT_STACK_SIZE,0,0);
 if(rc){__atomic_store_n(&heartbeat_run,0,__ATOMIC_RELEASE);return 0;}
 rc=threadStart(&heartbeat_thread);lift_terminal_values("heartbeat_thread_start",rc,0,0,0);
 if(rc){Result close_rc=threadClose(&heartbeat_thread);lift_terminal_values("heartbeat_close_unstarted",close_rc,0,0,0);__atomic_store_n(&heartbeat_run,0,__ATOMIC_RELEASE);return 0;}
#else
 int rc=pthread_create(&heartbeat_thread,NULL,heartbeat_entry,NULL);
#endif
 if(rc){__atomic_store_n(&heartbeat_run,0,__ATOMIC_RELEASE);lift_terminal_values("heartbeat_start_failed",rc,0,0,0);return 0;}lift_terminal_record("heartbeat_start",NULL,0);return 1;
}
void lift_terminal_stop_heartbeat(void){
#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
 lift_partial_park(); /* Unverified participants/resources remain owned. */
#endif
if(!__atomic_exchange_n(&heartbeat_run,0,__ATOMIC_ACQ_REL))return;
#ifdef __SWITCH__
 threadWaitForExit(&heartbeat_thread);threadClose(&heartbeat_thread);
#else
 pthread_join(heartbeat_thread,NULL);
#endif
 lift_terminal_record("heartbeat_stop",NULL,0);
}

#if defined(LIFT_SAFE_PARTIAL_MODE) && LIFT_SAFE_PARTIAL_MODE
#include "partial-mode.h"
int lift_partial_terminal_sink(void *cookie,const LiftSafeFrame *f){
 (void)cookie;int fd=__atomic_load_n(&terminal_fd,__ATOMIC_ACQUIRE);
 if(fd<0 || !f){__atomic_add_fetch(&io_errors,1,__ATOMIC_RELAXED);return 0;}
 Text t={{0},0};text(&t,"SAFE_PARTIAL schema=1 build=");textn(&t,terminal_build,64);text(&t," run=");textn(&t,terminal_run,64);
 field(&t,"sequence",__atomic_add_fetch(&sequence,1,__ATOMIC_RELAXED));text(&t," workers=unknown quiescence=unknown teardown=forbidden");
 xfield(&t,"target",f->target);xfield(&t,"owner",f->owner);xfield(&t,"site",f->site);xfield(&t,"guest_sp_numeric",f->gpr[4]);
 field(&t,"error",f->error);field(&t,"operation",f->operation);xfield(&t,"host_sp",f->host_sp);xfield(&t,"nzcv",f->nzcv);xfield(&t,"fpcr",f->fpcr);xfield(&t,"fpsr",f->fpsr);xfield(&t,"soft_flags",f->soft_flags);
 for(unsigned i=0;i<16;i++){text(&t," gpr");number(&t,i);byte(&t,'=');hex(&t,f->gpr[i]);}
 const char *digits="0123456789abcdef";
 for(unsigned i=0;i<32;i++){text(&t," vec");number(&t,i);byte(&t,'=');for(unsigned j=0;j<16;j++){unsigned v=f->vectors[i][j];byte(&t,digits[v>>4]);byte(&t,digits[v&15]);}}
 if(t.n>=sizeof(t.data)-2){__atomic_add_fetch(&io_errors,1,__ATOMIC_RELAXED);return 0;}byte(&t,'\n');
 ssize_t n;unsigned retries=0;do{n=RAW_WRITE(fd,t.data,t.n);}while(n<0 && errno==EINTR && ++retries<2);
 if(n!=(ssize_t)t.n){__atomic_add_fetch(&io_errors,1,__ATOMIC_RELAXED);return 0;}
 int rc;retries=0;do{rc=RAW_SYNC(fd);}while(rc<0 && errno==EINTR && ++retries<2);
 if(rc){__atomic_add_fetch(&io_errors,1,__ATOMIC_RELAXED);return 0;}return 1;
}
#endif
