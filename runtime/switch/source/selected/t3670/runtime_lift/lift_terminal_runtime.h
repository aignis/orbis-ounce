#ifndef LIFT_TERMINAL_RUNTIME_H
#define LIFT_TERMINAL_RUNTIME_H
#include "terminal_record.h"
int lift_terminal_init(const char *path,const char *build,const char *run);
int lift_terminal_start_heartbeat(void);
void lift_terminal_stop_heartbeat(void);
void lift_terminal_heartbeat_once(void);
void lift_terminal_values(const char *event,uint64_t a,uint64_t b,uint64_t c,uint64_t d);
void lift_terminal_indirect(const char *event,uint64_t rip,uint64_t from,uint64_t gsp,unsigned origin_valid,unsigned stop,const char *last);
void lift_terminal_fault(uint64_t pc,uint64_t lr,uint64_t far,uint64_t esr);
void lift_terminal_stderr(const char *data,size_t length);
void lift_terminal_hle_enter(const char *name,uint64_t site,const uint64_t *args,const unsigned char *guest,uint64_t guest_size);
void lift_terminal_hle_leave(const char *name,uint64_t site,const uint64_t *args,uint64_t result,const unsigned char *guest,uint64_t guest_size);
#endif
