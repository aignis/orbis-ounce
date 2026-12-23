/* SPDX-License-Identifier: MIT */
#include "lift_session.h"
#include "lift_capture_exit.h"
#include <stdatomic.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static atomic_uint expected,started,finished,opened,shown,revision,shown_revision,finalized;
static atomic_int first_error,claimed;
static atomic_uint_fast64_t shown_at;
static const char *first_stage="none";
extern void lift_capture_exit_finalize(void) __attribute__((weak));
static void record_error(const char *stage,int cause){
 int zero=0;if(atomic_compare_exchange_strong(&claimed,&zero,1)){
  first_stage=stage;atomic_store_explicit(&first_error,cause?cause:EIO,memory_order_release);
  atomic_fetch_add(&revision,1);atomic_store(&shown,0);
 }
}
int lift_capture_exit_begin(unsigned count){
 if(!count || atomic_load(&expected))return 0;
 atomic_store(&started,0);atomic_store(&finished,0);atomic_store(&opened,0);
 atomic_store(&shown,0);atomic_store(&first_error,0);atomic_store(&claimed,0);first_stage="none";
 atomic_store(&revision,0);atomic_store(&shown_revision,0);atomic_store(&finalized,0);
 atomic_store(&expected,count);return 1;
}
int lift_capture_io_adopt(FILE* f){
 if(!atomic_load(&expected))return 0;atomic_fetch_add(&started,1);
 if(f)atomic_fetch_add(&opened,1);else {record_error("adopt_missing",ENOENT);atomic_fetch_add(&finished,1);}return f!=0;
}
FILE *lift_capture_io_open(const char *path,const char *mode){
 FILE *f;
#ifdef LIFT_CAPTURE_EXIT_TEST
 if(getenv("T3173_FULL") && strstr(path,".profile.json"))f=fopen("/dev/full","w");else
#endif
 f=fopen(path,mode);
 int cause=errno;
 if(atomic_load(&expected)){
  atomic_fetch_add(&started,1);
  if(f)atomic_fetch_add(&opened,1);
  else {record_error("open",cause);atomic_fetch_add(&finished,1);}
 }
 return f;
}
int lift_capture_io_close_untracked(FILE *f){
 if(!f)return EOF;
 int rc=0;
 if(ferror(f)){record_error("write",errno);rc=EOF;}
 if(fflush(f)){record_error("flush",errno);rc=EOF;}
 if(fsync(fileno(f))){record_error("sync",errno);rc=EOF;}
 if(fclose(f)){record_error("close",errno);rc=EOF;}
 return rc;
}
int lift_capture_exit_active(void){return atomic_load(&expected)!=0;}
int lift_capture_exit_error(void){return atomic_load_explicit(&first_error,memory_order_acquire);}
const char *lift_capture_exit_error_stage(void){if(!lift_capture_exit_error())return "none";return first_stage;}
int lift_capture_exit_closed(void){unsigned n=atomic_load(&expected);return n && atomic_load(&started)==n && atomic_load(&finished)==n && !atomic_load(&opened);}
const char *lift_capture_exit_text(void){
 if(!atomic_load(&expected))return "";
 if(!lift_capture_exit_closed())return "CP: CERRANDO - escritura pendiente";
 return lift_capture_exit_error()?"CP: ERROR E/S - fallo de captura; salida automatica":"CP: CERRADO - resultado listo; salida automatica";
}
unsigned lift_capture_exit_revision(void){return atomic_load(&revision);}
void lift_capture_exit_presented_revision(uint64_t now,unsigned rev){
 if(!lift_capture_exit_closed()||rev!=atomic_load(&revision))return;
 if(!atomic_load(&shown)||atomic_load(&shown_revision)!=rev){atomic_store(&shown_at,now);atomic_store(&shown_revision,rev);atomic_store(&shown,1);}
}
/* Compatibility for serialized callers. New HUDs carry revision from text draw. */
void lift_capture_exit_presented(uint64_t now){lift_capture_exit_presented_revision(now,lift_capture_exit_revision());}
int lift_capture_exit_poll(uint64_t now){
 if(!lift_capture_exit_closed())return 0;
 unsigned zero=0;
 if(atomic_compare_exchange_strong(&finalized,&zero,1)){
  if(lift_capture_exit_finalize)lift_capture_exit_finalize();
  else lift_capture_ppm_finalize();
  atomic_store(&finalized,2);
 }
 if(atomic_load(&finalized)!=2||!atomic_load(&shown)||atomic_load(&shown_revision)!=atomic_load(&revision))return 0;
 uint64_t start=atomic_load(&shown_at);return now>=start && now-start>=2000;
}

