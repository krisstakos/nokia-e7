/* Open C gives a thread an ~8 KB stack unless asked otherwise: far too little
 * for the game's N64 threads, SDL's timer thread or libstdc++. GoldenEye.pro
 * links with --wrap=pthread_create so every pthread_create lands here and gets
 * at least 256 KB (as in the Shipwright/PaperBoat E7 ports). The port's own
 * game threads already ask for PORT_THREAD_STACK. */
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include "e7_diag.h"

void sysLogPrintf(int level, const char *fmt, ...);
int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

/* every thread starts in RunFast mode (e7_diag.cpp) */
struct start { void *(*fn)(void *); void *arg; };
static void *trampoline(void *p)
{
    const struct start s = *(struct start *)p;
    free(p);
    e7FpRunFast();
    return s.fn(s.arg);
}

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*fn)(void *), void *arg)
{
    const size_t kMinStack = 256 * 1024;
    pthread_attr_t a;
    size_t size = 0;
    if (attr != NULL)
        a = *attr;
    else
        pthread_attr_init(&a);
    if (pthread_attr_getstacksize(&a, &size) != 0 || size < kMinStack) {
        size = kMinStack;
        pthread_attr_setstacksize(&a, size);
    }
    /* The phone refuses the game threads' 8 MB stacks (PORT_THREAD_STACK;
     * pthread_create returns EAGAIN -- the emulator and qemu accept them):
     * halve the stack until the thread is created, down to kMinStack. */
    int rc;
    struct start *s = malloc(sizeof(*s));
    if (s) { s->fn = fn; s->arg = arg; fn = trampoline; arg = s; }
    const size_t asked = size;
    while ((rc = __real_pthread_create(thread, &a, fn, arg)) != 0 && size > kMinStack) {
        size /= 2;
        if (size < kMinStack) size = kMinStack;
        pthread_attr_setstacksize(&a, size);
    }
    if (rc) free(s);
    if (size != asked)
        sysLogPrintf(rc ? 0 : 3, "e7 threads: %u KB stack refused, %s with %u KB (%d)",
                     (unsigned)(asked >> 10), rc ? "failed" : "created", (unsigned)(size >> 10), rc);
    return rc;
}
