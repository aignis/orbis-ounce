/* SPDX-License-Identifier: MIT */
#include "lift_calibration.h"
#include "lift_calibration_visible.h"
#include "lift_session.h"
#include "o2o_config.h"
#include "lift_guest_arena.h"
#include "cal_layout.h"
#include <switch.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
static LiftCalCapture capture;
static atomic_uint active;
static atomic_uint visible;
const char *lift_calibration_status_text(void){return lift_cal_visible_text(atomic_load_explicit(&visible,memory_order_acquire));}
#define STATUS(s) do { atomic_store_explicit(&visible,(s),memory_order_release); lift_session_log_line(lift_cal_visible_text(s)); } while(0)
static atomic_uint initialized, prior_inputs, clock_errors;
static uint64_t origin_us;
static FILE *output;
extern int lift_diag_enabled(void);
/* Arena allocation remains owned by runtime; no VM mutations or debug SVCs. */
static int read_guest(void *unused,uint64_t at,void *dst,size_t n){
 (void)unused;if(!guest || !at || at>=LIFT_GUEST_SIZE || n>LIFT_GUEST_SIZE-at)return 0;
 uintptr_t p=(uintptr_t)guest+(uintptr_t)at;if(p<(uintptr_t)guest)return 0;
 unsigned regions=0;unsigned char *out=dst;
 while(n){
  MemoryInfo mi;u32 page=0;if(++regions>4 || R_FAILED(svcQueryMemory(&mi,&page,p)) || !(mi.perm&Perm_R) || mi.addr>p || mi.size<=p-mi.addr)return 0;
  uint64_t available=mi.size-(p-mi.addr);size_t step=available<n?(size_t)available:n;
  memcpy(out,(const void*)p,step);out+=step;p+=step;n-=step;
 }
 return 1;
}
static int source_matches(void){
 FILE *f=fopen(O2O_DATA_ROOT "guest_image.bin","rb");if(!f)return 0;
 Sha256Context ctx;sha256ContextCreate(&ctx);unsigned char buf[4096],hash[32];size_t n;uint64_t total=0;
 while((n=fread(buf,1,sizeof buf,f))!=0){total+=n;if(total>cal_layout.image_size){fclose(f);return 0;}sha256ContextUpdate(&ctx,buf,n);}
 int ok=!ferror(f)&&total==cal_layout.image_size;fclose(f);sha256ContextGetHash(&ctx,hash);return ok&&!memcmp(hash,cal_layout.image_sha,32);
}
static void calibration_init_impl(void){
 FILE *flag=fopen(O2O_DATA_ROOT "calibration.enable","rb");if(!flag){STATUS(errno==ENOENT?CAL_VIS_OFF:CAL_VIS_IO);return;}
 char text[64]={0};size_t n=fread(text,1,sizeof text-1,flag);int ok=!ferror(flag);fclose(flag);
 if(!ok || n!=strlen("T2717 CALIBRATION ONLY\n") || strcmp(text,"T2717 CALIBRATION ONLY\n")){STATUS(CAL_VIS_CONFIG);return;}
 char path[512];if(!lift_session_path(path,sizeof path,"calibration.jsonl")){STATUS(CAL_VIS_IO);return;}
 int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);if(fd<0){STATUS(CAL_VIS_IO);return;}output=fdopen(fd,"w");if(!output){close(fd);STATUS(CAL_VIS_IO);return;}
 FILE *auto_cfg=fopen(O2O_DATA_ROOT "autobench.cfg","rb");int conflict=auto_cfg!=0;if(auto_cfg)fclose(auto_cfg);
 ok=!conflict && !lift_diag_enabled() && source_matches();
 unsigned prior=atomic_load(&prior_inputs);
 ok=ok&&!prior;
 fprintf(output,"{\"format\":\"T2717_CALIBRATION\",\"version\":2,\"mode\":\"CALIBRATION_NOT_MEASUREMENT\",\"build\":\"%s\",\"run\":\"%s\",\"source_image_match\":%d,\"autobench_conflict\":%d,\"prior_inputs\":%u}\n",lift_session_build(),lift_session_run(),ok,conflict,prior);
 if(fflush(output)||fsync(fileno(output)))ok=0;
 struct timespec start;
 if(clock_gettime(CLOCK_MONOTONIC,&start))ok=0;
 else origin_us=(uint64_t)start.tv_sec*1000000+(uint64_t)start.tv_nsec/1000;
 STATUS(ok?CAL_VIS_ARMED:CAL_VIS_INIT);
 lift_cal_start(&capture,ok);atomic_store_explicit(&active,ok,memory_order_release);
 if(!ok){fputs("{\"status\":\"DISABLED_INVALID_SOURCE_OR_MODE\"}\n",output);fclose(output);output=0;}
 lift_session_log_line(ok?"CALIBRATION enabled NOT_PERFORMANCE_DATA":"CALIBRATION rejected source_or_mode");
}
void lift_calibration_init(void){
 /* Must run before threadStart: all premature hook calls invalidate the run. */
 unsigned expected=0;
 if(!atomic_compare_exchange_strong(&initialized,&expected,1))return;
 calibration_init_impl();
 atomic_store_explicit(&initialized,2,memory_order_release);
}
void lift_calibration_delivered(const void *serialized,int clock_is_monotonic){
 if(atomic_load_explicit(&initialized,memory_order_acquire)!=2){
  atomic_fetch_add(&prior_inputs,1);return;
 }
 if(!atomic_load_explicit(&active,memory_order_relaxed))return;
 if(!clock_is_monotonic){atomic_fetch_add(&clock_errors,1);return;}
 const unsigned char *p=serialized;LiftCalEvent e={0};
 memcpy(&e.buttons,p,4);memcpy(e.axes,p+4,6);e.connected=p[76];memcpy(&e.us,p+80,8);lift_cal_note(&capture,&e);
}
void lift_calibration_marker(unsigned marker,uint64_t ns){
 if(!atomic_exchange_explicit(&active,0,memory_order_acq_rel))return;
 STATUS(CAL_VIS_CAPTURING);
 atomic_store(&capture.enabled,0);
 struct timespec stamp;int clock_ok=clock_gettime(CLOCK_MONOTONIC,&stamp)==0;
 uint64_t mono_us=clock_ok?(uint64_t)stamp.tv_sec*1000000+(uint64_t)stamp.tv_nsec/1000:0;
 uint64_t pair_ns=armTicksToNs(armGetSystemTick());
 LiftCalEvent events[LIFT_CAL_EVENTS];unsigned n=0,dropped=0;
 int stable=lift_cal_copy(&capture,events,&n,&dropped);int anchors=1;
 /* Explicit capture origin before guest startup, not inferred by a converter.
  * No guest input had been delivered at origin; the first delivered sample is
  * recorded independently as initial state. Both use CLOCK_MONOTONIC.
  * No E/S or extra clock reads occur in the delivered-input hook. */
 if(stable&&n){
  const LiftCalEvent *e=&events[0];
  fprintf(output,"{\"origin_kind\":\"BEFORE_GUEST_INPUT\",\"origin_state\":\"NO_INPUT_DELIVERED\",\"origin_us\":%llu,\"initial_us\":%llu,\"input_clock\":\"CLOCK_MONOTONIC_US\",\"run\":\"%s\",\"build\":\"%s\",\"prior_inputs\":%u,\"clock_errors\":%u,\"initial_seq\":0,\"initial_state\":{\"buttons\":%u,\"axes\":[%u,%u,%u,%u,%u,%u],\"connected\":%u}}\n",(unsigned long long)origin_us,(unsigned long long)e->us,lift_session_run(),lift_session_build(),atomic_load(&prior_inputs),atomic_load(&clock_errors),e->buttons,e->axes[0],e->axes[1],e->axes[2],e->axes[3],e->axes[4],e->axes[5],e->connected);
 }
 fprintf(output,"{\"clock_pair_monotonic_us\":%llu,\"clock_pair_ticks_ns\":%llu,\"clock_pair_valid\":%d}\n",(unsigned long long)mono_us,(unsigned long long)pair_ns,clock_ok);
 for(unsigned i=0;i<sizeof cal_anchors/sizeof cal_anchors[0];i++){
  unsigned char bytes[24];if(!read_guest(0,cal_anchors[i].pc,bytes,cal_anchors[i].n)||memcmp(bytes,cal_anchors[i].bytes,cal_anchors[i].n))anchors=0;
 }
 LiftCalPoint point={0};strcpy(point.identity.reason,"image_anchor_mismatch");if(anchors)point=lift_cal_point(read_guest,0,&cal_layout);
 char point_status[256];lift_cal_point_status_json(point_status,sizeof point_status,&point);fprintf(output,"%s\n",point_status);
 LiftCalWitness w=point.identity;
 fprintf(output,"{\"marker\":%u,\"marker_ns\":%llu,\"input_complete\":%d,\"events\":%u,\"dropped\":%u,\"memory_anchors_match\":%d}\n",marker,(unsigned long long)ns,stable&&!dropped&&n&&!atomic_load(&prior_inputs)&&!atomic_load(&clock_errors),n,dropped,anchors);
 for(unsigned i=0;i<n;i++)fprintf(output,"{\"seq\":%u,\"us\":%llu,\"buttons\":%u,\"axes\":[%u,%u,%u,%u,%u,%u],\"connected\":%u}\n",i,(unsigned long long)events[i].us,events[i].buttons,events[i].axes[0],events[i].axes[1],events[i].axes[2],events[i].axes[3],events[i].axes[4],events[i].axes[5],events[i].connected);
 char signature[65]={0},hex[49]={0};
 if(point.found&CAL_TRANSFORM)for(unsigned i=0;i<24;i++)snprintf(hex+2*i,3,"%02x",point.transform[i]);
 /* Stable semantic key excludes relocated addresses. Versioned, NUL-delimited
  * strings and exact LE transform bytes; not an assertion of scene readiness. */
 if((point.found&63)==63){
  Sha256Context ctx;unsigned char hash[32];sha256ContextCreate(&ctx);
  const char *parts[]={"T2734_POINT_V1",point.package,point.map,w.world_type,point.controller_type,point.pawn_type};
  for(unsigned i=0;i<6;i++)sha256ContextUpdate(&ctx,parts[i],strlen(parts[i])+1);
  sha256ContextUpdate(&ctx,point.transform,24);sha256ContextGetHash(&ctx,hash);
  for(unsigned i=0;i<32;i++)snprintf(signature+2*i,3,"%02x",hash[i]);
 }
 fprintf(output,"{\"typed_identity_valid\":%u,\"reason\":\"%s\",\"world\":%llu,\"world_name\":\"%s\",\"world_type\":\"%s\",\"engine\":%llu,\"engine_type\":\"%s\",\"reads\":%u,\"bytes\":%u,\"point_version\":1,\"point_found\":%u,\"package\":\"%s\",\"logical_map\":\"%s\",\"controller\":%llu,\"controller_type\":\"%s\",\"pawn\":%llu,\"pawn_type\":\"%s\",\"transform_hex\":\"%s\",\"point_signature_sha256\":\"%s\",\"point_errors\":[",w.valid,w.reason,(unsigned long long)w.world,w.world_name,w.world_type,(unsigned long long)w.engine,w.engine_type,w.reads,w.bytes,point.found,point.package,point.map,(unsigned long long)point.controller,point.controller_type,(unsigned long long)point.pawn,point.pawn_type,hex,signature);
 for(unsigned i=0;i<7;i++)fprintf(output,"%s\"%s\"",i?",":"",point.errors[i]);
 char diagnostic[1024];lift_cal_pawn_diagnostic_json(diagnostic,sizeof diagnostic,&point.pawn_diagnostic);fprintf(output,"],\"pawn_search\":%s",diagnostic);
 fprintf(output,",\"save\":%llu,\"map_source\":\"typed_save_m_sMapName_not_loaded_map_proof\",\"reflected_offsets\":{\"Pawn\":%u,\"Controller\":%u,\"Location\":%u,\"Rotation\":%u},\"source_transform_validated\":false,\"scene_ready\":null}\n",(unsigned long long)point.save,point.pawn_offset,point.controller_offset,point.location_offset,point.rotation_offset);
 int io=fflush(output)||fsync(fileno(output));int close_error=fclose(output);output=0;
 STATUS(lift_cal_visible_result(io||close_error,stable&&!dropped&&n&&!atomic_load(&prior_inputs)&&!atomic_load(&clock_errors),clock_ok,anchors,w.valid,point.found));
 lift_session_log_line(io?"CALIBRATION receipt_io_error INVALID":"CALIBRATION captured NOT_PERFORMANCE_DATA scene_ready=unknown");
}
