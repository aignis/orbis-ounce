/* SPSC: CP producer, sampler consumer. At most 4 x 32768 bytes resident.
 * Consumer retains its slot across blocked writes. No producer waits. */
#pragma once
#include <stddef.h>
#include <string.h>
#define T633_BATCH_BYTES 32768u
#define T633_BATCH_COUNT 4u
static struct { char data[T633_BATCH_COUNT][T633_BATCH_BYTES]; size_t sizes[T633_BATCH_COUNT]; unsigned head,tail,accepted; size_t accepted_bytes; unsigned long long dropped; } t633_queue;
int lift_t633_enqueue(const char *data,size_t size) {
 unsigned h=__atomic_load_n(&t633_queue.head,__ATOMIC_RELAXED);
 unsigned t=__atomic_load_n(&t633_queue.tail,__ATOMIC_ACQUIRE);
 if(size>T633_BATCH_BYTES || h-t>=T633_BATCH_COUNT || t633_queue.accepted>=256 || size>8388608u-t633_queue.accepted_bytes) { __atomic_fetch_add(&t633_queue.dropped,1,__ATOMIC_RELAXED);return 0; }
 ++t633_queue.accepted;t633_queue.accepted_bytes+=size;
 memcpy(t633_queue.data[h%T633_BATCH_COUNT],data,size);t633_queue.sizes[h%T633_BATCH_COUNT]=size;
 __atomic_store_n(&t633_queue.head,h+1,__ATOMIC_RELEASE);return 1;
}
/* Called only by sampler; sink may block. Failed writes count as lost batches. */
static void lift_t633_drain(int (*sink)(const char*,size_t)) {
 unsigned t=__atomic_load_n(&t633_queue.tail,__ATOMIC_RELAXED);
 unsigned h=__atomic_load_n(&t633_queue.head,__ATOMIC_ACQUIRE);
 while(t!=h) {
  if(!sink(t633_queue.data[t%T633_BATCH_COUNT],t633_queue.sizes[t%T633_BATCH_COUNT]))__atomic_fetch_add(&t633_queue.dropped,1,__ATOMIC_RELAXED);
  __atomic_store_n(&t633_queue.tail,++t,__ATOMIC_RELEASE);
 }
}
