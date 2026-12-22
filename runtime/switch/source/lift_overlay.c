// SPDX-License-Identifier: MIT
#include "lift_frame_accounting.h"
#include "lift_overlay.h"
#include "o2o_config.h"
#include "lift_capture_context.h"
#include "lift_off_bench.h"
#include "lift_capture_exit.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
extern void lift_vc_present_mark(void) __attribute__((weak));
extern void lift_profile_mark(uint64_t);
extern unsigned lift_r0v3_status_revision(void) __attribute__((weak));
extern const char* lift_r0v3_status_text(void) __attribute__((weak));
extern const char* lift_scene_status_text(void) __attribute__((weak));
extern void lift_r0v3_ack_status(void) __attribute__((weak));
extern void t8_diag_reset(void) __attribute__((weak));
extern unsigned lift_overlay_diagnostic_count(void) __attribute__((weak));
extern void lift_overlay_diagnostic_action(unsigned index,int delta) __attribute__((weak));
extern void lift_overlay_diagnostic_line(unsigned index,char *dst,size_t size) __attribute__((weak));
#ifndef T2624_TRACE
#define T2624_TRACE 0
#endif
/* Keep the selectable range and visible viewport identical for input and HUD.
 * Six single-line rows leave room inside the existing 16-line HUD budget. */
