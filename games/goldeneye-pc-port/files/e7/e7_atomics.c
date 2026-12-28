/* shared_ptr reference counts for the E7 (-Wl,--wrap=..., see GoldenEye.pro):
 * libstdc++ here has no atomic builtins and takes one global pthread mutex
 * (~68 us on the phone) for every copy and release. */
#ifndef E7PROF
static inline int FetchAdd(volatile int* p, int v) {
    int old, tmp, fail;
    __asm__ volatile("1: ldrex   %0, [%3]\n"
                     "   add     %1, %0, %4\n"
                     "   strex   %2, %1, [%3]\n"
                     "   teq     %2, #0\n"
                     "   bne     1b\n"
                     : "=&r"(old), "=&r"(tmp), "=&r"(fail)
                     : "r"(p), "r"(v)
                     : "cc", "memory");
    return old;
}
int __wrap__ZN9__gnu_cxx18__exchange_and_addEPVii(volatile int* mem, int val) {
    return FetchAdd(mem, val);
}
void __wrap__ZN9__gnu_cxx12__atomic_addEPVii(volatile int* mem, int val) {
    FetchAdd(mem, val);
}

/* SDL_AtomicLock (-Wl,--wrap): SDL's version polls with SDL_Delay(0), which on
 * Symbian returns at once to a high-priority thread. The scheduler thread
 * (input, EPriorityMuchMore) then starved the Qt thread that held the lock:
 * nothing ran any more and the game froze (ge007.log of 4.7.15: the scheduler
 * always in User::After, no frame for good). A real sleep lets the holder run. */
#include <SDL_atomic.h>
void e7ShortSleep(void);   /* e7_diag.cpp */
void __wrap_SDL_AtomicLock(SDL_SpinLock *l)
{
    while (!SDL_AtomicTryLock(l)) e7ShortSleep();
}
#endif
