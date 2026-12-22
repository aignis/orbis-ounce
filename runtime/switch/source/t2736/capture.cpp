#include "../lift_capture_clock.h"
#include "t3077_admission.h"
#include "t3018_profile.h"
#include "t3147_capture.h"
#include "t3157_hooks.h"
#include "../lift_joint_capture.h"
#include "../lift_capture_context.h"
#include "../lift_capture_exit.h"
extern "C" int lift_capture_present_trace_adopt(void);
extern "C" void lift_vc_present_close(void);
extern "C" uint64_t r0seg_generation_value(void);
// SPDX-License-Identifier: MIT
#include "t2736_hooks.h"
#include "v2_primitives.h"
#include <atomic>
#include <mutex>
#include <array>
#include <thread>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#ifndef R0V3_SOURCE_COMMIT
#define R0V3_SOURCE_COMMIT "UNSPECIFIED"
#endif
extern "C" int lift_session_path(char*,size_t,const char*) __attribute__((weak));
namespace {
constexpr size_t Cells=256,Chunk=65536,MaxSource=16*1024*1024;
struct Cell {std::atomic<uint64_t> seq{};R0V3Event e{};uint64_t id{},offset{},total{};size_t n{};unsigned char bytes[Chunk];};
std::array<Cell,Cells> cells;
std::atomic<uint64_t> head{},tail{},ids{},calls{},frames{},lost_chunks{};
std::atomic<unsigned> enabled{},failure{};
std::atomic<bool> closing{};
// Visible state: 0 OFF, 1 active, 2 draining, 3 closed prefix, 4 acknowledged,
// 5 bad config, 6 arm failure, 256+capture failure. CP only stores atomics.
std::atomic<unsigned> visible{};
std::atomic<bool> settled{true};
std::atomic<bool> admission_request{},sequence_cancelled{};
std::atomic<bool> transition_rebased{};
bool explicit_admission_arm=false;
// Only the serialized presentation API publishes metadata. CP publishes selected
// with release after filling its slot; it never takes this mutex or logs.
std::mutex arm_mutex;
LiftCaptureArm arm_snapshot{};
void arm_result(unsigned state,int config,int mode,int error){
 std::lock_guard<std::mutex> lock(arm_mutex);
 if(arm_snapshot.state==LIFT_ARM_CONSUMED){
  arm_snapshot.config=config;arm_snapshot.mode=mode;arm_snapshot.error=error;
  arm_snapshot.state=state;
 }
}
std::atomic<bool> joint_started{},joint_end_requested{},joint_tail_seen{};
std::atomic<uint64_t> joint_cuts{};
std::atomic<uint64_t> joint_done3_cuts{UINT64_MAX};

struct TicketCapture {
 std::atomic<bool> manual{},waiting{},started{};
 std::atomic<unsigned> selected{},completed{};
 struct Slot {std::atomic<uint64_t> ticket{};unsigned expected{},bound{};uint64_t tasks[256]{};std::atomic<bool> done{};} slots[3];
 std::string path;
} ticket_capture;
int slot_for(uint64_t t){if(!t)return -1;for(unsigned i=0;i<ticket_capture.selected.load(std::memory_order_acquire);++i)if(ticket_capture.slots[i].ticket.load(std::memory_order_acquire)==t)return i;return -1;}

#ifdef R0V3_TEST
std::atomic<bool> hold{};
#endif
Fv2Hash prefix;
std::thread worker;FILE* file{};std::string partial;uint64_t epoch{},disk_limit{},written_bytes{},written{},discarded{};
void fail(unsigned why){unsigned zero=0;if(failure.compare_exchange_strong(zero,why)){visible.store(256+why,std::memory_order_release);lift_capture_io_report("cp_capture",int(why));}enabled.store(0,std::memory_order_release);closing=true;}
void joint_begin_capture(){joint_cuts=0;joint_done3_cuts=UINT64_MAX;joint_end_requested=false;joint_tail_seen=false;lift_joint_begin(epoch);joint_started=true;}
void joint_cut_capture(){if(joint_started)lift_joint_cut(epoch,joint_cuts.fetch_add(1));}
bool joint_cut_ready(){return joint_cuts.load()>=4&&joint_done3_cuts.load()!=UINT64_MAX&&joint_cuts.load()>joint_done3_cuts.load();}
void joint_end_capture(bool force=false){
 if(!force&&ticket_capture.manual&&!failure.load()&&ticket_capture.completed==3&&!joint_cut_ready())return;
 if(joint_started&&!joint_end_requested.exchange(true)){lift_joint_end();lift_vc_present_close();}
}
void finish_tickets(){
 while(!closing.load()||calls.load())std::this_thread::sleep_for(std::chrono::milliseconds(1));
 if(sequence_cancelled&&!ticket_capture.started){settled.store(true,std::memory_order_release);return;}
 while(ticket_capture.started&&!failure.load()&&!sequence_cancelled&&!joint_cut_ready())std::this_thread::sleep_for(std::chrono::milliseconds(1));
 while(calls.load())std::this_thread::sleep_for(std::chrono::milliseconds(1));
 enabled=false;joint_end_capture();if(failure.load()||ticket_capture.completed!=3)r0seg_abort();r0p_end();r0seg_end();r0x_export(ticket_capture.path.c_str(),failure.load()||ticket_capture.completed!=3);
 bool ok=!failure.load()&&ticket_capture.completed==3&&ticket_capture.selected==3&&r0p_closed_ok()&&r0s_closed_ok()&&r0seg_closed_ok()&&r0x_closed_ok();
 FILE* receipt=lift_capture_io_open((ticket_capture.path+".tickets.json").c_str(),"wx");bool io_ok=receipt;
 if(receipt){fprintf(receipt,"{\"schema\":1,\"capture_id\":%llu,\"completed\":%u,\"tickets\":[",(unsigned long long)epoch,ticket_capture.completed.load());for(unsigned i=0;i<ticket_capture.selected;++i){auto& slot=ticket_capture.slots[i];fprintf(receipt,"%s{\"ticket\":%llu,\"expected_bindings\":%u,\"bindings\":%u,\"done\":%s}",i?",":"",(unsigned long long)slot.ticket.load(),slot.expected,slot.bound,slot.done?"true":"false");}fprintf(receipt,"]}\n");io_ok=lift_capture_io_close(receipt)==0;}
 ok=ok&&io_ok;
 if(!ok){unsigned zero=0;failure.compare_exchange_strong(zero,11);}
 visible=ok?9:256+failure.load();settled.store(true,std::memory_order_release);lift_capture_image_ready();
}
const char* reason(unsigned n){switch(n){case 0:return "frame3_CP_prefix_only";case 1:return "queue_capacity";case 2:return "producer_contention";case 3:return "SD_budget";case 4:return "SD_IO";case 5:return "source_bound";case 6:return "invalid_PM4_header";case 7:return "truncated_PM4";case 8:return "backend_error";case 10:return "shutdown_before_frame3";default:return "unknown_error";}}
bool write_record(const R0V3Event& e,uint64_t seq,uint64_t id,uint64_t offset,uint64_t total,const void* bytes,size_t n){
 unsigned char h[160]{};fv2_put(h,e.kind,4);fv2_put(h+4,e.route,4);
 const uint64_t values[]={seq,id,epoch,e.source,e.task,e.stream,e.ticket,e.address,e.va,e.count,e.aux,offset,total,n};
 for(unsigned i=0;i<14;++i)fv2_put(h+8+i*8,values[i],8);
 fv2_put(h+120,1,8);fv2_sha(bytes,n,h+128);
 if(fwrite(h,1,sizeof h,file)!=sizeof h || (n&&fwrite(bytes,1,n,file)!=n)){fail(4);return false;}
 fv2_hash_add(&prefix,h,sizeof h);fv2_hash_add(&prefix,bytes,n);written_bytes+=sizeof h+n;return true;
}
void run(){
 for(;;){
#ifdef R0V3_TEST
  if(hold.load()){std::this_thread::sleep_for(std::chrono::milliseconds(1));continue;}
#endif
  uint64_t pos=head.load();auto& c=cells[pos%Cells];
  if(c.seq.load(std::memory_order_acquire)==pos+1){
   if(written_bytes+160+c.n>disk_limit-512){++discarded;fail(3);}
   else if(failure.load()==4)++discarded;
   else if(write_record(c.e,pos+1,c.id,c.offset,c.total,c.bytes,c.n))++written;
   else ++discarded;
   c.seq.store(pos+Cells,std::memory_order_release);head.store(pos+1);continue;
  }
  if(closing.load()&&!calls.load()&&head.load()==tail.load())break;
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
 }
 joint_end_capture();
 unsigned char end[128]{};fv2_hash_end(prefix,end+96);fv2_put(end,failure.load(),8);fv2_put(end+8,tail.load(),8);fv2_put(end+16,written,8);fv2_put(end+24,discarded+lost_chunks.load(),8);fv2_put(end+32,ids.load(),8);fv2_put(end+40,frames.load(),8);std::snprintf((char*)end+48,48,"%s",reason(failure.load()));
 R0V3Event e{};e.kind=RV_END;bool footer_ok=write_record(e,head.load()+1,0,0,sizeof end,end,sizeof end);
 if(fflush(file)||fsync(fileno(file)))failure.store(4);
 if(fclose(file))failure.store(4);file=nullptr;
 r0seg_end(); // Writer-side snapshot; any still-running CP segment remains explicitly partial.
 const unsigned why=failure.load();
 const bool closed=footer_ok&&!why&&!discarded&&!lost_chunks.load()&&written==tail.load()&&frames.load()>=3;
 visible.store(closed?3:256+(why?why:8),std::memory_order_release);
 settled.store(true,std::memory_order_release);
 // Always .partial: CP diagnostic prefix never attests full Vulkan replay coverage.
 std::fprintf(stderr,"R0V3 CLOSED %s reason=%s chunks=%llu dropped=%llu\n",partial.c_str(),reason(failure.load()),(unsigned long long)written,(unsigned long long)discarded);
}
}
extern "C" int lift_r0v3_ticket_capture() noexcept {return ticket_capture.manual;}
extern "C" uint64_t lift_r0v3_done3_cut_count() noexcept {return joint_done3_cuts.load();}
extern "C" int lift_r0v3_ticket_allowed(uint64_t t) noexcept {return !ticket_capture.manual||(enabled.load(std::memory_order_acquire)&&slot_for(t)>=0);}
extern "C" void lift_r0v3_admit(uint64_t t,unsigned expected) noexcept {
 struct Call{Call(){++calls;}~Call(){--calls;}} guard;
 if(sequence_cancelled||!lift_capture_mark_ready()||!ticket_capture.manual||closing||(!ticket_capture.waiting&&!enabled))return;
 const unsigned i=ticket_capture.selected.load();if(i>=3)return;
 if(!t||!expected||expected>256||slot_for(t)>=0){fail(12);return;}
 if(ticket_capture.waiting.exchange(false)){
  if(sequence_cancelled)return;
  if(!lift_capture_mark_ready()||!lift_capture_joint_streams_begin()){fail(15);return;}lift_capture_present_trace_adopt();
  joint_begin_capture();r0p_begin(ticket_capture.path.c_str());r0seg_begin(ticket_capture.path.c_str(),1);if(r0seg_generation_value()!=lift_capture_reserved_generation()){fail(15);return;}ticket_capture.started=true;enabled.store(1,std::memory_order_release);visible=1;
 }
 auto& slot=ticket_capture.slots[i];slot.expected=expected;slot.bound=0;slot.done=false;slot.ticket.store(t,std::memory_order_release);ticket_capture.selected.store(i+1,std::memory_order_release);
}
extern "C" unsigned lift_r0v3_status_revision(){return (visible.load()<<16)^(ticket_capture.completed.load()<<8)^failure.load();}
extern "C" const char* lift_r0v3_status_text(){
 if(lift_capture_exit_active()&&lift_capture_exit_error()){thread_local char failure_text[192];snprintf(failure_text,sizeof failure_text,"Captura incompleta - %u/3\n%s (error %d)",ticket_capture.completed.load(),lift_capture_exit_error_stage(),lift_capture_exit_error());return failure_text;}


 if(ticket_capture.manual){
  thread_local char text[160];unsigned n=ticket_capture.completed.load(),v=visible.load();
  if(v==10)return "Captura ARMADA - esperando admision";
  if(n==3&&(v==1||v==2||v==9)&&!joint_cut_ready())return "Guardando - 3/3 - esperando corte final";
  if(n==3&&(v==1||v==2||v==9)&&!lift_capture_exit_closed())return "Guardando - 3/3 - escritores pendientes";
  if(v==1||v==2){snprintf(text,sizeof text,"Captura en curso - %u/3%s",n,v==2?" - guardando":"");return text;}
  if(v==9){
   if(n!=3||ticket_capture.selected!=3||failure.load()||!r0p_closed_ok()||!r0s_closed_ok()||!r0seg_closed_ok()||!r0x_closed_ok())return "Captura incompleta - totales no validos";
   if(!joint_cut_ready()||!lift_capture_exit_closed())return "Guardando - cierre conjunto pendiente";
   return "Captura guardada - 3/3";
  }
  if(v>=256){snprintf(text,sizeof text,"Captura incompleta - %u/3 - %s",n,failure==10?"corte antes del cierre":failure==12?"binding invalido":failure==13?"lectura CPU invalida":failure==11?"escritura o intervalos invalidos":"perdida o error");return text;}
 }

 switch(visible.load(std::memory_order_acquire)){
 case 0:return "CP: OFF - Marcar tramo [A]: solicitar captura";
 case 8:return "CP: ADMISION LISTA - cargar Normandy \nMarcar tramo [A]: iniciar con JSON de escena";
 case 1:return "CP: ACTIVO - prefijo diagnostico";
 case 2:return "CP: CERRANDO - cierre aun no acreditado";
 case 7:return "CP: TOTALES detenidos - verificar JSON/log\nMarcar tramo [A]: reconocer";
 case 3:return "CP: PREFIJO CERRADO 3f - NO Vulkan/Owners\nMarcar tramo [A]: reconocer";
 case 4:return "";
 case 5:return "CP: ERROR config (requiere 1/2/3 y LF)";
 case 6:return "CP: ERROR inicio archivo/hilo";
 case 257:return "CP: ERROR limite cola";
 case 258:return "CP: ERROR contencion";
 case 259:return "CP: ERROR limite SD";
 case 260:return "CP: ERROR E/S";
 case 261:return "CP: ERROR limite observacion";
 case 262:return "CP: ERROR cabecera PM4";
 case 263:return "CP: ERROR PM4 truncado";
 case 266:return "CP: INCOMPLETO cierre antes de frame3";
 default:return "CP: ERROR backend/cierre";
 }
}
extern "C" void lift_r0v3_request_capture();
extern "C" void lift_r0v3_ack_status(){
 if(!settled.load(std::memory_order_acquire))return;
 unsigned value=visible.load(std::memory_order_acquire);
 if(value==0||value==4||value==8){lift_r0v3_request_capture();return;}
 if(value==9||value==3||value==7||value==5||value==6||value>=256)
  visible.compare_exchange_strong(value,4,std::memory_order_acq_rel);
}
extern "C" int lift_r0v3_enabled(){
 // Keep actual frame cuts until C0..C3 and one cut after DONE(3) exist.
 // Non-frame events are still excluded after the selected CP work completes.
 return enabled.load(std::memory_order_acquire)||(joint_started&&closing&&!joint_end_requested);
}
extern "C" void lift_r0v3_fail(uint32_t why) noexcept {if(enabled.load())fail(why);}
extern "C" void lift_r0v3_event(const R0V3Event* e,const void* bytes,size_t n) noexcept {
 if(sequence_cancelled)return;
 if(!enabled.load(std::memory_order_acquire)){
  if(e&&e->kind==RV_FRAME&&joint_started&&closing&&!joint_end_requested){
   calls.fetch_add(1);joint_cut_capture();r0seg_frame();r0p_frame();
   if(joint_cut_ready()){joint_tail_seen=true;joint_end_capture();}
   calls.fetch_sub(1);
  }
  return;
 }
 calls.fetch_add(1);
 if(!enabled.load(std::memory_order_acquire)){calls.fetch_sub(1);return;}
 if(ticket_capture.manual&&e){
  if(e->kind==RV_BIND){int i=slot_for(e->ticket);if(i<0){calls.fetch_sub(1);return;}auto& slot=ticket_capture.slots[i];
   if(!e->address){bool duplicate=false;for(unsigned k=0;k<slot.bound;++k)duplicate|=slot.tasks[k]==e->task;
    if(!e->task||duplicate||slot.bound>=slot.expected){fail(12);calls.fetch_sub(1);return;}slot.tasks[slot.bound++]=e->task;}
  }
  if(e->kind==RV_CP_DONE){int i=slot_for(e->ticket);if(i<0){calls.fetch_sub(1);return;}auto& slot=ticket_capture.slots[i];
   if(!slot.done&& !r0seg_ticket_ok(e->ticket)){fail(13);calls.fetch_sub(1);return;}
   if(slot.bound!=slot.expected){fail(12);calls.fetch_sub(1);return;}
   if(!slot.done.exchange(true)){lift_joint_event_done(e->ticket);if(ticket_capture.completed.fetch_add(1)+1==3){joint_done3_cuts=joint_cuts.load();enabled=false;visible=2;closing=true;}}
  }
 }
 if(e&&e->kind==RV_BIND&&e->ticket)r0p_bind(e->task,e->ticket);
 if(!e||n>MaxSource||(n&&!bytes)){fail(5);calls.fetch_sub(1);return;}
 const unsigned mode=r0p_mode();
 if(mode==1||mode==2||mode==3||mode==5||mode==6){
  r0p_omit(n);lost_chunks+=n?(n+Chunk-1)/Chunk:1;
  if(e->kind==RV_FRAME){joint_cut_capture();r0seg_frame();r0p_frame();if(frames.fetch_add(1)+1>=3&&!ticket_capture.manual){enabled=0;visible=2;closing=true;}}
  calls.fetch_sub(1);return;
 }
 const uint64_t id=ids.fetch_add(1)+1;size_t offset=0;
 do{
  uint64_t pos=tail.load();Cell* slot=nullptr;
  for(unsigned attempt=0;attempt<4;++attempt){auto& c=cells[pos%Cells];const auto seq=c.seq.load(std::memory_order_acquire);
   if(seq<pos){break;}
   if(seq==pos&&tail.compare_exchange_weak(pos,pos+1)){slot=&c;break;}
   pos=tail.load();
  }
  if(!slot){auto missing=n>offset?(n-offset+Chunk-1)/Chunk:1;lost_chunks+=missing;r0p_loss(missing);break;}
  const size_t count=n-offset<Chunk?n-offset:Chunk;
  slot->e=*e;slot->id=id;slot->offset=offset;slot->total=n;slot->n=count;
  if(count)std::memcpy(slot->bytes,static_cast<const unsigned char*>(bytes)+offset,count);
  slot->seq.store(pos+1,std::memory_order_release);offset+=count;
 }while(offset<n);
 if(e->kind==RV_FRAME){joint_cut_capture();r0seg_frame();r0p_frame();}
 if(e->kind==RV_FRAME&&frames.fetch_add(1)+1>=3){enabled.store(0,std::memory_order_release);{unsigned active=1;visible.compare_exchange_strong(active,2,std::memory_order_release);}closing=true;}
 calls.fetch_sub(1);
}
extern "C" int r0v3_begin(const char* path,uint64_t run_epoch,uint64_t budget){
 if(enabled.load()||calls.load()){errno=EBUSY;return -1;}
 T3077::armed=false;
 if(worker.joinable())worker.join();r0p_end();r0seg_end();
 joint_end_capture();joint_started=false;joint_end_requested=false;joint_tail_seen=false;epoch=run_epoch;
 ticket_capture.manual=false;ticket_capture.waiting=false;
 if(!path||!run_epoch||budget<1024){visible.store(6);errno=EINVAL;return -1;}
 visible.store(6);settled.store(true);
 if(r0p_mode()==1||r0p_mode()==2||r0p_mode()==3||r0p_mode()==5||r0p_mode()==6){
  head=tail=ids=calls=frames=lost_chunks=0;failure=0;closing=false;
  if(explicit_admission_arm&&r0p_mode()==6){
   ticket_capture.manual=true;ticket_capture.waiting=true;ticket_capture.started=false;ticket_capture.selected=0;ticket_capture.completed=0;ticket_capture.path=path;
   for(auto& slot:ticket_capture.slots){slot.ticket=0;slot.done=false;slot.bound=slot.expected=0;}
   settled=false;visible=10;enabled=false;
   try{worker=std::thread(finish_tickets);}catch(...){ticket_capture.waiting=false;failure=6;visible=262;settled=true;errno=EAGAIN;return -1;}return 0;
  }
  ticket_capture.manual=false;settled=false;visible=1;joint_begin_capture();r0p_begin(path);r0seg_begin(path,explicit_admission_arm);enabled=1;std::fprintf(stderr,"R0V3 TOTALS_ONLY path=%s.profile.json detail_coverage=0\n",path);return 0;
 }
 partial=std::string(path)+".partial";file=fopen(partial.c_str(),"wbx");if(!file)return -1;
 epoch=run_epoch;disk_limit=budget;written_bytes=128;written=discarded=0;head=tail=ids=calls=frames=lost_chunks=0;failure=0;closing=false;
 for(size_t i=0;i<Cells;++i)cells[i].seq=i;
 unsigned char h[128]{};memcpy(h,"ME1CPv3",7);fv2_put(h+8,3,4);fv2_put(h+12,128,4);fv2_put(h+16,160,8);fv2_put(h+24,run_epoch,8);fv2_put(h+32,budget,8);fv2_put(h+40,Cells,8);memcpy(h+48,R0V3_SOURCE_COMMIT,strlen(R0V3_SOURCE_COMMIT)<40?strlen(R0V3_SOURCE_COMMIT):40);memcpy(h+88,"OPEN_INCOMPLETE_NO_VULKAN_COVERAGE",33);
 fv2_hash_init(&prefix);fv2_hash_add(&prefix,h,sizeof h);
 if(fwrite(h,1,sizeof h,file)!=sizeof h||fflush(file)||fsync(fileno(file))){fclose(file);file=nullptr;return -1;}
 settled.store(false);
 try{worker=std::thread(run);}catch(...){fclose(file);file=nullptr;settled.store(true);return -1;}
 joint_begin_capture();r0p_begin(path);r0seg_begin(path,explicit_admission_arm);visible.store(1,std::memory_order_release);enabled.store(1,std::memory_order_release);return 0;
}
extern "C" void lift_r0v3_stop(){
 if(ticket_capture.manual&&ticket_capture.started&&!joint_cut_ready()){
  lift_capture_io_report("joint_missing_C3_or_post_DONE_cut",EINVAL);
  unsigned zero=0;failure.compare_exchange_strong(zero,16);visible=256+failure.load();
 }
 if(ticket_capture.manual&&!settled){ticket_capture.waiting=false;unsigned zero=0;failure.compare_exchange_strong(zero,10);}
 if(enabled.exchange(0)){unsigned zero=0;if(failure.compare_exchange_strong(zero,10))visible.store(266,std::memory_order_release);}
 closing=true;if(worker.joinable())worker.join();joint_end_capture(true);r0p_end();r0seg_end();if(!ticket_capture.manual&&r0p_mode()!=0){visible.store(failure.load()?256+failure.load():7);settled=true;}
}
extern "C" void lift_r0v3_arm(){
 if(enabled.load()||!settled.load()){if(explicit_admission_arm)arm_result(LIFT_ARM_REJECTED,0,r0p_mode(),EBUSY);return;}
 if(!explicit_admission_arm){FILE* scene=fopen("sdmc:/switch/me1-r0v3.scene","rb");if(scene){fclose(scene);visible=8;std::fprintf(stderr,"T3080 admission READY; explicit mark required after scene load\n");return;}}
 FILE* marker=fopen("sdmc:/switch/me1-r0v3.cfg","rb");
 if(!marker){const int error=errno;visible.store(error==ENOENT?0:260);if(explicit_admission_arm)arm_result(LIFT_ARM_REJECTED,0,r0p_mode(),error);return;}
 char b[3]{};size_t n=fread(b,1,3,marker);
 const int config=n&&b[0]>='1'&&b[0]<='3'?b[0]:0;
 bool good=n==2&&config&&b[1]=='\n'&&!ferror(marker);
 int error=ferror(marker)?(errno?errno:EIO):EINVAL;
 if(fclose(marker)){good=false;error=errno?errno:EIO;}
 if(!good){visible.store(5);if(explicit_admission_arm)arm_result(LIFT_ARM_REJECTED,0,r0p_mode(),error);return;}
 // cfg3 belongs exclusively to MARK -> OFF -> acknowledged transition.
 if(config=='3'&&!explicit_admission_arm){visible=8;return;}
 if(explicit_admission_arm&&(!transition_rebased||!lift_capture_mark_ready()||
    arm_snapshot.generation!=lift_capture_reserved_generation())){
  arm_result(LIFT_ARM_REJECTED,config,r0p_mode(),EPROTO);return;
 }
 r0p_configure(b[0]=='3'?6:b[0]=='2'?5:0);
 if(explicit_admission_arm&&(config!='3'||r0p_mode()!=6)){visible=5;arm_result(LIFT_ARM_REJECTED,config,r0p_mode(),EINVAL);return;}
 const auto tick=lift_capture_reserved_id()?lift_capture_reserved_id():lift_capture_now_ns();
 char path[512],name[96];snprintf(name,sizeof name,"r0v3-%llu.bin",(unsigned long long)tick);
 if(!lift_session_path||!lift_session_path(path,sizeof path,name))snprintf(path,sizeof path,"sdmc:/switch/%s",name);
 errno=0;const int rc=r0v3_begin(path,tick,256ull*1024*1024);const int arm_error=rc?(errno?errno:EIO):0;
 if(explicit_admission_arm)arm_result(rc?LIFT_ARM_REJECTED:LIFT_ARM_ACCEPTED,config,r0p_mode(),arm_error);
 if(!rc && r0p_mode()==0)T3077::SceneFile("sdmc:/switch/me1-r0v3.scene");std::fprintf(stderr,"R0V3 %s path=%s%s epoch=%llu CP_DIAGNOSTIC_ONLY\n",rc?"ARM_FAILED":"ON",path,(r0p_mode()==5||r0p_mode()==6)?".profile.json":".partial",(unsigned long long)tick);
}

