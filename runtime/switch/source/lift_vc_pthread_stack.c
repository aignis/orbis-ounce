/* SPDX-License-Identifier: MIT */
#include <pthread.h>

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
        if (size || address) return __real_pthread_create(thread, attr, start, arg);
        local = *attr;
    }
    rc = pthread_attr_setstacksize(&local, LIFT_VC_DEFAULT_STACK_SIZE);
    if (!rc) rc = __real_pthread_create(thread, &local, start, arg);
    if (initialized) (void)pthread_attr_destroy(&local);
    return rc;
}