static unsigned overlay_menu_count(unsigned sub) { return sub?(11u+T2624_TRACE):6u; }
static void overlay_menu_rows(char *dst,size_t n,char rows[][128],unsigned sub,unsigned sel) {
 const unsigned count=overlay_menu_count(sub), visible=6;
 if(sel>=count)sel=0;
 unsigned first=sel>=visible?sel-visible+1:0;
 if(first+visible>count)first=count>visible?count-visible:0;
 size_t used=strlen(dst);
 if(used<n)snprintf(dst+used,n-used,"\n%s %u-%u/%u",sub?"Avanzado":"Opciones",first+1,first+visible<count?first+visible:count,count);
 for(unsigned i=first;i<count && i<first+visible;i++) {
  char line[65];unsigned j=0;
  for(;j<sizeof(line)-1 && rows[i][j];j++)line[j]=(rows[i][j]=='\n'||rows[i][j]=='\r')?' ':rows[i][j];
  line[j]=0;
  used=strlen(dst);if(used<n)snprintf(dst+used,n-used,"\n%c %s",sel==i?'>':' ',line[0]?line:"No disponible");
 }
}
void lift_overlay_init(LiftOverlay *s) { memset(s,0,sizeof(*s)); s->config.hud=1; s->config.fps=60; s->config.refresh_ms=1000; }
uint32_t lift_overlay_input(LiftOverlay *s,uint32_t b,uint64_t now) {
 const uint32_t chord=OVERLAY_ZL|OVERLAY_ZR|OVERLAY_MINUS, nav=OVERLAY_UP|OVERLAY_DOWN|OVERLAY_LEFT|OVERLAY_RIGHT|OVERLAY_A|OVERLAY_B;
 uint32_t down=b & ~(uint32_t)s->previous; s->previous=b;
 if ((b&chord)==chord) { if (!s->chord_armed) { s->chord_start=now; s->chord_armed=1; } else if(s->chord_armed==1 && now>=s->chord_start && now-s->chord_start>=1000000000ull) { s->open=!s->open; s->chord_armed=2; } } else s->chord_armed=0;
 if(s->open) {
  const unsigned count=overlay_menu_count(s->submenu); if(s->selected>=count)s->selected=0;
  if(down&OVERLAY_B) { if(s->submenu){s->submenu=0;s->selected=4;} else s->open=0; }
  else {
   if(down&OVERLAY_UP) s->selected=(s->selected+count-1)%count;
   if(down&OVERLAY_DOWN) s->selected=(s->selected+1)%count;
   if(!s->submenu && s->selected==4 && (down&(OVERLAY_A|OVERLAY_RIGHT))) {s->submenu=1;s->selected=0;}
   else if(down&(OVERLAY_LEFT|OVERLAY_RIGHT)) {
    int d=(down&OVERLAY_LEFT)?-1:1;
    if(s->submenu) {if(s->selected==10)s->config.resolution^=1; else if(s->selected==6) { unsigned v=s->config.refresh_ms; s->config.refresh_ms=d>0?(v==500?1000:v==1000?2000:500):(v==2000?1000:v==1000?500:2000); } else if((s->selected<4 || s->selected==8 || s->selected==9) && lift_overlay_diagnostic_action)lift_overlay_diagnostic_action(s->selected,d);}
    else if(s->selected==0) s->config.hud=(s->config.hud+3+d)%3;
    else if(s->selected==1) s->config.apm=(s->config.apm+3+d)%3;
    else if(s->selected==2) { int fps=(int)s->config.fps+d*10; if(fps<30)fps=60; if(fps>60)fps=30; s->config.fps=(unsigned)fps; s->next_frame=0; }
   } else if(down&OVERLAY_A) {
    if(s->submenu && (s->selected==5 || s->selected==7) && lift_overlay_diagnostic_action)lift_overlay_diagnostic_action(s->selected,1);
    else if(!s->submenu && s->selected==3)s->marker++;
    else if(!s->submenu && s->selected==5){s->config=(LiftOverlayConfig){1,0,60,1000,0};s->next_frame=0;if(t8_diag_reset)t8_diag_reset();}
   }
  }
  return b & ~nav;
 } return b;
}
void lift_overlay_filter_pad(LiftOverlay *s,uint64_t *buttons,int32_t *lx,int32_t *ly,int32_t *rx,int32_t *ry) {
 /* Keep B/the closing chord out of scePad until physical release. The raw
  * controller still drives the overlay; only the guest snapshot is filtered. */
 if(s->open) s->capture_until_release=1;
 if(s->capture_until_release) {
  if(!s->open && !*buttons) s->capture_until_release=0;
  *buttons=0; *lx=0; *ly=0; *rx=0; *ry=0;
 }
}
void lift_overlay_frame(LiftOverlay *s,uint64_t ns) { if(!ns)return; s->interval_ns+=ns; s->interval_frames++; s->frame_ns[s->cursor]=ns; s->cursor=(s->cursor+1)%120; if(s->count<120)s->count++; }
uint64_t lift_overlay_low_ns(const LiftOverlay *s) { uint64_t v[120]; if(!s->count)return 0; memcpy(v,s->frame_ns,s->count*sizeof(*v)); for(unsigned i=1;i<s->count;i++){ uint64_t x=v[i]; unsigned j=i; while(j && v[j-1]<x){v[j]=v[j-1];j--;} v[j]=x; } return v[(s->count-1)/100]; }
uint64_t lift_overlay_pace(LiftOverlay *s,uint64_t now) { uint64_t period=1000000000ull/s->config.fps; if(!s->next_frame || now>s->next_frame+period) s->next_frame=now; uint64_t wait=s->next_frame>now?s->next_frame-now:0; s->next_frame+=period; return wait; }
int lift_overlay_auto_boost(const LiftOverlay *s,uint64_t now) { return s->io_last && now>=s->io_last && now-s->io_last<1000000000ull; }
int lift_overlay_apm_want(unsigned mode,int recent_io) { (void)recent_io; return mode==1; }
void lift_overlay_boot_resolution(LiftOverlay *s) { s->resolution_applied=s->config.resolution; }
int lift_overlay_resolution_line(char *dst,size_t n,unsigned pending,unsigned applied) {
 return snprintf(dst,n,"Resolucion < %s >\nPerfil arranque: %s\nrequiere reiniciar%s",pending?"720p fijo":"Original",applied?"720p fijo":"Original",pending!=applied?" (pendiente)":"");
}
int lift_overlay_parse(LiftOverlayConfig *c,const char *text) {
 unsigned h,a,f,r=1000,res=0; int end=0;
 if(sscanf(text,"hud=%u\napm=%u\nfps=%u%n",&h,&a,&f,&end)!=3)return 0;
 const char *tail=text+end; while(*tail=='\n'||*tail==' '||*tail=='\r')++tail;
 if(*tail && !strncmp(tail,"refresh_ms=",11)) {
  int used=0;if(sscanf(tail,"refresh_ms=%u%n",&r,&used)!=1)return 0;tail+=used;
  while(*tail=='\n'||*tail==' '||*tail=='\r')++tail;
 }
 if(*tail) {
  int used=0;if(sscanf(tail,"resolution=%u%n",&res,&used)!=1)return 0;tail+=used;
  while(*tail=='\n'||*tail==' '||*tail=='\r')++tail;
  if(*tail)return 0;
 }
 if(h>2 || a>2 || (f!=30 && f!=40 && f!=50 && f!=60) || (r!=500 && r!=1000 && r!=2000) || res>1)return 0;
 *c=(LiftOverlayConfig){h,a,f,r,res}; return 1;
}
int lift_overlay_format(const LiftOverlayConfig *c,char *dst,size_t n) { return snprintf(dst,n,"hud=%u\napm=%u\nfps=%u\nrefresh_ms=%u\nresolution=%u\n",c->hud,c->apm,c->fps,c->refresh_ms,c->resolution); }
/* Single writer (overlay input thread). Never replace a destination with rename:
 * Horizon rejects that operation. .bak remains the recovery copy across commit
 * and readback, including a boot which itself recovered from .bak. */
/* T3317: coordinator state takes priority over CP prompts and monitor mode.
 * Disk closure is evidence saved, never a comparability decision. */
