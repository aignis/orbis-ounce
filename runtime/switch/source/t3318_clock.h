/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include "lift_capture_context.h"
#include "lift_session.h"
#ifdef __SWITCH__
#include <switch.h>
#include "lift_2c0.h"
#else
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#endif
struct LiftClockPoint {
 uint64_t thread_generation{},marker{},capture{},before{},after{},cpu{},frequency{},handle{},tid{},generation{},epoch{}; unsigned phase{},rc{};
};
inline uint64_t lift_clock_tick(){
#ifdef __SWITCH__
 return armGetSystemTick();
#else
 timespec t{};clock_gettime(CLOCK_MONOTONIC,&t);return uint64_t(t.tv_sec)*1000000000+t.tv_nsec;
#endif
}
inline LiftClockPoint lift_clock_read(bool cp){
 LiftClockPoint p{};p.marker=lift_capture_marker_tramo();p.capture=lift_capture_reserved_id();p.phase=lift_capture_phase();p.epoch=lift_capture_phase_revision();p.generation=lift_capture_reserved_generation();p.thread_generation=p.generation;
#ifdef __SWITCH__
 p.frequency=armGetSystemTickFreq();p.handle=lift_2c0_role_handle(cp?LIFT_2C0_CP:LIFT_2C0_GUEST);
 p.before=armGetSystemTick();
 p.rc=p.handle?svcGetThreadId(&p.tid,p.handle):0xffff3318;
 if(!p.rc)p.rc=svcGetInfo(&p.cpu,InfoType_ThreadTickCount,p.handle,TickCountInfo_Total);
 p.after=armGetSystemTick();
#else
 p.frequency=1000000000;p.handle=p.tid=syscall(SYS_gettid);p.before=lift_clock_tick();timespec t{};
 p.rc=clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);p.cpu=uint64_t(t.tv_sec)*1000000000+t.tv_nsec;p.after=lift_clock_tick();
#endif
 if(p.phase!=lift_capture_phase()||p.epoch!=lift_capture_phase_revision()||p.generation!=lift_capture_reserved_generation())p.rc=0xffff3319;
 return p;
}
inline void lift_clock_identity(FILE* f,const LiftClockPoint& p){
 fprintf(f,"{\"build\":\"%s\",\"run\":\"%s\",\"marker\":{\"tramo\":%llu,\"timestamp_ns\":%llu},\"phase\":\"%s\",\"epoch\":%llu,\"generation\":%llu}",lift_session_build(),lift_session_run(),(unsigned long long)p.marker,(unsigned long long)p.capture,p.phase==LIFT_CAPTURE_OFF?"OFF":p.phase==LIFT_CAPTURE_JOINT?"joint":"incomplete",(unsigned long long)p.epoch,(unsigned long long)p.generation);
}
inline void lift_clock_json(FILE* f,const LiftClockPoint& p){
 fprintf(f,"{\"identity\":");lift_clock_identity(f,p);
 fprintf(f,",\"clock\":{\"source\":\"system_tick\",\"frequency_hz\":%llu,\"origin\":\"%s\",\"origin_verified\":true,\"origin_evidence\":\"%s\",\"offset_ticks\":0},\"before_tick\":%llu,\"after_tick\":%llu,\"cpu_ticks\":%llu,\"cpu_frequency_hz\":%llu,\"cpu_rc\":%u,\"thread\":{\"handle\":%llu,\"tid\":%llu,\"generation\":%llu}}",(unsigned long long)p.frequency,
#ifdef __SWITCH__
 "Horizon-system-wide-counter", "libnx armGetSystemTick CNTPCT_EL0; armGetSystemTickFreq CNTFRQ_EL0; ThreadTickCount Total in system ticks",
#else
 "host-CLOCK_MONOTONIC", "host bank CLOCK_MONOTONIC shared process origin; CPU CLOCK_THREAD_CPUTIME_ID nanoseconds",
#endif
 (unsigned long long)p.before,(unsigned long long)p.after,(unsigned long long)p.cpu,(unsigned long long)p.frequency,p.rc,(unsigned long long)p.handle,(unsigned long long)p.tid,(unsigned long long)p.thread_generation);
}

/* Same main endpoint is published once by the frame ledger and reused by joint. */
extern "C" int lift_frame_clock_endpoint(uint64_t,uint64_t,LiftClockPoint*);
