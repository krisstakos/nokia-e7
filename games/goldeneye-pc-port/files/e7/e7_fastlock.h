/*
 * A cheap lock for the port layer on the Nokia E7. An Open C
 * pthread_mutex_lock + unlock costs ~68 us on the phone, and the message
 * queues and osSetIntMask (port/src/libultra.c) take hundreds a frame.
 * RFastLock makes no kernel call unless the lock is contended, and then it
 * waits in the kernel, so a high-priority thread never spins on a lower one.
 * Implemented in e7/qt/e7_condvar.cpp, next to the condition variables.
 * Not recursive, like the default pthread mutex it replaces.
 */
#ifndef E7_FASTLOCK_H
#define E7_FASTLOCK_H
#include <pthread.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct E7FastLock { volatile int ready; int lock[4]; } E7FastLock;   /* all zero = unlocked */
int e7fl_init(E7FastLock *l, const void *unused);
int e7fl_lock(E7FastLock *l);
int e7fl_unlock(E7FastLock *l);
int e7fl_cond_wait(pthread_cond_t *cond, E7FastLock *l);
int e7fl_cond_timedwait(pthread_cond_t *cond, E7FastLock *l, const struct timespec *abstime);
#ifdef __cplusplus
}
#endif
#endif