void lift_capture_io_report(const char *stage,int cause){record_error(stage,cause);}
int lift_capture_fd_close(int fd,const char *stage){
 if(fd<0)return 0;
 int rc=0;
 if(fsync(fd)){record_error(stage,errno);rc=-1;}
 if(close(fd)){record_error(stage,errno);rc=-1;}
 return rc;
}
int lift_capture_io_close(FILE *f){
 int rc=lift_capture_io_close_untracked(f);
 if(f && atomic_load(&expected)){atomic_fetch_sub(&opened,1);atomic_fetch_add(&finished,1);}
 return rc;
}

void lift_capture_io_fail(const char *stage,int cause){record_error(stage,cause);if(atomic_load(&expected)){atomic_fetch_add(&started,1);atomic_fetch_add(&finished,1);}}

/* T4232: PPM P6 (640x360) frame snapshots without scheduler.Finish(). */
#define PPM_TRAMO_SLOTS 3u
#define PPM_STATE_SLOTS 5u
#define PPM_OUT_W 640u
#define PPM_OUT_H 360u
#define PPM_PREALLOC_BYTES (1920u * 1080u * 4u)

typedef struct {
 unsigned char *buf;
 size_t cap;
 uint32_t w,h;
 unsigned fmt;
 uint64_t seq;
 int requested,in_flight,ready,dumped;
 char tag[48];
} PpmSlot;

static PpmSlot ppm_tramo[PPM_TRAMO_SLOTS];
static PpmSlot ppm_state[PPM_STATE_SLOTS];
static unsigned ppm_state_count;
static uint64_t ppm_state_seq;
static atomic_flag ppm_lock=ATOMIC_FLAG_INIT;
static atomic_uint ppm_prepared,ppm_finalized,ppm_state_pending,ppm_tramo_done_mask;

static void ppm_acquire(void){while(atomic_flag_test_and_set_explicit(&ppm_lock,memory_order_acquire)){}}
static void ppm_release(void){atomic_flag_clear_explicit(&ppm_lock,memory_order_release);}

static void sanitize_tag(const char *src,char *dst,size_t cap){
 if(!cap)return;
 if(!src||!*src){snprintf(dst,cap,"unknown");return;}
 size_t j=0;
 for(size_t i=0;src[i]&&j+1<cap;i++){
  unsigned char c=(unsigned char)src[i];
  if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-')dst[j++]=(char)c;
  else dst[j++]='_';
 }
 dst[j]=0;if(!j)snprintf(dst,cap,"unknown");
}

void lift_capture_ppm_prepare(void){
 unsigned zero=0;
 if(!atomic_compare_exchange_strong(&ppm_prepared,&zero,1))return;
 ppm_acquire();
 for(unsigned i=0;i<PPM_TRAMO_SLOTS;i++){
  if(!ppm_tramo[i].buf){ppm_tramo[i].buf=(unsigned char*)malloc(PPM_PREALLOC_BYTES);if(ppm_tramo[i].buf)ppm_tramo[i].cap=PPM_PREALLOC_BYTES;}
 }
 for(unsigned i=0;i<PPM_STATE_SLOTS;i++){
  if(!ppm_state[i].buf){ppm_state[i].buf=(unsigned char*)malloc(PPM_PREALLOC_BYTES);if(ppm_state[i].buf)ppm_state[i].cap=PPM_PREALLOC_BYTES;}
 }
 ppm_release();
}

void lift_capture_state_snapshot(const char *tag){
 if(atomic_load_explicit(&ppm_finalized,memory_order_acquire))return;
 char clean[48];sanitize_tag(tag,clean,sizeof clean);
 ppm_acquire();
 int idx=-1;
 for(unsigned i=0;i<ppm_state_count;i++){
  if(strcmp(ppm_state[i].tag,clean)==0){idx=(int)i;break;}
 }
 if(idx<0){
  if(ppm_state_count<PPM_STATE_SLOTS){
   idx=(int)ppm_state_count++;
  }else if(strcmp(clean,"normandy_mark")==0||strcmp(clean,"carga_fallida")==0){
   idx=(int)(PPM_STATE_SLOTS-1u);
  }
 }
 if(idx>=0){
  PpmSlot *s=&ppm_state[idx];
  snprintf(s->tag,sizeof s->tag,"%s",clean);
  s->seq=++ppm_state_seq;
  s->requested=1;
  s->in_flight=0;
  atomic_store_explicit(&ppm_state_pending,1,memory_order_release);
 }
 ppm_release();
}