#ifdef R0V3_TEST
extern "C" void r0v3_test_hold(int value){hold.store(value);}
#endif

// Called by the serialized presentation API, never by CP or the writer.
extern "C" void lift_r0v3_request_capture(){
 if(!lift_capture_mark_ready()||sequence_cancelled)return;
 std::lock_guard<std::mutex> lock(arm_mutex);
 // One request per reserved generation. Retain the outcome through CLOSED.
 if(arm_snapshot.generation==lift_capture_reserved_generation()&&arm_snapshot.state)return;
 arm_snapshot={lift_capture_reserved_generation(),LIFT_ARM_REQUESTED,0,0,0,0};
 admission_request.store(true,std::memory_order_release);
}
extern "C" int lift_capture_cp_arm_snapshot(LiftCaptureArm* out){
 if(!out)return 0;
 std::lock_guard<std::mutex> lock(arm_mutex);
 if(!arm_snapshot.generation||!arm_snapshot.state)return 0;
 *out=arm_snapshot;
 if(out->state==LIFT_ARM_ACCEPTED)out->admitted=ticket_capture.selected.load(std::memory_order_acquire);
 return 1;
}
extern "C" void lift_r0v3_poll_capture(){
 if(!lift_capture_mark_ready()||sequence_cancelled||!admission_request.exchange(false))return;
 {std::lock_guard<std::mutex> lock(arm_mutex);arm_snapshot.state=LIFT_ARM_CONSUMED;}
 explicit_admission_arm=true;lift_r0v3_arm();explicit_admission_arm=false;
}

