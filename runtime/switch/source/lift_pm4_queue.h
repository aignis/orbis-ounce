#ifndef LIFT_PM4_QUEUE_H
#define LIFT_PM4_QUEUE_H
#include <stdint.h>
typedef struct { void *head, *tail; } LiftPm4Batch;
int lift_pm4_batch_prepare(LiftPm4Batch *batch, uint64_t addr, uint32_t dwords);
void lift_pm4_batch_discard(LiftPm4Batch *batch);
void lift_pm4_batch_commit_next(LiftPm4Batch *batch);
int lift_pm4_enqueue(uint64_t addr, uint32_t dwords);
void lift_pm4_resume(void);
#endif