int lift_overlay_capture_lines(char *out,size_t cap,uint64_t now_ns){
 unsigned phase=lift_capture_phase();if(phase==LIFT_CAPTURE_IDLE)return 0;
 const char *reason=lift_capture_phase_reason();char progress[128]={0};
 switch(phase){
 case LIFT_CAPTURE_OFF:lift_off_bench_text(progress,sizeof progress,now_ns/1000000ull);break;
 case LIFT_CAPTURE_TRANSITION:snprintf(progress,sizeof progress,"Transicion OFF -> conjunta");break;
 case LIFT_CAPTURE_JOINT:snprintf(progress,sizeof progress,"Captura conjunta en curso");break;
 case LIFT_CAPTURE_DRAIN:snprintf(progress,sizeof progress,"Guardando - esperando imagen y archivos");break;
 case LIFT_CAPTURE_CLOSED:snprintf(progress,sizeof progress,"%s",lift_capture_exit_error()?"Captura incompleta - ERROR":"Datos guardados - validez por verificar");break;
 default:snprintf(progress,sizeof progress,"ERROR - captura incompleta");break;
 }
 snprintf(out,cap,"%s\n%.60s%s\n%s",progress,reason?reason:"estado desconocido",lift_capture_exit_error()?" - ERROR":"",lift_capture_exit_error()?lift_capture_exit_error_stage():phase==LIFT_CAPTURE_CLOSED?"Salida automatica":"Una marca - secuencia automatica");
 return 1;
}
/* T3260: optional T3258 provider; mark/poll belong to the session/timer.
 * Weak imports preserve overlays linked without the automatic OFF producer. */
extern int lift_off_bench_active(void) __attribute__((weak));
extern unsigned lift_off_bench_revision(void) __attribute__((weak));
extern void lift_off_bench_text(char *,size_t,uint64_t) __attribute__((weak));
static const char* capture_status_text(void) {
 const char* text=lift_r0v3_status_text?lift_r0v3_status_text():"";
 if(lift_off_bench_active && lift_off_bench_active() && strstr(text,"Marcar tramo [A]"))return "";
 return text;
}
static unsigned autobench_revision(void) {
 return lift_off_bench_active && lift_off_bench_active() && lift_off_bench_revision
  ? lift_off_bench_revision() : 0;
}
static void autobench_append(char *dst,size_t n,uint64_t now_ns) {
 if(!lift_off_bench_active || !lift_off_bench_active() || !lift_off_bench_text)return;
 char raw[128]={0},line[160]={0};lift_off_bench_text(raw,sizeof raw,now_ns/1000000ull);
 const char* measuring="OFF: MIDIENDO ";
 if(!strncmp(raw,measuring,strlen(measuring)))snprintf(line,sizeof line,"Captura en curso %s",raw+strlen(measuring));
 else snprintf(line,sizeof line,"%s",raw);
 size_t used=strlen(dst);
 if(*line && used<n)snprintf(dst+used,n-used,"%s%s",used?"\n":"",line);
 /* Producer completion precedes session/telemetry flush. Only shared closure
  * certifies the final result; the renderer acks its pre-draw revision. */
 used=strlen(dst);
 if(used<n && (autobench_revision() || lift_capture_exit_error()))snprintf(dst+used,n-used,"\nOFF %s",lift_capture_exit_error()?"Incompleta - ERROR E/S":lift_capture_exit_closed()?"Guardada":"Guardando");
}

