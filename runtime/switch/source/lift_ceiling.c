/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lift_ceiling.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WINDOW 8192u
static struct { unsigned char lock; uint64_t last, flips, samples, sum; uint64_t ns[WINDOW]; } state;
static void lock(void){while(__atomic_test_and_set(&state.lock,__ATOMIC_ACQUIRE)) {}}
static void unlock(void){__atomic_clear(&state.lock,__ATOMIC_RELEASE);}
void lift_ceiling_record(uint64_t now_ns){
 lock();
 if(state.flips && now_ns>=state.last){uint64_t dt=now_ns-state.last;state.ns[state.samples%WINDOW]=dt;state.samples++;state.sum+=dt;}
 state.last=now_ns;state.flips++;
 unlock();
}
static int cmp(const void *a,const void *b){uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;return (x>y)-(x<y);}
size_t lift_ceiling_format(char *out,size_t cap){
 uint64_t values[WINDOW], flips, samples, sum;lock();flips=state.flips;samples=state.samples;sum=state.sum;size_t n=samples<WINDOW?(size_t)samples:WINDOW;memcpy(values,state.ns,n*sizeof(*values));unlock();
 qsort(values,n,sizeof(*values),cmp);uint64_t med=n?values[(n-1)/2]:0,p95=n?values[(95*n+99)/100-1]:0;
 int len=snprintf(out,cap,"CEILING_NOOP flips=%llu intervals=%llu window=%zu mean_ms=%.6f median_ms=%.6f p95_ms=%.6f\n",(unsigned long long)flips,(unsigned long long)samples,n,samples?(double)sum/(double)samples/1e6:0.0,(double)med/1e6,(double)p95/1e6);
 return len>=0 && (size_t)len<cap?(size_t)len:0;
}