#ifdef LIFT_PROFILE_ME2
static void ppm_downscale_640x360(const unsigned char *src,uint32_t w,uint32_t h,unsigned fmt,unsigned char *dst);
static _Atomic unsigned me2_frame_req_count;
static _Atomic unsigned me2_frame_present_count;
static const unsigned me2_frame_targets[8] = {30u, 120u, 250u, 400u, 550u, 700u, 900u, 1200u};
static void me2_dump_ppm_immediate(const char *path, const void *pixels, uint32_t w, uint32_t h, unsigned fmt_kind) {
 unsigned char *scratch = (unsigned char *)malloc((size_t)PPM_OUT_W * PPM_OUT_H * 3u);
 if (!scratch) return;
 ppm_downscale_640x360((const unsigned char *)pixels, w, h, fmt_kind, scratch);
 unsigned bmin = 255u, bmax = 0u, bnz = 0u, btot = 0u;
 uint64_t sr = 0, sg = 0, sb = 0;
 for (uint32_t y = 60u; y < PPM_OUT_H; ++y) {
  const unsigned char *row = scratch + (size_t)y * PPM_OUT_W * 3u;
  for (uint32_t x = 0u; x < PPM_OUT_W; ++x) {
   unsigned r = row[x * 3u + 0u], g = row[x * 3u + 1u], b = row[x * 3u + 2u];
   unsigned mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
   unsigned mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
   if (mn < bmin) bmin = mn;
   if (mx > bmax) bmax = mx;
   if (mx > 0u) ++bnz;
   sr += r; sg += g; sb += b;
   ++btot;
  }
 }
 FILE *f = fopen(path, "wb");
 int ok = 0;
 if (f) {
  size_t payload = (size_t)PPM_OUT_W * PPM_OUT_H * 3u;
  ok = (fprintf(f, "P6\n%u %u\n255\n", PPM_OUT_W, PPM_OUT_H) > 0) &&
       (fwrite(scratch, 1, payload, f) == payload) &&
       (fflush(f) == 0) && (fsync(fileno(f)) == 0);
  if (fclose(f) != 0) ok = 0;
 }
 free(scratch);
 extern void me2_rlog_line(const char *s) __attribute__((weak));
 if (me2_rlog_line) {
  char line[256];
  snprintf(line, sizeof line,
           "ME2_PPM_DUMP path=%s src=%ux%u dst=%ux%u ok=%d fmt=%u below=%u..%u nz=%u/%u mean=%llu,%llu,%llu",
           path, w, h, PPM_OUT_W, PPM_OUT_H, ok, fmt_kind, bmin, bmax, bnz, btot,
           (unsigned long long)(btot ? sr / btot : 0),
           (unsigned long long)(btot ? sg / btot : 0),
           (unsigned long long)(btot ? sb / btot : 0));
  me2_rlog_line(line);
 }
}
#endif

int lift_capture_ppm_peek(uint64_t now_ns,uint64_t mark_ns,unsigned phase,LiftCapturePpmRequest *out){
 if(!out||atomic_load_explicit(&ppm_finalized,memory_order_acquire))return 0;
 static const uint64_t thresholds[PPM_TRAMO_SLOTS]={20000000000ull,40000000000ull,55000000000ull};
 static const char *const tramo_tags[PPM_TRAMO_SLOTS]={"20s","40s","55s"};
 int want_tramo=0;
#ifdef LIFT_PROFILE_ME2
 {
  unsigned n = atomic_load_explicit(&me2_frame_req_count, memory_order_relaxed);
  if (n < 8u) {
   unsigned p = atomic_fetch_add_explicit(&me2_frame_present_count, 1u, memory_order_relaxed) + 1u;
   if (p >= me2_frame_targets[n]) {
    out->kind = LIFT_PPM_KIND_TRAMO;
    out->index = n % 3u;
    out->seq = me2_frame_targets[n];
    snprintf(out->tag, sizeof out->tag, "me2f%u", me2_frame_targets[n]);
    return 1;
   }
  }
 }
#endif
 if(mark_ns&&(phase==0u||phase==1u)&&now_ns>=mark_ns){
  unsigned done=atomic_load_explicit(&ppm_tramo_done_mask,memory_order_relaxed);
  uint64_t elapsed=now_ns-mark_ns;
  for(unsigned k=0;k<PPM_TRAMO_SLOTS;k++){
   if(!(done&(1u<<k))&&elapsed>=thresholds[k]){want_tramo=1;break;}
  }
 }
 int want_state=atomic_load_explicit(&ppm_state_pending,memory_order_acquire)!=0;
 if(!want_tramo&&!want_state)return 0;
 int found=0;
 ppm_acquire();
 if(want_tramo){
  uint64_t elapsed=now_ns-mark_ns;
  for(unsigned k=0;k<PPM_TRAMO_SLOTS;k++){
   if(!ppm_tramo[k].requested&&!ppm_tramo[k].in_flight&&!ppm_tramo[k].ready&&elapsed>=thresholds[k]){
    out->kind=LIFT_PPM_KIND_TRAMO;out->index=k;out->seq=0;
    snprintf(out->tag,sizeof out->tag,"%s",tramo_tags[k]);
    found=1;break;
   }
  }
 }
 if(!found&&want_state){
  int best=-1;uint64_t best_seq=UINT64_MAX;unsigned any_left=0;
  for(unsigned i=0;i<ppm_state_count;i++){
   if(ppm_state[i].requested){
    any_left=1;
    if(!ppm_state[i].in_flight&&ppm_state[i].seq<best_seq){best=(int)i;best_seq=ppm_state[i].seq;}
   }
  }
  if(!any_left)atomic_store_explicit(&ppm_state_pending,0,memory_order_release);
  if(best>=0){
   out->kind=LIFT_PPM_KIND_STATE;out->index=(unsigned)best;out->seq=ppm_state[best].seq;
   snprintf(out->tag,sizeof out->tag,"%s",ppm_state[best].tag);
   found=1;
  }
 }
 ppm_release();
 return found;
}

