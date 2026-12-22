/* SPDX-License-Identifier: MIT */
#include <pthread.h>
#include <stdlib.h>
#include <errno.h>
#include "lift_frame_accounting.h"
#ifdef __SWITCH__
#include <switch.h>
void lift_2c0_forget_handle(uint32_t);
Result __real_threadWaitForExit(Thread*);
Result __wrap_threadWaitForExit(Thread* t){Result rc=__real_threadWaitForExit(t);lift_frame_aux_join(t->handle,rc);if(!rc)lift_2c0_forget_handle(t->handle);return rc;}
#endif
struct FrameStart {void*(*start)(void*);void* arg;};
static void frame_cleanup(void* p){(void)p;lift_frame_aux_end();}
static void* frame_start(void* p){struct FrameStart saved=*(struct FrameStart*)p;free(p);lift_frame_aux_start(0);void* result;pthread_cleanup_push(frame_cleanup,NULL);result=saved.start(saved.arg);pthread_cleanup_pop(1);return result;}
static int frame_create(pthread_t* t,const pthread_attr_t* a,void*(*fn)(void*),void* arg);

#define LIFT_VC_DEFAULT_STACK_SIZE 0x400000u

int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*start)(void *), void *arg) {
    pthread_attr_t local;
    int initialized = 0;
    int rc;
    if (!attr) {
        rc = pthread_attr_init(&local);
        if (rc) return rc;
        initialized = 1;
    } else {
        size_t size;
        void *address;
        rc = pthread_attr_getstacksize(attr, &size);
        if (rc) return rc;
        rc = pthread_attr_getstackaddr(attr, &address);
        if (rc) return rc;
        if (size || address) return frame_create(thread, attr, start, arg);
        local = *attr;
    }
    rc = pthread_attr_setstacksize(&local, LIFT_VC_DEFAULT_STACK_SIZE);
    if (!rc) rc = frame_create(thread, &local, start, arg);
    if (initialized) (void)pthread_attr_destroy(&local);
    return rc;
}

static int frame_create(pthread_t* t,const pthread_attr_t* a,void*(*fn)(void*),void* arg){struct FrameStart* p=malloc(sizeof *p);if(!p)return ENOMEM;*p=(struct FrameStart){fn,arg};int rc=__real_pthread_create(t,a,frame_start,p);if(rc)free(p);return rc;}
