/* Open C gives a thread an ~8 KB stack unless asked otherwise: far too little for the game's
 * worker threads or SDL's timer thread. NFSIISE.pro links with --wrap=pthread_create so every
 * pthread_create lands here and gets at least 512 KB (as in the GoldenEye / PaperBoat ports). */
#include <pthread.h>
#include <stddef.h>

int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*fn)(void *), void *arg)
{
    const size_t kMinStack = 512 * 1024;
    pthread_attr_t a;
    size_t size = 0;
    if (attr != NULL)
        a = *attr;
    else
        pthread_attr_init(&a);
    if (pthread_attr_getstacksize(&a, &size) != 0 || size < kMinStack)
        pthread_attr_setstacksize(&a, kMinStack);
    return __real_pthread_create(thread, &a, fn, arg);
}
