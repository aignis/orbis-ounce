// SPDX-License-Identifier: MIT
#include "t3157_hooks.h"
#include <exception>
namespace T3157Runtime {
using namespace T3157;
Ledger<> ledger;
struct Frame {uint64_t token{},parent{};Context context{};Point suspended{};bool paused{};int exceptions{};};
std::array<Frame,512> frames;
uint64_t token_counter{},current{},epoch{},pending_suspend{};std::atomic<uint64_t> owner{};
struct DriverResult {Context context;int64_t result;};std::array<DriverResult,65536> driver_results;unsigned driver_used{};
std::atomic<bool> written{};
std::atomic<uint64_t> foreign_calls{},foreign_untracked{};
std::array<std::atomic<uint64_t>,32> foreign_handles{};
std::array<std::atomic<uint64_t>,32> foreign_counts{};
Point point(T3116::Point p){return {p.cpu,p.wall,p.frequency,p.handle,p.rc};}
Frame* scope_frame(uint64_t token){for(auto& f:frames)if(f.token==token&&token)return &f;return nullptr;}
bool cp(){
 uint64_t handle=0;
#ifdef __SWITCH__
 handle=threadGetCurHandle();auto expected=lift_2c0_role_handle(LIFT_2C0_CP);
 if(handle==expected&&expected)return true;
#else
 handle=syscall(SYS_gettid);if(owner&&handle==owner)return true;
#endif
 ++foreign_calls;for(unsigned i=0;i<32;++i){uint64_t zero=0;foreign_handles[i].compare_exchange_strong(zero,handle);if(foreign_handles[i]==handle){++foreign_counts[i];return false;}}++foreign_untracked;return false;
}
void reset(){ledger.reset(T3116::generation);frames={};current=pending_suspend=0;epoch=T3116::generation;owner=0;written=false;driver_used=0;foreign_calls=foreign_untracked=0;for(unsigned i=0;i<32;++i){foreign_handles[i]=0;foreign_counts[i]=0;}}
Context desired(uint64_t ticket,bool running){if(!running)return {};if(auto* f=scope_frame(current))return f->context;return {ticket,0,0,0,257,Rest};}
bool enter_gate(){if(!T3116::accepting||!lift_r0v3_ticket_capture())return false;if(!cp())return false;if(T3116::gate.test_and_set(std::memory_order_acquire)){T3116::loss=true;return false;}return true;}
void leave_gate(){T3116::gate.clear(std::memory_order_release);}
Point read(){return point(T3116::read());}
}
namespace T3116 {
void breakdown_boundary(Point a,Point b,uint64_t ticket,bool running){
 using namespace T3157Runtime;if(!lift_r0v3_ticket_capture())return;
 if(epoch!=generation)reset();if(!owner)owner=a.handle;
 if(ticket)ledger.select(ticket);ledger.begin(T3157Runtime::point(a));
 if(!running&&pending_suspend){if(auto* f=scope_frame(pending_suspend)){f->suspended=T3157Runtime::point(b);f->paused=true;}pending_suspend=0;}
 if(running){if(auto* f=scope_frame(current);f&&f->paused){auto end=T3157Runtime::point(a);if(ledger.valid(f->suspended,end)){if(auto* bin=ledger.bin(f->context)){ledger.add(bin->suspensions,1);ledger.add(bin->suspended_wall_ns,end.wall-f->suspended.wall);}}else ledger.invalid=true;f->paused=false;}}
 ledger.end(T3157Runtime::point(b),desired(ticket,running));
}
}
extern "C" uint64_t r0x_pause() noexcept {if(!T3157Runtime::cp())return 0;auto saved=T3157Runtime::current;T3157Runtime::pending_suspend=saved;T3157Runtime::current=0;return saved;}
extern "C" void r0x_resume(uint64_t ticket,uint64_t,uint64_t token) noexcept {
 using namespace T3157Runtime;if(!cp())return;if(epoch!=T3116::generation)reset();current=0;
 if(!lift_r0v3_ticket_allowed(ticket))return;
 if(token){if(auto* f=scope_frame(token);f&&f->context.ticket==ticket)current=f->token;else ledger.invalid=true;}
}
extern "C" uint64_t r0x_push(unsigned kind,unsigned route,unsigned opcode,uint64_t capacity,uint64_t ticket,unsigned dynamic) noexcept {
 using namespace T3157Runtime;if(!T3116::accepting||!lift_r0v3_ticket_capture()||!cp())return 0;
 auto* before=scope_frame(current);uint64_t selected=ticket?ticket:before?before->context.ticket:ledger.context.ticket;
 if(!lift_r0v3_ticket_allowed(selected)||!enter_gate())return 0;
 if(epoch!=T3116::generation)reset();auto* parent=scope_frame(current);Context next=parent?parent->context:ledger.context;
 if(ticket)next.ticket=ticket;if(!next.ticket||!lift_r0v3_ticket_allowed(next.ticket)){leave_gate();return 0;}
 auto a=read();if(!owner)owner=a.handle;ledger.select(next.ticket);ledger.begin(a);
 Frame* slot=nullptr;for(auto& f:frames)if(!f.token){slot=&f;break;}
 if(!slot||kind>=Kinds||token_counter==UINT64_MAX){ledger.overflow=true;ledger.end(read(),ledger.context);leave_gate();return 0;}
 if(kind==Packet){next.route=route;next.opcode=opcode;next.packet=ledger.packet(next);next.draw=0;}
 if(kind==Draw){next.draw=ledger.draw(next,capacity,dynamic!=0);}
 next.kind=kind;ledger.add(ledger.scope[kind].calls,1);if(auto* b=ledger.bin(next))ledger.add(b->exclusive[kind].calls,1);
 uint64_t token=++token_counter;*slot={token,current,next};slot->exceptions=std::uncaught_exceptions();current=token;ledger.end(read(),next);leave_gate();return token;
}
extern "C" void r0x_pop(uint64_t token,unsigned emitted,int64_t result) noexcept {
 using namespace T3157Runtime;if(!enter_gate())return;auto* f=scope_frame(token);
 if(!f||current!=token){ledger.invalid=true;leave_gate();return;}
 ledger.begin(read());if(f->context.kind==Draw)ledger.draw_result(f->context,emitted!=0);
 if(f->context.kind==Driver){if(std::uncaught_exceptions()>f->exceptions)result=INT64_MIN;if(driver_used==driver_results.size())ledger.overflow=true;else driver_results[driver_used++]={f->context,result};if(result!=0)ledger.invalid=true;}
 current=f->parent;Context next=scope_frame(current)?scope_frame(current)->context:(T3116::active>=0?Context{f->context.ticket,0,0,0,257,Rest}:Context{});f->token=0;
 ledger.end(read(),next);leave_gate();
}
extern "C" int r0x_closed_ok() noexcept {return T3157Runtime::written;}
extern "C" void r0x_export(const char* path,unsigned aborted) noexcept {
 using namespace T3157Runtime;
 if(epoch!=T3116::generation)reset();if(!ledger.started){ledger.invalid=true;lift_capture_io_report("breakdown_no_observations",ENODATA);}
 ledger.cut|=aborted!=0;for(auto& f:frames)if(f.token)ledger.invalid=true;
 auto unattributed=ledger.scope;for(auto& t:ledger.tickets)if(t.id)for(auto& row:t.opcodes)for(unsigned k=0;k<Kinds;++k){auto& a=unattributed[k];auto& b=row.exclusive[k];if(a.ticks<b.ticks||a.wall<b.wall||a.intervals<b.intervals||a.calls<b.calls)ledger.invalid=true;else {a.ticks-=b.ticks;a.wall-=b.wall;a.intervals-=b.intervals;a.calls-=b.calls;}}
 bool complete=ledger.reconciled()&&!T3116::loss&&!T3116::cut&&!foreign_untracked;
 FILE* out=lift_capture_io_open((std::string(path)+".breakdown.json").c_str(),"wx");if(!out){written=false;return;}
 fprintf(out,"{\"schema\":2,\"generation\":%llu,\"complete\":%s,\"invalid\":%s,\"overflow\":%s,\"cut\":%s,\"loss\":%s,\"frequency_hz\":%llu,\"handle\":%llu,\"first_ticks\":%llu,\"last_ticks\":%llu,\"first_wall_ns\":%llu,\"last_wall_ns\":%llu,\"scope\":[",(unsigned long long)ledger.generation,complete?"true":"false",ledger.invalid?"true":"false",ledger.overflow?"true":"false",ledger.cut?"true":"false",(T3116::loss||foreign_untracked)?"true":"false",(unsigned long long)ledger.first.frequency,(unsigned long long)owner,(unsigned long long)ledger.first.ticks,(unsigned long long)ledger.last.ticks,(unsigned long long)ledger.first.wall,(unsigned long long)ledger.last.wall);
 auto bin=[&](const T3157::Bin& b){fprintf(out,"{\"ticks\":%llu,\"wall_ns\":%llu,\"intervals\":%llu,\"calls\":%llu}",(unsigned long long)b.ticks,(unsigned long long)b.wall,(unsigned long long)b.intervals,(unsigned long long)b.calls);};
 for(unsigned k=0;k<Kinds;++k){if(k)fputc(',',out);bin(ledger.scope[k]);}
 fprintf(out,"],\"unattributed_scope\":[");for(unsigned k=0;k<Kinds;++k){if(k)fputc(',',out);bin(unattributed[k]);}
 fprintf(out,"],\"opcodes\":[");bool comma=false;for(auto& t:ledger.tickets)if(t.id)for(unsigned i=0;i<t.opcodes.size();++i){auto& row=t.opcodes[i];bool used=row.packets||row.draw_calls;for(auto& b:row.exclusive)used|=b.intervals!=0;if(!used)continue;
 fprintf(out,"%s{\"ticket\":%llu,\"route\":%u,\"opcode\":%u,\"packets\":%llu,\"draw_calls\":%llu,\"emitted_calls\":%llu,\"omitted_calls\":%llu,\"command_capacity\":%llu,\"dynamic_count\":%s,\"suspensions\":%llu,\"suspended_wall_ns\":%llu,\"scope\":[",comma?",":"",(unsigned long long)t.id,i/258,i%258,(unsigned long long)row.packets,(unsigned long long)row.draw_calls,(unsigned long long)row.emitted_calls,(unsigned long long)row.omitted_calls,(unsigned long long)row.command_capacity,row.dynamic_count?"true":"false",(unsigned long long)row.suspensions,(unsigned long long)row.suspended_wall_ns);comma=true;for(unsigned k=0;k<Kinds;++k){if(k)fputc(',',out);bin(row.exclusive[k]);}fprintf(out,"]}");}
 fprintf(out,"],\"identities\":[");for(unsigned i=0;i<ledger.identities_used;++i){auto& id=ledger.identities[i];fprintf(out,"%s{\"packet\":%llu,\"draw\":%llu,\"ticket\":%llu,\"route\":%u,\"opcode\":%u,\"capacity\":%llu,\"emitted\":%s,\"dynamic\":%s,\"resolved\":%s}",i?",":"",(unsigned long long)id.packet,(unsigned long long)id.draw,(unsigned long long)id.ticket,id.route,id.opcode,(unsigned long long)id.capacity,id.emitted?"true":"false",id.dynamic?"true":"false",id.resolved?"true":"false");}
 fprintf(out,"],\"driver_results\":[");for(unsigned i=0;i<driver_used;++i){auto& row=driver_results[i];fprintf(out,"%s{\"ticket\":%llu,\"packet\":%llu,\"draw\":%llu,\"result\":%lld}",i?",":"",(unsigned long long)row.context.ticket,(unsigned long long)row.context.packet,(unsigned long long)row.context.draw,(long long)row.result);}
 fprintf(out,"],\"foreign_threads\":[");comma=false;for(unsigned i=0;i<32;++i)if(foreign_handles[i]){fprintf(out,"%s{\"handle\":%llu,\"calls\":%llu,\"cpu_ticks\":null}",comma?",":"",(unsigned long long)foreign_handles[i].load(),(unsigned long long)foreign_counts[i].load());comma=true;}
 fprintf(out,"],\"limits\":[\"All CP intervals exclusive; raw ticks; existing cp_*_ns are wall time, not this CPU clock\",\"Foreign thread calls keep identity but are untimed and excluded from CP\",\"Indirect capacity is a bound, not observed GPU primitives\"]}\n");
 bool ok=lift_capture_io_close(out)==0;written=ok&&complete;
}
