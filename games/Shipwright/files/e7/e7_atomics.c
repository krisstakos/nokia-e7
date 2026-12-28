/* Lock-free replacements for the hosted libstdc++/libatomic helpers
 * (-Wl,--wrap=..., see Shipwright.pro).
 *
 * The nokia-cxx libstdc++ was configured without atomic builtins, so
 * __gnu_cxx::__exchange_and_add / __atomic_add (every shared_ptr copy and
 * release: ~10k call sites here) take one global pthread mutex, and so do the
 * libatomic __atomic_*_8 / _1 helpers. An Open C mutex lock+unlock costs ~68 us
 * on the E7 and a SpaghettiKart race frame did 3000-9000 of them: most of its 120+ ms.
 *
 * The ARM1136 is ARMv6: word LDREX/STREX are there (the byte/doubleword forms
 * are ARMv6K, so those sizes use a word spinlock instead). The phone is single
 * core; the DMB keeps the ordering the originals gave.
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sched.h>

#define DMB() __asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(0) : "memory")

static inline int ll_add(volatile int *p, int v) /* returns the old value */
{
    int old, tmp, fail;
    DMB();
    __asm__ volatile(
        "1: ldrex   %0, [%3]\n"
        "   add     %1, %0, %4\n"
        "   strex   %2, %1, [%3]\n"
        "   teq     %2, #0\n"
        "   bne     1b\n"
        : "=&r"(old), "=&r"(tmp), "=&r"(fail)
        : "r"(p), "r"(v)
        : "cc", "memory");
    DMB();
    return old;
}

/* __gnu_cxx::__exchange_and_add(volatile _Atomic_word*, int) */
int __wrap__ZN9__gnu_cxx18__exchange_and_addEPVii(volatile int *mem, int val)
{
    return ll_add(mem, val);
}

/* __gnu_cxx::__atomic_add(volatile _Atomic_word*, int) */
void __wrap__ZN9__gnu_cxx12__atomic_addEPVii(volatile int *mem, int val)
{
    ll_add(mem, val);
}

/* ---- the other sizes: one word spinlock around plain accesses ---- */

static volatile int s_lock;
void e7_spin_lock(void);
void e7_spin_unlock(void);

void e7_spin_lock(void)
{
    for (;;) {
        int old, fail;
        __asm__ volatile(
            "   ldrex   %0, [%2]\n"
            "   teq     %0, #0\n"
            "   strexeq %1, %3, [%2]\n"
            "   movne   %1, #1\n"
            : "=&r"(old), "=&r"(fail)
            : "r"(&s_lock), "r"(1)
            : "cc", "memory");
        if (!fail) break;
        /* held by a preempted thread (single core): let it run */
        sched_yield();
    }
    DMB();
}

void e7_spin_unlock(void)
{
    DMB();
    s_lock = 0;
}

uint64_t __wrap___atomic_load_8(const volatile void *p, int order)
{
    (void)order;
    e7_spin_lock();
    uint64_t v = *(const volatile uint64_t *)p;
    e7_spin_unlock();
    return v;
}

void __wrap___atomic_store_8(volatile void *p, uint64_t v, int order)
{
    (void)order;
    e7_spin_lock();
    *(volatile uint64_t *)p = v;
    e7_spin_unlock();
}

uint64_t __wrap___atomic_exchange_8(volatile void *p, uint64_t v, int order)
{
    (void)order;
    e7_spin_lock();
    uint64_t old = *(volatile uint64_t *)p;
    *(volatile uint64_t *)p = v;
    e7_spin_unlock();
    return old;
}

bool __wrap___atomic_compare_exchange_8(volatile void *p, void *expected, uint64_t desired,
                                        bool weak, int success, int failure)
{
    (void)weak; (void)success; (void)failure;
    e7_spin_lock();
    uint64_t cur = *(volatile uint64_t *)p;
    bool ok = cur == *(uint64_t *)expected;
    if (ok) *(volatile uint64_t *)p = desired;
    else *(uint64_t *)expected = cur;
    e7_spin_unlock();
    return ok;
}

uint64_t __wrap___atomic_fetch_add_8(volatile void *p, uint64_t v, int order)
{
    (void)order;
    e7_spin_lock();
    uint64_t old = *(volatile uint64_t *)p;
    *(volatile uint64_t *)p = old + v;
    e7_spin_unlock();
    return old;
}

bool __wrap___atomic_test_and_set(volatile void *p, int order)
{
    (void)order;
    e7_spin_lock();
    bool old = *(volatile unsigned char *)p != 0;
    *(volatile unsigned char *)p = 1;
    e7_spin_unlock();
    return old;
}

uint8_t __wrap___atomic_exchange_1(volatile void *p, uint8_t v, int order)
{
    (void)order;
    e7_spin_lock();
    uint8_t old = *(volatile uint8_t *)p;
    *(volatile uint8_t *)p = v;
    e7_spin_unlock();
    return old;
}
