// Force-included into the miniaudio user (HMAS.cpp): Open C has no
// scheduling-inheritance control and declares select() in <sys/select.h>.
#pragma once
#include <pthread.h>
#include <sys/select.h>
#ifndef PTHREAD_EXPLICIT_SCHED
#define PTHREAD_EXPLICIT_SCHED 1
static inline int pthread_attr_setinheritsched(pthread_attr_t*, int) {
    return 0;
}
#endif
