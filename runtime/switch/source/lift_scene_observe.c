/* SPDX-License-Identifier: MIT */
#include "lift_scene_calibration_abi.h"
#include "lift_scene_result.h"
#include "lift_session.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
extern int lift_scene_read_guest(void*,uint64_t,void*,size_t);
extern const LiftCalLayout* lift_scene_layout(void);
extern int lift_scene_anchors(void);
static LiftSceneResult results[3];

static atomic_flag busy=ATOMIC_FLAG_INIT;static atomic_uint seen,status;
int lift_scene_result(unsigned phase,LiftSceneResult* out){if(phase>2||!out||atomic_flag_test_and_set_explicit(&busy,memory_order_acquire))return 0;*out=results[phase];atomic_flag_clear_explicit(&busy,memory_order_release);return 1;}
const char* lift_scene_status_text(void){switch(atomic_load_explicit(&status,memory_order_acquire)){case 1:return "SCENE: lectura antes de CP";case 2:return "SCENE: observada; readiness desconocida";case 3:return "SCENE: rechazada; CP manual continua";case 4:return "SCENE: error archivo; CP manual continua";default:return "SCENE: sin observacion";}}

static int token(const char* p){if(!p||strlen(p)!=32)return 0;for(unsigned i=0;i<32;i++)if(!((p[i]>='0'&&p[i]<='9')||(p[i]>='a'&&p[i]<='f')))return 0;return 1;}

int lift_scene_observe(unsigned phase,uint64_t mark_id,uint64_t mark_ns,uint64_t capture_id,uint64_t generation){
 if(phase>2)return 0;if(atomic_flag_test_and_set_explicit(&busy,memory_order_acquire))return 0;
 unsigned bit=1u<<phase;if(atomic_fetch_or(&seen,bit)&bit){atomic_flag_clear_explicit(&busy,memory_order_release);return 0;}
 atomic_store_explicit(&status,1,memory_order_release);
 const char* build=lift_session_build();const char* run=lift_session_run();int identity=token(build)&&token(run)&&(phase!=2||(mark_id&&mark_ns&&capture_id&&generation));
 char path[1024],name[64],payload[12288];snprintf(name,sizeof name,"scene-%s.json",phase==0?"menu":phase==1?"loading":"mark");
 int anchors=lift_scene_anchors();LiftSceneWitness scene={0};
 if(identity&&anchors)scene=lift_cal_scene(lift_scene_read_guest,0,lift_scene_layout());else {snprintf(scene.point.identity.reason,sizeof scene.point.identity.reason,"%s",identity?"image_anchor_mismatch":"session_or_mark_identity_invalid");}
 LiftSceneResult *result=&results[phase];memset(result,0,sizeof *result);result->identity_valid=identity;result->observation_valid=scene.valid;result->reads=scene.point.identity.reads;result->bytes=scene.point.identity.bytes;
 const char *why=scene.point.identity.reason;for(unsigned i=0;i<7;i++)if(scene.point.errors[i][0]){why=scene.point.errors[i];break;}
 snprintf(result->reason,sizeof result->reason,"%s",why[0]?why:scene.valid?"observation_valid_readiness_unknown":"signal_unavailable");result->budget_exhausted=strstr(result->reason,"budget")!=0||result->reads>=LIFT_CAL_READS||result->bytes>=LIFT_CAL_BYTES;
 int n=lift_scene_json(payload,sizeof payload,&scene);FILE* file=0;int path_ok=n>0&&lift_session_path(path,sizeof path,name);int ok=path_ok;if(ok)file=fopen(path,"wx");ok=ok&&file;
 if(file){ok=fprintf(file,"{\"kind\":\"scene\",\"schema\":1,\"phase\":%u,\"build\":\"%s\",\"run\":\"%s\",\"marker\":{\"tramo\":%llu,\"timestamp_ns\":%llu},\"capture\":%llu,\"generation\":%llu,\"identity_valid\":%d,\"memory_anchors_match\":%d,\"not_performance_data\":true,\"observation\":%s,\"scene_ready\":null,\"scene_ready_reason\":\"no_accredited_scene_readiness_signal\",\"observation_valid\":%d,\"budget_exhausted\":%d,\"observation_reason\":\"%s\"}\n",phase,token(build)?build:"INVALID",token(run)?run:"INVALID",(unsigned long long)mark_id,(unsigned long long)mark_ns,(unsigned long long)capture_id,(unsigned long long)generation,identity,anchors,payload,result->observation_valid,result->budget_exhausted,result->reason)>0;int io=fflush(file);io|=fsync(fileno(file));io|=fclose(file);ok=ok&&!io;}
 result->receipt_written=ok;snprintf(result->receipt_reason,sizeof result->receipt_reason,"%s",ok?"written":n<=0?"serialization_failed":!path_ok?"path_failed":file?"write_flush_sync_close_failed":"open_failed");
 atomic_store_explicit(&status,!ok?4:scene.valid?2:3,memory_order_release);
 lift_session_log_line(ok?(scene.valid?"SCENE observed BEFORE_CP_ADMISSION readiness_unknown":"SCENE identification rejected BEFORE_CP_ADMISSION; manual CP continues"):"SCENE receipt failure BEFORE_CP_ADMISSION; manual CP continues");
 atomic_flag_clear_explicit(&busy,memory_order_release);return ok;
}
int lift_scene_loaded_world_package(char* out,size_t cap){
 if(!out||!cap)return 0;
 out[0]=0;
 if(!lift_scene_anchors())return 0;
 return lift_cal_world_package(lift_scene_read_guest,0,lift_scene_layout(),out,cap);
}