static int config_error(const char *stage,int error,unsigned rc) {
 if(!error)error=EIO;
#ifdef __SWITCH__
 lift_overlay_log("OVERLAY CONFIG_IO stage=%s errno=%d rc=0x%08x",stage,error,rc);
#else
 fprintf(stderr,"OVERLAY CONFIG_IO stage=%s errno=%d rc=0x%08x\n",stage,error,rc);
#endif
 errno=error; return 0;
}
#ifndef LIFT_CONFIG_COMMIT
#ifdef __SWITCH__
#define LIFT_CONFIG_COMMIT() fsdevCommitDevice("sdmc")
#else
#define LIFT_CONFIG_COMMIT() 0u
#endif
#endif
static int config_commit(const char *stage) {
 unsigned rc=LIFT_CONFIG_COMMIT();
 return rc?config_error(stage,EIO,rc):1;
}
static int config_read(LiftOverlayConfig *c,const char *path,const char *stage) {
 FILE *f=fopen(path,"r"); if(!f)return config_error(stage,errno,0);
 char b[160]; errno=0; size_t n=fread(b,1,sizeof(b)-1,f);
 int error=ferror(f)?(errno?errno:EIO):!feof(f)?(errno?errno:EINVAL):0;
 if(error)config_error(stage,error,0);
 if(fclose(f)!=0) {int e=errno;config_error(stage,e,0);if(!error)error=e;}
 b[n]=0;
 if(!error && (memchr(b,0,n) || !lift_overlay_parse(c,b))) {
  error=EINVAL;config_error(stage,error,0);
 }
 if(error) {errno=error;return 0;}return 1;
}
static int config_remove(const char *path,const char *stage) {
 if(remove(path)==0 || errno==ENOENT)return 1;
 return config_error(stage,errno,0);
}
static int config_rename(const char *from,const char *to,const char *stage) {
 return rename(from,to)==0?1:config_error(stage,errno,0);
}
int lift_overlay_save(const LiftOverlayConfig *c,const char *path) {
 char tmp[512],backup[512],buf[128]; LiftOverlayConfig old,back,check;
 int plen=snprintf(tmp,sizeof tmp,"%s.tmp",path);
 int blen=snprintf(backup,sizeof backup,"%s.bak",path);
 int n=lift_overlay_format(c,buf,sizeof buf);
 if(plen<0 || (size_t)plen>=sizeof tmp || blen<0 || (size_t)blen>=sizeof backup || n<0 || (size_t)n>=sizeof buf)
  return config_error("paths",ENAMETOOLONG,0);
 if(!lift_overlay_parse(&check,buf))return config_error("input",EINVAL,0);
 int primary=config_read(&old,path,"read_primary"), pe=errno;
 if(!primary && pe!=ENOENT && pe!=EINVAL)return 0;
 int recovery=config_read(&back,backup,"read_backup"), be=errno;
 if(!recovery && be!=ENOENT && be!=EINVAL)return 0;
 /* Confirm the currently valid primary BEFORE retiring a previous backup.
  * No rollback or cleanup ever deletes the sole known valid old config. */
 if(primary) {
  if(!config_commit("commit_old") || !config_read(&check,path,"verify_old"))return 0;
  if(memcmp(&check,&old,sizeof old))return config_error("verify_old_value",EIO,0);
  if(!config_remove(backup,"retire_backup"))return 0;
  if(!config_rename(path,backup,"backup_primary"))return 0;
  recovery=1;
 } else if(pe!=ENOENT) {
  if(!recovery)return config_error("no_valid_recovery",EINVAL,0);
  if(!config_remove(path,"retire_invalid_primary"))return 0;
 } else if(!recovery && be!=ENOENT) {
  return config_error("invalid_backup",EINVAL,0);
 }
 FILE *f=fopen(tmp,"w"); if(!f)return config_error("open_tmp",errno,0);
 int ok=1;
 if(fwrite(buf,1,(size_t)n,f)!=(size_t)n)ok=config_error("write_tmp",errno,0);
 if(ok && fflush(f)!=0)ok=config_error("flush_tmp",errno,0);
 if(ok && fsync(fileno(f))!=0)ok=config_error("sync_tmp",errno,0);
 int saved=errno;
 if(fclose(f)!=0) {int e=errno;config_error("close_tmp",e,0);if(ok)saved=e;ok=0;}
 if(!ok) {errno=saved;return 0;}
 if(!config_read(&check,tmp,"verify_tmp"))return 0;
 if(memcmp(&check,c,sizeof check))return config_error("verify_tmp_value",EIO,0);
 if(!config_rename(tmp,path,"publish"))return 0;
 ok=config_commit("commit_new");
 if(ok)ok=config_read(&check,path,"verify_new");
 if(ok && memcmp(&check,c,sizeof check))ok=config_error("verify_new_value",EIO,0);
 if(ok)return 1;
 saved=errno;
 if(recovery) {
  /* Keep .bak in place even if rollback or its commit fails. On restart the
   * loader can recover it without a destructive rename over a destination. */
  if(config_remove(path,"rollback_remove"))config_commit("commit_rollback");
 }
 errno=saved; return 0;
}
int lift_overlay_load(LiftOverlayConfig *c,const char *path) {
 LiftOverlayConfig value;
 if(config_read(&value,path,"load_primary")) {*c=value;return 1;}
 char backup[512];int n=snprintf(backup,sizeof backup,"%s.bak",path);
 if(n<0 || (size_t)n>=sizeof backup)return config_error("load_paths",ENAMETOOLONG,0);
 if(!config_read(&value,backup,"load_backup"))return 0;
 *c=value;return 1;
}