// Nonblocking phase fence. New sampler generations reject old live samples.
extern "C" int lift_capture_cp_transition(uint64_t next){
 if(sequence_cancelled||failure.load())return -1;
 if(calls.load()||enabled.load()||!settled.load())return 0;
 if(next!=r0seg_generation_value()+1)return -1;
 T3077::armed=false;admission_request=false;transition_rebased=true;return 1;
}
extern "C" int lift_capture_cp_status(void){
 if(sequence_cancelled||failure.load()||lift_capture_exit_error())return -1;
 return transition_rebased&&ticket_capture.selected==3&&ticket_capture.completed==3&&joint_cut_ready()?1:0;
}
static std::atomic<bool> retired_unstarted{};
static void retire_unstarted(){
 if(calls.load()||ticket_capture.started||retired_unstarted.exchange(true))return;
 static const char *names[]={"joint_not_started_present","joint_not_started_main","joint_not_started_frame","joint_not_started_profile","joint_not_started_cpu","joint_not_started_segments","joint_not_started_breakdown","joint_not_started_tickets"};
 for(const char *name:names)lift_capture_io_fail(name,ECANCELED);
 lift_capture_image_ready();
}
extern "C" void lift_capture_cp_cancel(const char *reason){
 if(sequence_cancelled.exchange(true))return;
 admission_request=false;T3077::armed=false;enabled=false;ticket_capture.waiting=false;
 unsigned zero=0;failure.compare_exchange_strong(zero,17);visible=273;closing=true;
 retire_unstarted();
}
extern "C" int lift_capture_cp_drained(void){
 if(sequence_cancelled)retire_unstarted();
 return !calls.load()&&settled.load(std::memory_order_acquire)&&lift_capture_exit_closed();
}
