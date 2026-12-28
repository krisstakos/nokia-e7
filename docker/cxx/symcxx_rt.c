/*
 * Itanium C++ ABI pieces the Symbian runtime does not provide, for code built
 * with the hosted GCC 14 libstdc++: __dso_handle and __cxa_atexit (static
 * destructors, thread_local cleanup). Destructors run from Open C's atexit()
 * in reverse registration order.
 */
#include <stdlib.h>
#include <pthread.h>

/* weak: Qt executables also link usrt2_2.lib (ucppfini.o), which has its own;
   whichever comes first must not make the other a duplicate definition */
__attribute__((weak)) void *__dso_handle = &__dso_handle;

typedef struct {
    void (*fn)(void *);
    void *arg;
} SymCxxDtor;

static SymCxxDtor *s_dtors;
static int s_count, s_cap;
static int s_hooked;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static void symcxx_run_dtors(void)
{
    for (;;) {
        SymCxxDtor d;
        pthread_mutex_lock(&s_lock);
        if (s_count == 0) {
            pthread_mutex_unlock(&s_lock);
            break;
        }
        d = s_dtors[--s_count];
        pthread_mutex_unlock(&s_lock);
        d.fn(d.arg);
    }
}

__attribute__((weak)) int __cxa_atexit(void (*fn)(void *), void *arg, void *dso)
{
    (void)dso;
    pthread_mutex_lock(&s_lock);
    if (!s_hooked) {
        s_hooked = 1;
        atexit(symcxx_run_dtors);
    }
    if (s_count == s_cap) {
        int cap = s_cap ? s_cap * 2 : 64;
        SymCxxDtor *n = (SymCxxDtor *)realloc(s_dtors, cap * sizeof(*n));
        if (!n) {
            pthread_mutex_unlock(&s_lock);
            return -1;
        }
        s_dtors = n;
        s_cap = cap;
    }
    s_dtors[s_count].fn = fn;
    s_dtors[s_count].arg = arg;
    s_count++;
    pthread_mutex_unlock(&s_lock);
    return 0;
}

/* glibc-style thread_local destructor hook used by libstdc++'s __cxa_thread_atexit
   fallback; process-exit semantics are good enough here */
int __cxa_thread_atexit_impl(void (*fn)(void *), void *arg, void *dso)
{
    return __cxa_atexit(fn, arg, dso);
}

/*
 * libstdc++ references these as weak undefined symbols (transactional-memory
 * clones in cow-stdexcept, the tzdb override hook, the pure-virtual handler).
 * elf2e32 crashes on weak imports that no DSO provides, so give them real
 * definitions. The _ITM_* ones are only reached from -fgnu-tm transactions,
 * which nothing on Symbian uses.
 */
static void symcxx_unreachable(void) { abort(); }
void _ITM_RU1(void) { symcxx_unreachable(); }
void _ITM_RU4(void) { symcxx_unreachable(); }
void _ITM_addUserCommitAction(void) { symcxx_unreachable(); }
void _ITM_memcpyRnWt(void) { symcxx_unreachable(); }
void _ITM_memcpyRtWn(void) { symcxx_unreachable(); }
void _ZGTtdlPv(void) { symcxx_unreachable(); }
void _ZGTtnaj(void) { symcxx_unreachable(); }
void __cxa_pure_virtual(void) { symcxx_unreachable(); }
/* __gnu_cxx::zoneinfo_dir_override(): no tzdata directory on the device */
const char *_ZN9__gnu_cxx21zoneinfo_dir_overrideEv(void) { return 0; }

/*
 * Open C's clock_gettime() is unusable for timing: CLOCK_MONOTONIC fails with
 * EINVAL (libstdc++'s steady_clock ignores the error) and CLOCK_REALTIME only
 * has whole-second resolution. libsymcxx's calls, and code built with
 * symbian_cxx_prefix.h, land here instead and use gettimeofday() (accurate to
 * the microsecond); the monotonic clock is clamped never to go backwards.
 */
#undef clock_gettime
#include <time.h>
#include <sys/time.h>
#include <errno.h>
int symcxx_clock_gettime(clockid_t id, struct timespec *ts)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static struct timespec last;
    struct timeval tv;
    if (id != CLOCK_REALTIME && id != CLOCK_MONOTONIC)
        return clock_gettime(id, ts);
    if (gettimeofday(&tv, NULL) != 0)
        return -1;
    ts->tv_sec = tv.tv_sec;
    ts->tv_nsec = tv.tv_usec * 1000L;
    if (id == CLOCK_REALTIME)
        return 0;
    pthread_mutex_lock(&lock);
    if (ts->tv_sec < last.tv_sec || (ts->tv_sec == last.tv_sec && ts->tv_nsec < last.tv_nsec))
        *ts = last;
    else
        last = *ts;
    pthread_mutex_unlock(&lock);
    return 0;
}