int lift_overlay_format_change(char *out,size_t n,uint64_t ts,const char *option,unsigned old,unsigned value) {return snprintf(out,n,"OVERLAY CHANGE ts=%llu option=%s old=%u new=%u",(unsigned long long)ts,option,old,value);}
int lift_overlay_format_mark(char *dst,size_t n,unsigned marker,uint64_t timestamp) { return snprintf(dst,n,"OVERLAY MARK tramo=%u ts=%llu",marker,(unsigned long long)timestamp); }
#if defined(__SWITCH__) || defined(LIFT_OVERLAY_MARK_TEST)
/* Admission is shared by the runtime and the native full-source input bank. */
int lift_overlay_commit_mark(LiftOverlay* ui,unsigned previous,uint64_t now) {
 if(previous==ui->marker)return 0;
 if(lift_off_bench_active && lift_off_bench_active()) {
  ui->marker=previous;ui->open=0;ui->capture_until_release=1;return 0;
 }
 if(!lift_capture_mark_prepare(ui->marker,now)){ui->marker=previous;return 0;}
 char msg[96];lift_overlay_format_mark(msg,sizeof msg,ui->marker,now);
 lift_overlay_log("%s",msg);if(lift_vc_present_mark)lift_vc_present_mark();
 lift_profile_mark(now/1000000ull);lift_capture_mark_commit();
 if(lift_off_bench_active && lift_off_bench_active()){ui->open=0;ui->capture_until_release=1;}
 return 1;
}
#endif
#ifdef __SWITCH__
#include <switch.h>
#include <stdarg.h>
#include "lift_session.h"
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include "lift_capture_exit.h"
static unsigned g_overlay_closed;
static FILE *g_overlay_log;
void lift_overlay_shutdown(void){g_overlay_closed=1;FILE *f=g_overlay_log;g_overlay_log=0;if(f)lift_capture_io_close_untracked(f);}
void lift_overlay_log(const char *fmt, ...) {
 if(g_overlay_closed)return;
 char text[512]; va_list ap; va_start(ap,fmt); int n=vsnprintf(text,sizeof(text),fmt,ap); va_end(ap); if(n<0)return;
 printf("%s\n",text); fflush(stdout);
 lift_session_log_line(text);
 if(g_overlay_log) { fprintf(g_overlay_log,"%s\n",text); fflush(g_overlay_log); fsync(fileno(g_overlay_log)); }
}
static LiftOverlay g_ui;
void lift_overlay_runtime_filter_pad(uint64_t *buttons,int32_t *lx,int32_t *ly,int32_t *rx,int32_t *ry) {
 lift_overlay_filter_pad(&g_ui,buttons,lx,ly,rx,ry);
}
static LiftOverlay g_present;
static unsigned g_refresh_ms=1000;
unsigned lift_overlay_refresh_ms(void) { return __atomic_load_n(&g_refresh_ms,__ATOMIC_ACQUIRE); }
static unsigned g_hud=1, g_apm, g_fps=60, g_open, g_submenu, g_selected, g_marker, g_revision;
static unsigned g_resolution_pending, g_resolution_applied, g_resolution_error, g_config_save_error;
#include "../../../renderer/base133/layers/01/lift_renderer_settings.h"
static unsigned g_settings_lock;
static LiftRendererRuntimeSettings g_settings;
static void settings_lock(void) {while(__atomic_exchange_n(&g_settings_lock,1,__ATOMIC_ACQUIRE)) {}}
static void settings_unlock(void) {__atomic_store_n(&g_settings_lock,0,__ATOMIC_RELEASE);}
static void settings_publish(void) {
 settings_lock();
 g_settings.size=sizeof(g_settings);g_settings.version=1;++g_settings.revision;
 g_settings.valid|=LRS_FPS_REQUEST|LRS_HUD|LRS_RESOLUTION;
 g_settings.fps_requested=g_ui.config.fps;g_settings.hud=g_ui.config.hud;
 /* Original has no fixed requested dimensions; boot profile is not observation. */
 g_settings.requested_width=g_ui.config.resolution?1280:0;
 g_settings.requested_height=g_ui.config.resolution?720:0;
 g_settings.boot_height=g_resolution_applied?720:0;
 g_settings.config_status=g_ui.config.resolution!=g_resolution_applied?LRS_PENDING:LRS_UNKNOWN;
 settings_unlock();
}
int lift_runtime_renderer_settings_snapshot(LiftRendererRuntimeSettings* out) {
 if(!out||out->size!=sizeof(*out)||out->version!=1)return 0;
 settings_lock();int ready=g_settings.revision!=0;if(ready)*out=g_settings;settings_unlock();return ready;
}
static const char *const config_path=O2O_DATA_ROOT "overlay.cfg";
static void runtime_save(void) {
 int ok=lift_overlay_save(&g_ui.config,config_path);
 LiftOverlayConfig stored;
 if(ok && (!lift_overlay_load(&stored,config_path) || memcmp(&stored,&g_ui.config,sizeof stored))) {errno=EIO;ok=0;}
 int error=ok?0:errno;
 __atomic_store_n(&g_config_save_error,!ok,__ATOMIC_RELEASE);
 lift_overlay_log("OVERLAY CONFIG_SAVE path=%s ok=%d errno=%d pending=%u applied_boot=%u",config_path,ok,error,g_ui.config.resolution,g_resolution_applied);
}
void lift_overlay_resolution_result(int accepted) {__atomic_store_n(&g_resolution_error,!accepted,__ATOMIC_RELEASE);}
unsigned lift_overlay_resolution_mode(void) {return g_resolution_applied;}
static unsigned g_apm_rc, g_apm_active=3;
static uint64_t g_io_bytes, g_last_frame, g_low, g_frame;
static unsigned g_present_lock;
static int g_battery=-1, g_temp=-100000, g_docked=-1;
extern unsigned lift_overlay_shader_count(void) __attribute__((weak));
static uint64_t runtime_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000ull+(uint64_t)t.tv_nsec; }
void lift_overlay_runtime_init(void) {
 lift_overlay_init(&g_ui); lift_overlay_init(&g_present);
 char path[512]; if(lift_session_path(path,sizeof(path),"overlay.log")) g_overlay_log=fopen(path,"a");
 LiftOverlayConfig c; int loaded=lift_overlay_load(&c,config_path); int load_error=loaded?0:errno; if(loaded) g_ui.config=c;
 lift_overlay_log("OVERLAY CONFIG_LOAD path=%s ok=%d errno=%d resolution=%u",config_path,loaded,load_error,g_ui.config.resolution);
 g_ui.config.apm=0;
 lift_overlay_boot_resolution(&g_ui);
 g_resolution_applied=g_ui.resolution_applied;
 settings_publish();
 __atomic_store_n(&g_resolution_pending,g_ui.config.resolution,__ATOMIC_RELEASE);
 lift_overlay_log("RESOLUTION BOOT profile=%s targets_unverified=1",g_resolution_applied?"fixed720":"Original");
 __atomic_store_n(&g_refresh_ms,g_ui.config.refresh_ms,__ATOMIC_RELEASE); __atomic_store_n(&g_hud,g_ui.config.hud,__ATOMIC_RELEASE); __atomic_store_n(&g_apm,g_ui.config.apm,__ATOMIC_RELEASE); __atomic_store_n(&g_fps,g_ui.config.fps,__ATOMIC_RELEASE);
}
uint32_t lift_overlay_runtime_input(uint32_t b,uint64_t now) {
 LiftOverlayConfig old=g_ui.config; unsigned marker=g_ui.marker, selected=g_ui.selected, was_open=g_ui.open, was_submenu=g_ui.submenu; char olddiag[128]={0}; if(was_submenu && lift_overlay_diagnostic_line) lift_overlay_diagnostic_line(selected,olddiag,sizeof olddiag); uint32_t down=b & ~(uint32_t)g_ui.previous;
 uint32_t out=lift_overlay_input(&g_ui,b,now);
 lift_overlay_commit_mark(&g_ui,marker,now);
 if(was_open!=g_ui.open || (g_ui.open && (down&(OVERLAY_UP|OVERLAY_DOWN|OVERLAY_LEFT|OVERLAY_RIGHT|OVERLAY_A|OVERLAY_B)))) __atomic_fetch_add(&g_revision,1,__ATOMIC_RELEASE);
 __atomic_store_n(&g_open,g_ui.open,__ATOMIC_RELEASE); __atomic_store_n(&g_submenu,g_ui.submenu,__ATOMIC_RELEASE); __atomic_store_n(&g_selected,g_ui.selected,__ATOMIC_RELEASE); __atomic_store_n(&g_marker,g_ui.marker,__ATOMIC_RELEASE);
 if(memcmp(&old,&g_ui.config,sizeof(old))) {
  settings_publish();
  __atomic_store_n(&g_refresh_ms,g_ui.config.refresh_ms,__ATOMIC_RELEASE); __atomic_store_n(&g_hud,g_ui.config.hud,__ATOMIC_RELEASE); __atomic_store_n(&g_apm,g_ui.config.apm,__ATOMIC_RELEASE); __atomic_store_n(&g_fps,g_ui.config.fps,__ATOMIC_RELEASE);
  __atomic_store_n(&g_resolution_pending,g_ui.config.resolution,__ATOMIC_RELEASE);
  char change[160];
  if(old.resolution!=g_ui.config.resolution){lift_overlay_format_change(change,sizeof change,now,"Resolucion_requiere_reiniciar",old.resolution,g_ui.config.resolution);lift_overlay_log("%s applied_boot=%u",change,g_resolution_applied);}
  if(old.refresh_ms!=g_ui.config.refresh_ms){lift_overlay_format_change(change,sizeof change,now,"Refresco_monitor_ms",old.refresh_ms,g_ui.config.refresh_ms);lift_overlay_log("%s",change);}
  if(old.hud!=g_ui.config.hud){lift_overlay_format_change(change,sizeof change,now,"Monitor",old.hud,g_ui.config.hud);lift_overlay_log("%s",change);}
  if(old.apm!=g_ui.config.apm){lift_overlay_format_change(change,sizeof change,now,"Energia",old.apm,g_ui.config.apm);lift_overlay_log("%s",change);}
  if(old.fps!=g_ui.config.fps){lift_overlay_format_change(change,sizeof change,now,"Limite",old.fps,g_ui.config.fps);lift_overlay_log("%s",change);}
  runtime_save();
 }
 if(was_open && was_submenu && (selected<4 || selected==8 || selected==9) && (down&(OVERLAY_LEFT|OVERLAY_RIGHT)) && lift_overlay_diagnostic_line) {char newdiag[128]={0};lift_overlay_diagnostic_line(selected,newdiag,sizeof newdiag);lift_overlay_log("OVERLAY CHANGE ts=%llu option=Avanzado_%u old=%s new=%s",(unsigned long long)now,selected,olddiag,newdiag);}
 if(was_open && !was_submenu && selected==5 && (down&OVERLAY_A)) {lift_overlay_log("OVERLAY RESET_DEFAULTS ts=%llu",(unsigned long long)now); runtime_save();}

 return out;
}
void lift_overlay_note_disk_read(size_t bytes) { if(bytes) __atomic_fetch_add(&g_io_bytes,bytes,__ATOMIC_RELAXED); }
uint64_t lift_overlay_disk_read_bytes(void) { return __atomic_load_n(&g_io_bytes,__ATOMIC_RELAXED); }
unsigned lift_overlay_selected_row(void) { return __atomic_load_n(&g_open,__ATOMIC_ACQUIRE) ? __atomic_load_n(&g_selected,__ATOMIC_RELAXED) : (unsigned)-1; }
unsigned lift_overlay_is_open(void) {return __atomic_load_n(&g_open,__ATOMIC_ACQUIRE);}
unsigned lift_overlay_revision(void) { return __atomic_load_n(&g_revision,__ATOMIC_ACQUIRE) ^ (lift_capture_exit_revision()<<24) ^ (lift_capture_exit_closed()?0x40000000u:0) ^ (lift_r0v3_status_revision?lift_r0v3_status_revision():0) ^ autobench_revision(); }
unsigned lift_overlay_hud_mode(void) { return __atomic_load_n(&g_hud,__ATOMIC_ACQUIRE); }
unsigned lift_overlay_apm_mode(void) { return __atomic_load_n(&g_apm,__ATOMIC_ACQUIRE); }
void lift_overlay_set_apm_result(int active,unsigned rc) { __atomic_store_n(&g_apm_active,(unsigned)active,__ATOMIC_RELAXED); __atomic_store_n(&g_apm_rc,rc,__ATOMIC_RELEASE); }
void lift_overlay_present(uint64_t now) {
 unsigned fps=__atomic_load_n(&g_fps,__ATOMIC_ACQUIRE); if(g_present.config.fps!=fps) {g_present.config.fps=fps;g_present.next_frame=0;}
 settings_lock();if(!(g_settings.valid&LRS_FPS_EFFECTIVE)||g_settings.fps_effective!=fps){g_settings.fps_effective=fps;g_settings.valid|=LRS_FPS_EFFECTIVE;++g_settings.revision;}settings_unlock();
 uint64_t wait=lift_overlay_pace(&g_present,now); if(wait){uint64_t token=lf_enter(LF_TIMER);svcSleepThread((s64)wait);lf_leave(token);}
 now=runtime_now(); if(g_last_frame && now>g_last_frame) { lift_overlay_frame(&g_present,now-g_last_frame); } g_last_frame=now;
 /* Only additions per frame; division and sorting occur at monitor cadence. */
 if(g_present.interval_ns >= (uint64_t)lift_overlay_refresh_ms()*1000000ull) {
  __atomic_store_n(&g_frame,g_present.interval_ns/g_present.interval_frames,__ATOMIC_RELAXED);
  __atomic_store_n(&g_low,lift_overlay_low_ns(&g_present),__ATOMIC_RELAXED);
  g_present.interval_ns=0; g_present.interval_frames=0; g_present.count=0; g_present.cursor=0;
 }
    __atomic_store_n(&g_present_lock,0,__ATOMIC_RELEASE);
}
void lift_overlay_get_hud_lines(char *dst,size_t n) {
 if(lift_overlay_capture_lines(dst,n,runtime_now()))return;
 if(!dst||!n)return;
 static uint64_t last_sample, low, frame, gpu_clock;
 static unsigned shaders, cpu, gpu, emc, clkrc;
 static int b=-1,t=-100000,dock=-1;
 uint64_t now=runtime_now();
 if(!last_sample || now-last_sample>=(uint64_t)lift_overlay_refresh_ms()*1000000ull) {
  last_sample=now; low=__atomic_load_n(&g_low,__ATOMIC_RELAXED); frame=__atomic_load_n(&g_frame,__ATOMIC_RELAXED);
  shaders=lift_overlay_shader_count?lift_overlay_shader_count():0;
  b=__atomic_load_n(&g_battery,__ATOMIC_RELAXED); t=__atomic_load_n(&g_temp,__ATOMIC_RELAXED); dock=__atomic_load_n(&g_docked,__ATOMIC_RELAXED);
  extern void lift_perf_clock_format(char *,size_t); char clocks[160]; lift_perf_clock_format(clocks,sizeof clocks);
  (void)sscanf(clocks,"clk_cpu_mhz=%u clk_gpu_mhz=%u clk_emc_mhz=%u clk_rc=0x%x",&cpu,&gpu,&emc,&clkrc);
  gpu_clock=lift_overlay_clk_gpu_mhz();
 }
 unsigned mode=lift_overlay_hud_mode(),open=__atomic_load_n(&g_open,__ATOMIC_ACQUIRE);
 if(!mode && !open) { snprintf(dst,n,"%s\n%s",capture_status_text(),lift_scene_status_text?lift_scene_status_text():""); autobench_append(dst,n,now); return; }
 unsigned fps=__atomic_load_n(&g_fps,__ATOMIC_RELAXED), apm=lift_overlay_apm_mode(),rc=__atomic_load_n(&g_apm_rc,__ATOMIC_ACQUIRE),active=__atomic_load_n(&g_apm_active,__ATOMIC_RELAXED);
 char bat[24],temp[24];
 if(b<0) snprintf(bat,sizeof(bat),"--"); else snprintf(bat,sizeof(bat),"%d%%",b);
 if(t==-100000) snprintf(temp,sizeof(temp),"--"); else snprintf(temp,sizeof(temp),"%dC",t/1000);

 snprintf(dst,n,"%sFPS %.1f %.1fms 1%%LOW %.1f SHADERS(%u)\n%s%s%s%s%s",open?"Menu rapido\n":"",frame?1000000000.0/(double)frame:0.0,(double)frame/1000000.0,low?1000000000.0/(double)low:0.0,shaders,mode==2?(dock<0?"MODE -- ":dock?"DOCK ":"PORTABLE "):"",mode==2?"APM ":"",mode==2?(active==3?"-- ":active==2?"FASTLOAD ":active==1?"TYPE2 ":"NORMAL "):"",mode==2?bat:"",mode==2?temp:"");
 if(mode==2) { size_t used=strlen(dst); if(used<n) snprintf(dst+used,n-used," rc=%08x",rc); }
 { size_t used=strlen(dst); if(used<n)snprintf(dst+used,n-used,"\nCPU %u GPU %u EMC %u MHZ RC %08X",cpu,gpu,emc,clkrc); }
 if(open) {
  extern uint64_t lift_overlay_clk_gpu_mhz(void);
  snprintf(dst,n,"Menu rapido\nFPS %.1f %.1fms GPU %lluMHz BAT %s",frame?1000000000.0/(double)frame:0.0,(double)frame/1000000.0,(unsigned long long)gpu_clock,bat);
  unsigned sel=__atomic_load_n(&g_selected,__ATOMIC_RELAXED), sub=__atomic_load_n(&g_submenu,__ATOMIC_RELAXED); char rows[11+T2624_TRACE][128]={{0}};
  if(!sub){snprintf(rows[0],128,"Monitor < %s >",mode==0?"Oculto":mode==1?"Basico":"Completo");snprintf(rows[1],128,"Energia < %s > rc %08x",apm==0?"Normal":apm==1?"Alto":"Carga",rc);snprintf(rows[2],128,"Limite FPS < %u >",fps);snprintf(rows[3],128,"%s",lift_off_bench_active && lift_off_bench_active()?"Captura en curso":"Marcar tramo [A]");snprintf(rows[4],128,"Avanzado >");snprintf(rows[5],128,"Por defecto [A]");}
  else {static const char *names[]={"Espera GPU","Control texturas","Refresco compute","Limpieza memoria","Shaders color","Volcar informe [A]"};for(unsigned i=0;i<6;i++){char val[96]={0};if(i<5 && lift_overlay_diagnostic_line)lift_overlay_diagnostic_line(i,val,sizeof val);snprintf(rows[i],128,"%s %s",names[i],val);}}
  if(sub)snprintf(rows[6],128,"Refresco del monitor < %s s >",lift_overlay_refresh_ms()==500?"0,5":lift_overlay_refresh_ms()==2000?"2":"1");
  if(sub){char val[96]={0};if(lift_overlay_diagnostic_line)lift_overlay_diagnostic_line(7,val,sizeof val);snprintf(rows[7],128,"Capturar progreso GPU [A] %s",val);}
  if(sub && lift_overlay_diagnostic_line)lift_overlay_diagnostic_line(8,rows[8],128);
  if(sub && lift_overlay_diagnostic_line)lift_overlay_diagnostic_line(9,rows[9],128);
  if(sub)lift_overlay_resolution_line(rows[10],128,__atomic_load_n(&g_resolution_pending,__ATOMIC_ACQUIRE),g_resolution_applied);
  overlay_menu_rows(dst,n,rows,sub,sel);
  size_t used;
  if(__atomic_load_n(&g_config_save_error,__ATOMIC_ACQUIRE)){used=strlen(dst);if(used<n)snprintf(dst+used,n-used,"\nERROR config no guardada; reintente cambio");}
  if(sub && __atomic_load_n(&g_resolution_error,__ATOMIC_ACQUIRE)){used=strlen(dst);if(used<n)snprintf(dst+used,n-used,"\nERROR perfil rechazado; ver log");}
 }
 {const char* scene=lift_scene_status_text?lift_scene_status_text():"";size_t used=strlen(dst);if(*scene&&used<n)snprintf(dst+used,n-used,"\n%s",scene);}
 {const char* capture=capture_status_text();size_t used=strlen(dst);if(*capture&&used<n)snprintf(dst+used,n-used,"\n%s",capture);}
 autobench_append(dst,n,now);
}

