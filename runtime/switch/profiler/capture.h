#pragma once
#include "profiler.h"
#define PF_HZ 100u
#define PF_NS 10000000ull
#define PF_SECOND 1000000000ull
enum { PC_OFF,PC_ARMED,PC_RUNNING,PC_COMPLETE,PC_PARTIAL,PC_FAILED };
enum { PC_NORMAL,PC_FATAL,PC_STOP,PC_IO,PC_LIMIT,PC_START };
typedef struct {uint64_t magic,version,record_size,depth,capacity,hz,owner,guest_ns,start_ns,duration_ns,actual_start_ns,end_ns,ticks,missed,count,lost,state,reason;} PcMeta;
typedef struct {PcMeta meta;uint64_t next;size_t persisted;unsigned frozen,finished;} PfCapture;
/* All configuration is frozen before guest entry; owner bound at principal entry.
 * Sampler owns tick/finish, writer owns drain. Caller serializes final metadata
 * after sampler has stopped. Sink returns 1 only after durable full-block write. */
typedef int (*PcSink)(const void*,size_t,void*);
int pc_configure(PfCapture*,int,uint64_t delay_ns,uint64_t duration_ns);
int pc_bind(PfCapture*,uint64_t owner,uint64_t guest_ns);
void pc_tick(PfCapture*,uint64_t now);
void pc_finish(PfCapture*,uint64_t now,unsigned reason);
int pc_drain(PfCapture*,PcSink,void*);
int pc_seal(PfCapture*,PcSink,void*);
void pf_switch_init(void);
void pf_switch_principal(void);
void pf_switch_stop(void);
void pf_switch_failure(void);