void lift_capture_ppm_commit_request(const LiftCapturePpmRequest *req){
 if(!req)return;
 ppm_acquire();
 if(req->kind==LIFT_PPM_KIND_TRAMO&&req->index<PPM_TRAMO_SLOTS){
  ppm_tramo[req->index].requested=1;ppm_tramo[req->index].in_flight=1;
  atomic_fetch_or_explicit(&ppm_tramo_done_mask,1u<<req->index,memory_order_release);
#ifdef LIFT_PROFILE_ME2
  atomic_fetch_add_explicit(&me2_frame_req_count, 1u, memory_order_release);
#endif
 }else if(req->kind==LIFT_PPM_KIND_STATE&&req->index<ppm_state_count){
  ppm_state[req->index].in_flight=1;
 }
 ppm_release();
}

void lift_capture_ppm_store(const LiftCapturePpmRequest *req,const void *pixels,uint32_t w,uint32_t h,unsigned fmt_kind){
 if(!req||!pixels||!w||!h||w>8192u||h>8192u)return;
#ifdef LIFT_PROFILE_ME2
 if (req->kind == LIFT_PPM_KIND_TRAMO && req->seq > 0u) {
  char mpath[64];
  snprintf(mpath, sizeof mpath, "sdmc:/me2/me2-frame%u.ppm", (unsigned)req->seq);
  me2_dump_ppm_immediate(mpath, pixels, w, h, fmt_kind);
 }
#endif
 size_t bytes=(size_t)w*h*4u;
 ppm_acquire();
 PpmSlot *s=NULL;
 if(req->kind==LIFT_PPM_KIND_TRAMO&&req->index<PPM_TRAMO_SLOTS)s=&ppm_tramo[req->index];
 else if(req->kind==LIFT_PPM_KIND_STATE&&req->index<ppm_state_count)s=&ppm_state[req->index];
 if(s){
  if(s->cap<bytes){
   unsigned char *nb=(unsigned char*)realloc(s->buf,bytes);
   if(nb){s->buf=nb;s->cap=bytes;}
  }
  if(s->buf&&s->cap>=bytes){
   memcpy(s->buf,pixels,bytes);
   s->w=w;s->h=h;s->fmt=fmt_kind;s->ready=1;
  }
  if(req->kind==LIFT_PPM_KIND_TRAMO){
   s->in_flight=0;
  }else{
   s->in_flight=0;
   if(s->seq==req->seq)s->requested=0;
   unsigned any_left=0;
   for(unsigned i=0;i<ppm_state_count;i++)if(ppm_state[i].requested){any_left=1;break;}
   if(!any_left)atomic_store_explicit(&ppm_state_pending,0,memory_order_release);
  }
 }
 ppm_release();
}