int o2o_get_docked_mode(void) {
    return __atomic_load_n(&g_docked, __ATOMIC_RELAXED) ? 1 : 0;
}

void lift_overlay_sample_system(void) {
 static uint64_t last; uint64_t now=runtime_now(); if(last && now-last<1000000000ull)return;last=now;
 int dock=appletGetOperationMode()==AppletOperationMode_Console; __atomic_store_n(&g_docked,dock,__ATOMIC_RELAXED);
 __atomic_store_n(&g_battery,-1,__ATOMIC_RELAXED); __atomic_store_n(&g_temp,-100000,__ATOMIC_RELAXED);
 u32 bat; if(R_SUCCEEDED(psmInitialize())) { if(R_SUCCEEDED(psmGetBatteryChargePercentage(&bat))) __atomic_store_n(&g_battery,(int)bat,__ATOMIC_RELAXED); else __atomic_store_n(&g_battery,-1,__ATOMIC_RELAXED); psmExit(); }
 s32 temp; if(R_SUCCEEDED(tsInitialize())) { if(R_SUCCEEDED(tsGetTemperatureMilliC(TsLocation_Internal,&temp))) __atomic_store_n(&g_temp,temp,__ATOMIC_RELAXED); else __atomic_store_n(&g_temp,-100000,__ATOMIC_RELAXED); tsExit(); }
}
#endif
