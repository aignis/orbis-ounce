#include "../lift_capture_clock.h"
#include "../lift_capture_exit.h"
// SPDX-License-Identifier: MIT
#include "t3018_profile.h"
#include "t3147_capture.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <inttypes.h>
#include <map>
#include <thread>
#include <unistd.h>
namespace {
unsigned mode{};std::atomic<uint64_t> omitted_events{},omitted_bytes{},clock_reads{};

uint64_t now(){++clock_reads;if(mode==2)return 0;return lift_capture_now_ns();}
struct Row {uint64_t ticket{},ns{},segments{};unsigned frame{},route{},opcode{};bool used{};};
std::array<Row,16384> rows;
std::array<std::pair<uint64_t,uint64_t>,4096> bindings;
std::mutex lock;
std::atomic<bool> enabled{},started{},profile_closed_ok{};
std::atomic<unsigned> frame{};
std::atomic<uint64_t> lost{},overflow_ns{},overhead{},calls{};
std::array<std::array<std::atomic<uint64_t>,4>,4> counts;
struct TicketCounts {uint64_t ticket{};std::array<std::array<std::atomic<uint64_t>,4>,4> values{};};
std::array<TicketCounts,1024> ticket_counts;
std::atomic<uint64_t> generation{};
thread_local uint64_t active_ticket{};thread_local TicketCounts* local_counts{};thread_local uint64_t local_generation{};
TicketCounts* ticket_slot(uint64_t ticket){if(!ticket)return &ticket_counts[0];for(size_t i=0;i<1023;++i){auto& t=ticket_counts[1+(ticket+i)%1023];if(!t.ticket||t.ticket==ticket){t.ticket=ticket;return &t;}}return &ticket_counts[0];}
std::string path;
struct Context {uint64_t ticket{},start{};unsigned frame{},route{},opcode=257;bool active{};};
std::map<std::thread::id,Context> contexts;
Context& context(){return contexts[std::this_thread::get_id()];}
#define ctx context()
void flush_context(Context& c,uint64_t t){
 if(!c.active)return;
 const uint64_t elapsed=t-c.start;
 size_t i=(c.ticket*131+c.frame*1031+c.route*259+c.opcode)%rows.size();
 for(size_t n=0;n<rows.size();++n,i=(i+1)%rows.size()){
  auto& r=rows[i];
  if(!r.used){r={c.ticket,0,0,c.frame,c.route,c.opcode,true};}
  if(r.ticket==c.ticket&&r.frame==c.frame&&r.route==c.route&&r.opcode==c.opcode){r.ns+=elapsed;++r.segments;return;}
 }
 overflow_ns+=elapsed;
}
struct Guard {
 std::lock_guard<std::mutex> guard;uint64_t t;
 Guard():guard(lock),t(now()){flush_context(ctx,t);ctx.start=t;}
 ~Guard(){auto end=now();overhead+=end-t;++calls;ctx.start=end;}
};
}
extern "C" void r0p_configure(unsigned m) noexcept {if(!started)mode=m<=6?m:0;}
extern "C" unsigned r0p_mode() noexcept {return mode;}
extern "C" void r0p_omit(uint64_t bytes) noexcept {++omitted_events;omitted_bytes+=bytes;}
extern "C" void r0p_begin(const char* p) noexcept {
 std::lock_guard<std::mutex> g(lock);path=std::string(p)+".profile.json";rows={};bindings={};
 for(auto& f:counts)for(auto& c:f)c=0;
 for(auto& t:ticket_counts){t.ticket=0;for(auto& f:t.values)for(auto& c:f)c=0;}++generation;
 profile_closed_ok=false;frame=0;omitted_events=omitted_bytes=clock_reads=0;lost=overflow_ns=overhead=calls=0;contexts.clear();ctx={};started=true;enabled=true;r0s_begin_capture(p,mode==6);
}
extern "C" void r0p_active(unsigned active) noexcept {if(!enabled||mode==4)return;if(mode==1){now();now();return;}Guard g;ctx.active=enabled.load()&&active&&lift_r0v3_ticket_allowed(ctx.ticket);ctx.frame=frame.load();active_ticket=ctx.ticket;local_generation=generation.load();local_counts=active?ticket_slot(ctx.ticket):nullptr;}
extern "C" void r0p_select(uint64_t ticket,unsigned route,unsigned opcode) noexcept {if(!enabled||mode==4||(mode==5||mode==6))return;if(mode==1){now();now();return;}Guard g;ctx.ticket=ticket;ctx.route=route;ctx.opcode=opcode;ctx.frame=frame.load();}
extern "C" void r0p_count(unsigned kind,uint64_t n) noexcept {if(enabled&&kind<4&&lift_r0v3_ticket_allowed(active_ticket)){unsigned f=frame.load();if(f>3)f=3;counts[f][kind]+=n;auto* c=(local_generation==generation.load()&&local_counts)?local_counts:&ticket_counts[0];c->values[f][kind]+=n;}}
extern "C" void r0p_frame() noexcept {if(!enabled)return;r0s_frame();Guard g;const unsigned next=frame.fetch_add(1)+1;for(auto& [id,c]:contexts){flush_context(c,g.t);c.start=g.t;c.frame=next;if(next>=3&&!lift_r0v3_ticket_capture())c.active=false;}if(next>=3&&!lift_r0v3_ticket_capture())enabled=false;}
extern "C" void r0p_loss(uint64_t n) noexcept {lost+=n;}
extern "C" int r0p_closed_ok() noexcept {return profile_closed_ok;}
extern "C" void r0p_end() noexcept {
 if(!started.exchange(false))return;r0s_end_capture();
 {Guard g;for(auto& [id,c]:contexts){flush_context(c,g.t);c.active=false;}enabled=false;}
 std::lock_guard<std::mutex> g(lock);FILE* f=lift_capture_io_open(path.c_str(),"wx");if(!f){fprintf(stderr,"T3018 PROFILE_WRITE_FAILED %s\n",path.c_str());return;}
 fprintf(f,"{\"schema\":2,\"clock\":\"system_tick_nanoseconds\",\"scope\":\"CP resumed wall time; includes blocking; not executed CPU or GPU time\",\"lost_detail_chunks\":%" PRIu64 ",\"unattributed_table_ns\":%" PRIu64 ",\"instrumentation_ns\":%" PRIu64 ",\"instrumentation_calls\":%" PRIu64 ",\"rows\":[",lost.load(),overflow_ns.load(),overhead.load(),calls.load());
 bool comma=false;for(auto& r:rows)if(r.used){fprintf(f,"%s{\"ticket\":%" PRIu64 ",\"frame\":%u,\"route\":%u,\"opcode\":%u,\"ns\":%" PRIu64 ",\"segments\":%" PRIu64 "}",comma?",":"",r.ticket,r.frame,r.route,r.opcode,r.ns,r.segments);comma=true;}
 fprintf(f,"],\"frames\":[");for(unsigned i=0;i<4;++i)fprintf(f,"%s{\"frame\":%u,\"packets\":%" PRIu64 ",\"draws\":%" PRIu64 ",\"state_changes\":%" PRIu64 ",\"pipelines_created\":%" PRIu64 "}",i?",":"",i,counts[i][0].load(),counts[i][1].load(),counts[i][2].load(),counts[i][3].load());
 fprintf(f,"],\"ticket_counts\":[");bool tc_comma=false;for(auto& t:ticket_counts)for(unsigned frame=0;frame<4;++frame){bool used=false;for(auto& c:t.values[frame])used|=c.load()!=0;if(!used)continue;fprintf(f,"%s{\"ticket\":%" PRIu64 ",\"frame\":%u,\"packets\":%" PRIu64 ",\"draws\":%" PRIu64 ",\"state_changes\":%" PRIu64 ",\"pipelines_created\":%" PRIu64 "}",tc_comma?",":"",t.ticket,frame,t.values[frame][0].load(),t.values[frame][1].load(),t.values[frame][2].load(),t.values[frame][3].load());tc_comma=true;}fprintf(f,"]");
 uint64_t total_ns=overflow_ns.load(),opcode_ns=0;for(auto& r:rows)if(r.used){total_ns+=r.ns;if(r.opcode!=257)opcode_ns+=r.ns;}
 fprintf(f,",\"metadata\":{\"frame_counter_buckets\":[\"0\",\"1\",\"2\",\">=3\"],\"completed_frame_marks\":%u,\"mode\":%u,\"opcode_time_coverage\":%u,\"clock_reads\":%" PRIu64 ",\"omitted_detail_events\":%" PRIu64 ",\"omitted_detail_bytes\":%" PRIu64 ",\"thread_cpu_ns\":null,\"presentation_wait_ns\":null}",frame.load(),mode,(mode==0||mode==3)&&total_ns?unsigned(100.0*opcode_ns/total_ns):0,clock_reads.load(),omitted_events.load(),omitted_bytes.load());
 fprintf(f,"}\n");bool io_ok=lift_capture_io_close(f)==0;profile_closed_ok=io_ok&&!lost&&!overflow_ns;
 if(!io_ok)fprintf(stderr,"T3018 PROFILE_CLOSE_FAILED\n");else fprintf(stderr,"T3018 PROFILE_CLOSED %s lost=%" PRIu64 "\n",path.c_str(),lost.load());
}

extern "C" void r0p_bind(uint64_t task,uint64_t ticket) noexcept {if(!enabled)return;std::lock_guard<std::mutex> g(lock);for(auto& b:bindings)if(!b.first||b.first==task){b={task,ticket};return;}}
extern "C" uint64_t r0p_ticket(uint64_t task) noexcept {if(!enabled)return 0;std::lock_guard<std::mutex> g(lock);if((mode==5||mode==6)){ctx.ticket=0;ctx.opcode=257;}for(auto& b:bindings)if(b.first==task){if((mode==5||mode==6)){ctx.ticket=b.second;ctx.opcode=257;}return b.second;}return 0;}