static inline void ppm_decode_pixel(const unsigned char *src,size_t idx,unsigned fmt,uint8_t *r,uint8_t *g,uint8_t *b){
 const unsigned char *p=src+idx*4u;
 if(fmt==LIFT_PPM_FMT_BGRA8){*b=p[0];*g=p[1];*r=p[2];}
 else if(fmt==LIFT_PPM_FMT_A2R10G10B10){
  uint32_t v=(uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
  *r=(uint8_t)(((v>>20)&0x3FFu)>>2);*g=(uint8_t)(((v>>10)&0x3FFu)>>2);*b=(uint8_t)((v&0x3FFu)>>2);
 }else{*r=p[0];*g=p[1];*b=p[2];}
}

static void ppm_downscale_640x360(const unsigned char *src,uint32_t w,uint32_t h,unsigned fmt,unsigned char *dst){
 for(uint32_t dy=0;dy<PPM_OUT_H;dy++){
  uint32_t y0=(uint32_t)(((uint64_t)dy*h)/PPM_OUT_H);
  uint32_t y1=(uint32_t)(((uint64_t)(dy+1u)*h)/PPM_OUT_H);
  if(y1<=y0)y1=y0+1u;
  if(y1>h)y1=h;
  for(uint32_t dx=0;dx<PPM_OUT_W;dx++){
   uint32_t x0=(uint32_t)(((uint64_t)dx*w)/PPM_OUT_W);
   uint32_t x1=(uint32_t)(((uint64_t)(dx+1u)*w)/PPM_OUT_W);
   if(x1<=x0)x1=x0+1u;
   if(x1>w)x1=w;
   uint32_t sr=0,sg=0,sb=0,cnt=0;
   for(uint32_t sy=y0;sy<y1;sy++){
    size_t row=(size_t)sy*w;
    for(uint32_t sx=x0;sx<x1;sx++){
     uint8_t r,g,b;ppm_decode_pixel(src,row+sx,fmt,&r,&g,&b);
     sr+=r;sg+=g;sb+=b;cnt++;
    }
   }
   size_t out_idx=((size_t)dy*PPM_OUT_W+dx)*3u;
   dst[out_idx+0u]=(uint8_t)(sr/cnt);
   dst[out_idx+1u]=(uint8_t)(sg/cnt);
   dst[out_idx+2u]=(uint8_t)(sb/cnt);
  }
 }
}

static void ppm_dump_slot(PpmSlot *s,const char *filename,unsigned char *rgb_scratch){
 if(!s||!s->ready||s->dumped||!s->buf||!rgb_scratch)return;
 s->dumped=1;
 char path[512];
 if(!lift_session_path(path,sizeof path,filename))return;
 ppm_downscale_640x360(s->buf,s->w,s->h,s->fmt,rgb_scratch);
 FILE *f=fopen(path,"wb");
 int ok=0;
 if(f){
  size_t payload=(size_t)PPM_OUT_W*PPM_OUT_H*3u;
  ok=(fprintf(f,"P6\n%u %u\n255\n",PPM_OUT_W,PPM_OUT_H)>0)&&
     (fwrite(rgb_scratch,1,payload,f)==payload)&&
     (fflush(f)==0)&&(fsync(fileno(f))==0);
  if(fclose(f)!=0)ok=0;
 }
 char line[256];
 snprintf(line,sizeof line,"PPM_CAPTURE_DUMP file=%s src=%ux%u dst=%ux%u ok=%d",filename,s->w,s->h,PPM_OUT_W,PPM_OUT_H,ok);
 lift_session_log_line(line);
}

void lift_capture_ppm_finalize(void){
 unsigned zero=0;
 if(!atomic_compare_exchange_strong(&ppm_finalized,&zero,1))return;
 static const char *const tramo_files[PPM_TRAMO_SLOTS]={"cap-30s.ppm","cap-60s.ppm","cap-90s.ppm"};
 ppm_acquire();
 unsigned char *scratch=(unsigned char*)malloc((size_t)PPM_OUT_W*PPM_OUT_H*3u);
 for(unsigned i=0;i<PPM_TRAMO_SLOTS;i++){
  if(scratch)ppm_dump_slot(&ppm_tramo[i],tramo_files[i],scratch);
  free(ppm_tramo[i].buf);ppm_tramo[i].buf=NULL;ppm_tramo[i].cap=0;
 }
 for(unsigned i=0;i<PPM_STATE_SLOTS;i++){
  if(i<ppm_state_count&&scratch&&ppm_state[i].ready){
   char fname[96];snprintf(fname,sizeof fname,"cap-estado-%s.ppm",ppm_state[i].tag);
   ppm_dump_slot(&ppm_state[i],fname,scratch);
  }
  free(ppm_state[i].buf);ppm_state[i].buf=NULL;ppm_state[i].cap=0;
 }
 free(scratch);
 ppm_release();
}
