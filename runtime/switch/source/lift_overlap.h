/* SPDX-License-Identifier: MIT -- T3694, bounded wall-time diagnostic. */
#ifndef LIFT_OVERLAP_H
#define LIFT_OVERLAP_H
#include <stdint.h>
#include <stdio.h>
#ifndef LIFT_DIAG_OVERLAP
#define LIFT_DIAG_OVERLAP 0
#endif
#ifdef __cplusplus
extern "C" {
#endif
enum { OV_ADMIT=1, OV_RETURN, OV_HANDOFF, OV_PRESENT_END, OV_TICKET_BEGIN,
 OV_TICKET_END, OV_BRIDGE_BEGIN, OV_BRIDGE_END, OV_API_BEGIN, OV_API_END,
 OV_DRAIN_BEGIN, OV_DRAIN_END, OV_GATE_BEGIN, OV_GATE_END, OV_FIRST_DEP, OV_COMPLETE, OV_LABEL, OV_LABEL_DEP, OV_REQUEST, OV_VO_BEGIN, OV_VO_END };
#if LIFT_DIAG_OVERLAP
void lift_overlap_mark(void);
int lift_overlap_dump(FILE*);
void lift_overlap_event(unsigned kind,uint64_t value);
uint64_t lift_overlap_id(void);
void lift_overlap_bind(uint64_t id);
void lift_overlap_admit(unsigned op);
void lift_overlap_return(uint64_t result);
void lift_overlap_dependency(unsigned kind);
void lift_overlap_label_dependency(uint64_t address);
#else
static inline void lift_overlap_mark(void){}
static inline int lift_overlap_dump(FILE*f){(void)f;return 0;}
static inline void lift_overlap_event(unsigned k,uint64_t v){(void)k;(void)v;}
static inline uint64_t lift_overlap_id(void){return 0;}
static inline void lift_overlap_bind(uint64_t id){(void)id;}
static inline void lift_overlap_admit(unsigned op){(void)op;}
static inline void lift_overlap_return(uint64_t rc){(void)rc;}
static inline void lift_overlap_dependency(unsigned k){(void)k;}
static inline void lift_overlap_label_dependency(uint64_t a){(void)a;}
#endif
#ifdef __cplusplus
}
#endif
#endif
