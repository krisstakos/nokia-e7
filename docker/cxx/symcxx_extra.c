/*
 * Runtime pieces for code built against libsymcxx that must be pulled in on
 * their own: an archive member separate from symcxx_rt.o, whose __dso_handle/
 * __cxa_atexit clash with usrt2_2.lib in Qt executables.
 */
#include <stdlib.h>
#include <pthread.h>

/*
 * libatomic. -march=armv6 only has word-sized LDREX/STREX, so GCC turns 1-, 2-
 * and 8-byte (and oversized) atomics into these calls. They serialise on a few
 * striped mutexes, which also orders memory as seq_cst; the E7 is single core.
 */
#include <stdint.h>
#include <string.h>

#define SYMCXX_ATOMIC_STRIPES 16
static pthread_mutex_t s_atomic_locks[SYMCXX_ATOMIC_STRIPES] = {
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
};
static pthread_mutex_t *symcxx_atomic_lock(const volatile void *p)
{
    pthread_mutex_t *m = &s_atomic_locks[((uintptr_t)p >> 4) % SYMCXX_ATOMIC_STRIPES];
    pthread_mutex_lock(m);
    return m;
}

/* the real names are GCC builtins, so define them through asm labels */
#define SYMCXX_ATOMIC_N(N, T)                                                                              \
    T symcxx_atomic_load_##N(const volatile void *p, int mo) __asm__("__atomic_load_" #N);               \
    T symcxx_atomic_load_##N(const volatile void *p, int mo)                                             \
    {                                                                                                     \
        pthread_mutex_t *m = symcxx_atomic_lock(p);                                                       \
        T v = *(const volatile T *)p;                                                                     \
        (void)mo;                                                                                         \
        pthread_mutex_unlock(m);                                                                          \
        return v;                                                                                         \
    }                                                                                                     \
    void symcxx_atomic_store_##N(volatile void *p, T v, int mo) __asm__("__atomic_store_" #N);           \
    void symcxx_atomic_store_##N(volatile void *p, T v, int mo)                                          \
    {                                                                                                     \
        pthread_mutex_t *m = symcxx_atomic_lock(p);                                                       \
        *(volatile T *)p = v;                                                                             \
        (void)mo;                                                                                         \
        pthread_mutex_unlock(m);                                                                          \
    }                                                                                                     \
    T symcxx_atomic_exchange_##N(volatile void *p, T v, int mo) __asm__("__atomic_exchange_" #N);        \
    T symcxx_atomic_exchange_##N(volatile void *p, T v, int mo)                                          \
    {                                                                                                     \
        pthread_mutex_t *m = symcxx_atomic_lock(p);                                                       \
        T old = *(volatile T *)p;                                                                         \
        *(volatile T *)p = v;                                                                             \
        (void)mo;                                                                                         \
        pthread_mutex_unlock(m);                                                                          \
        return old;                                                                                       \
    }                                                                                                     \
    _Bool symcxx_atomic_cas_##N(volatile void *p, void *expected, T desired, int smo, int fmo)          \
        __asm__("__atomic_compare_exchange_" #N);                                                         \
    _Bool symcxx_atomic_cas_##N(volatile void *p, void *expected, T desired, int smo, int fmo)          \
    {                                                                                                     \
        pthread_mutex_t *m = symcxx_atomic_lock(p);                                                       \
        T cur = *(volatile T *)p;                                                                         \
        _Bool ok = cur == *(T *)expected;                                                                 \
        if (ok)                                                                                           \
            *(volatile T *)p = desired;                                                                   \
        else                                                                                              \
            *(T *)expected = cur;                                                                         \
        (void)smo;                                                                                        \
        (void)fmo;                                                                                        \
        pthread_mutex_unlock(m);                                                                          \
        return ok;                                                                                        \
    }                                                                                                     \
    SYMCXX_ATOMIC_OP(N, T, add, old + v)                                                                  \
    SYMCXX_ATOMIC_OP(N, T, sub, old - v)                                                                  \
    SYMCXX_ATOMIC_OP(N, T, and, old & v)                                                                  \
    SYMCXX_ATOMIC_OP(N, T, or, old | v)                                                                   \
    SYMCXX_ATOMIC_OP(N, T, xor, old ^ v)                                                                  \
    SYMCXX_ATOMIC_OP(N, T, nand, ~(old & v))

/* __atomic_fetch_<op>_N returns the old value, __atomic_<op>_fetch_N the new one */
#define SYMCXX_ATOMIC_OP(N, T, OP, EXPR)                                                                   \
    T symcxx_atomic_fetch_##OP##_##N(volatile void *p, T v, int mo) __asm__("__atomic_fetch_" #OP "_" #N); \
    T symcxx_atomic_fetch_##OP##_##N(volatile void *p, T v, int mo)                                      \
    {                                                                                                     \
        pthread_mutex_t *m = symcxx_atomic_lock(p);                                                       \
        T old = *(volatile T *)p;                                                                         \
        *(volatile T *)p = (T)(EXPR);                                                                     \
        (void)mo;                                                                                         \
        pthread_mutex_unlock(m);                                                                          \
        return old;                                                                                       \
    }                                                                                                     \
    T symcxx_atomic_##OP##_fetch_##N(volatile void *p, T v, int mo) __asm__("__atomic_" #OP "_fetch_" #N); \
    T symcxx_atomic_##OP##_fetch_##N(volatile void *p, T v, int mo)                                      \
    {                                                                                                     \
        pthread_mutex_t *m = symcxx_atomic_lock(p);                                                       \
        T old = *(volatile T *)p;                                                                         \
        T nv = (T)(EXPR);                                                                                 \
        *(volatile T *)p = nv;                                                                            \
        (void)mo;                                                                                         \
        pthread_mutex_unlock(m);                                                                          \
        return nv;                                                                                        \
    }

SYMCXX_ATOMIC_N(1, uint8_t)
SYMCXX_ATOMIC_N(2, uint16_t)
SYMCXX_ATOMIC_N(8, uint64_t)

_Bool symcxx_atomic_test_and_set(volatile void *p, int mo) __asm__("__atomic_test_and_set");
_Bool symcxx_atomic_test_and_set(volatile void *p, int mo)
{
    pthread_mutex_t *m = symcxx_atomic_lock(p);
    _Bool was = *(volatile uint8_t *)p != 0;
    *(volatile uint8_t *)p = 1;
    (void)mo;
    pthread_mutex_unlock(m);
    return was;
}

/* generic (any size) forms */
void symcxx_atomic_load(size_t n, const volatile void *p, void *ret, int mo) __asm__("__atomic_load");
void symcxx_atomic_load(size_t n, const volatile void *p, void *ret, int mo)
{
    pthread_mutex_t *m = symcxx_atomic_lock(p);
    memcpy(ret, (const void *)p, n);
    (void)mo;
    pthread_mutex_unlock(m);
}
void symcxx_atomic_store(size_t n, volatile void *p, void *val, int mo) __asm__("__atomic_store");
void symcxx_atomic_store(size_t n, volatile void *p, void *val, int mo)
{
    pthread_mutex_t *m = symcxx_atomic_lock(p);
    memcpy((void *)p, val, n);
    (void)mo;
    pthread_mutex_unlock(m);
}
void symcxx_atomic_exchange(size_t n, volatile void *p, void *val, void *ret, int mo) __asm__("__atomic_exchange");
void symcxx_atomic_exchange(size_t n, volatile void *p, void *val, void *ret, int mo)
{
    pthread_mutex_t *m = symcxx_atomic_lock(p);
    memcpy(ret, (void *)p, n);
    memcpy((void *)p, val, n);
    (void)mo;
    pthread_mutex_unlock(m);
}
_Bool symcxx_atomic_cas(size_t n, volatile void *p, void *expected, void *desired, int smo, int fmo)
    __asm__("__atomic_compare_exchange");
_Bool symcxx_atomic_cas(size_t n, volatile void *p, void *expected, void *desired, int smo, int fmo)
{
    pthread_mutex_t *m = symcxx_atomic_lock(p);
    _Bool ok = memcmp((void *)p, expected, n) == 0;
    if (ok)
        memcpy((void *)p, desired, n);
    else
        memcpy(expected, (void *)p, n);
    (void)smo;
    (void)fmo;
    pthread_mutex_unlock(m);
    return ok;
}
_Bool symcxx_atomic_is_lock_free(size_t n, const volatile void *p) __asm__("__atomic_is_lock_free");
_Bool symcxx_atomic_is_lock_free(size_t n, const volatile void *p)
{
    (void)p;
    return n == 4;
}

/*
 * With eh_throw.o removed (throwing is drtaeabi's), these are only reached by
 * std::make_exception_ptr/std::rethrow_exception, whose libsupc++ exception
 * layout doesn't match drtaeabi's anyway.
 */
void *__cxa_init_primary_exception(void *obj, void *tinfo, void (*dest)(void *))
{
    (void)obj;
    (void)tinfo;
    (void)dest;
    abort();
    return 0;
}
int _Unwind_RaiseException(void *ucbp)
{
    (void)ucbp;
    abort();
    return 0;
}

/*
 * libsupc++'s eh_term_handler.o initialises __cxxabiv1::__terminate_handler
 * with &abort, a data relocation against an import that elf2e32 rejects
 * ("Import relocation does not refer to code segment"). It is replaced by this
 * definition (build-libstdcxx.sh deletes the original member).
 */
static void symcxx_default_terminate(void)
{
    abort();
}
void (*symcxx_terminate_handler)(void) __asm__("_ZN10__cxxabiv119__terminate_handlerE") = symcxx_default_terminate;

/*
 * Open C gives a thread a small default stack unless told otherwise, too little for
 * std::thread users (XML parsing, the game's worker pools). Code built with the
 * prefix header, and libsymcxx itself, call this instead of pthread_create.
 */
#define SYMCXX_MIN_THREAD_STACK (256 * 1024)
int symcxx_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg)
{
    pthread_attr_t a;
    size_t size = 0;
    if (attr)
        memcpy(&a, attr, sizeof(a));
    else
        pthread_attr_init(&a);
    if (pthread_attr_getstacksize(&a, &size) != 0 || size < SYMCXX_MIN_THREAD_STACK)
        pthread_attr_setstacksize(&a, SYMCXX_MIN_THREAD_STACK);
    return pthread_create(thread, &a, fn, arg);
}
