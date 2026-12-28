// pthread condition variables for everything linked into PaperBoat.exe.
//
// Open C's pthread_cond_* keeps its waiters in a head/tail queue that a timed
// wait corrupts when it times out while another thread signals: the VI ticker
// (std::condition_variable::wait_until, 60+ times a second) died after a few
// minutes with an access violation writing 0x4 inside libpthread.dll, and the
// game froze. PaperBoat.pro links with --wrap for every pthread_cond_* call,
// so libsymcxx (std::condition_variable), SDL and the game land here instead.
//
// Each waiter is a node on its own stack with a semaphore; one global lock
// guards all the queues (the critical sections are a few pointer moves).
// Whether a wait was signalled is decided by the node's flag under that lock,
// never by the semaphore's return value (EKA2L1 returns KErrNone on timeout).
// A timed wait uses a fresh semaphore, so a token that arrives after the
// timeout is thrown away with it; untimed waits reuse pooled semaphores.

#include <e32std.h>
#include <errno.h>
#include <pthread.h>
#include <sys/time.h>
#include <hal.h>
#include "../e7_fastlock.h"

namespace {

struct Waiter {
    Waiter* next;
    RSemaphore sem;
    bool signaled;
};

RFastLock sLock;
volatile TInt sLockClaim = 0;
volatile TInt sLockReady = 0;

const int kPoolMax = 64;
RSemaphore sPool[kPoolMax];
int sPoolCount = 0;

void Lock() {
    if (!sLockReady) {
        if (User::LockedInc(const_cast<TInt&>(sLockClaim)) == 0) {
            sLock.CreateLocal();
            sLockReady = 1;
        } else {
            while (!sLockReady) {
                User::AfterHighRes(50);
            }
        }
    }
    sLock.Wait();
}

void Unlock() {
    sLock.Signal();
}

Waiter*& Head(pthread_cond_t* cond) {
    return reinterpret_cast<Waiter*&>(cond->iQueue.iHead);
}

Waiter*& Tail(pthread_cond_t* cond) {
    return reinterpret_cast<Waiter*&>(cond->iQueue.iTail);
}

// under the lock
void Append(pthread_cond_t* cond, Waiter* w) {
    w->next = NULL;
    if (Tail(cond) != NULL) {
        Tail(cond)->next = w;
    } else {
        Head(cond) = w;
    }
    Tail(cond) = w;
}

// under the lock
Waiter* PopHead(pthread_cond_t* cond) {
    Waiter* w = Head(cond);
    if (w != NULL) {
        Head(cond) = w->next;
        if (Head(cond) == NULL) {
            Tail(cond) = NULL;
        }
        w->next = NULL;
    }
    return w;
}

// under the lock
void Remove(pthread_cond_t* cond, Waiter* w) {
    Waiter* prev = NULL;
    for (Waiter* it = Head(cond); it != NULL; prev = it, it = it->next) {
        if (it == w) {
            if (prev != NULL) {
                prev->next = w->next;
            } else {
                Head(cond) = w->next;
            }
            if (Tail(cond) == w) {
                Tail(cond) = prev;
            }
            w->next = NULL;
            return;
        }
    }
}

// microseconds until abstime (CLOCK_REALTIME), clamped to what Wait takes
TInt MicrosUntil(const struct timespec* abstime) {
    struct timeval now;
    gettimeofday(&now, NULL);
    const long long us = (long long) (abstime->tv_sec - now.tv_sec) * 1000000LL +
                         (abstime->tv_nsec / 1000 - now.tv_usec);
    if (us <= 0) {
        return 0;
    }
    return us > 0x7fffffffLL ? 0x7fffffff : (TInt) us;
}

inline void Release(pthread_mutex_t* m) { pthread_mutex_unlock(m); }
inline void Retake(pthread_mutex_t* m) { pthread_mutex_lock(m); }
inline void Release(E7FastLock* l) { e7fl_unlock(l); }
inline void Retake(E7FastLock* l) { e7fl_lock(l); }

template <class M>
int Wait(pthread_cond_t* cond, M* mutex, const struct timespec* abstime) {
    Waiter w;
    w.signaled = false;

    Lock();
    TInt err = KErrNone;
    if (abstime == NULL && sPoolCount > 0) {
        w.sem = sPool[--sPoolCount];
    } else {
        err = w.sem.CreateLocal(0);
    }
    if (err != KErrNone) {
        Unlock();
        return EAGAIN;
    }
    Append(cond, &w);
    Unlock();

    Release(mutex);
    if (abstime == NULL) {
        w.sem.Wait();
    } else {
        const TInt us = MicrosUntil(abstime);
        if (us > 0) {
            w.sem.Wait(us);
        }
    }

    Lock();
    const bool timedOut = !w.signaled;
    if (timedOut) {
        Remove(cond, &w);
    }
    if (abstime == NULL && sPoolCount < kPoolMax) {
        // untimed: woken only by Signal, so the semaphore is back at 0
        sPool[sPoolCount++] = w.sem;
    } else {
        w.sem.Close();
    }
    Unlock();

    Retake(mutex);
    return timedOut ? ETIMEDOUT : 0;
}

} // namespace

extern "C" int __wrap_pthread_cond_init(pthread_cond_t* cond, const pthread_condattr_t*) {
    cond->iState = _EInitialized;
    Head(cond) = NULL;
    Tail(cond) = NULL;
    return 0;
}

extern "C" int __wrap_pthread_cond_destroy(pthread_cond_t*) {
    return 0;
}

extern "C" int __wrap_pthread_cond_wait(pthread_cond_t* cond, pthread_mutex_t* mutex) {
    return Wait(cond, mutex, NULL);
}

extern "C" int __wrap_pthread_cond_timedwait(pthread_cond_t* cond, pthread_mutex_t* mutex,
                                             const struct timespec* abstime) {
    return Wait(cond, mutex, abstime);
}

extern "C" int __wrap_pthread_cond_signal(pthread_cond_t* cond) {
    Lock();
    if (Waiter* w = PopHead(cond)) {
        w->signaled = true;
        w->sem.Signal();
    }
    Unlock();
    return 0;
}

extern "C" int __wrap_pthread_cond_broadcast(pthread_cond_t* cond) {
    Lock();
    while (Waiter* w = PopHead(cond)) {
        w->signaled = true;
        w->sem.Signal();
    }
    Unlock();
    return 0;
}

// ---- e7_fastlock.h ----

namespace {
inline RFastLock& Native(E7FastLock* l) { return *reinterpret_cast<RFastLock*>(l->lock); }
typedef char FastLockFits[sizeof(RFastLock) <= sizeof(((E7FastLock*) 0)->lock) ? 1 : -1];
}

extern "C" int e7fl_init(E7FastLock* l, const void*) {
    Lock();
    if (!l->ready) {
        RFastLock fresh;
        if (fresh.CreateLocal() != KErrNone) {
            User::Panic(_L("e7fastlock"), 1);
        }
        Native(l) = fresh;
        l->ready = 1;
    }
    Unlock();
    return 0;
}

extern "C" int e7fl_lock(E7FastLock* l) {
    if (!l->ready) {
        e7fl_init(l, NULL);
    }
    Native(l).Wait();
    return 0;
}

extern "C" int e7fl_unlock(E7FastLock* l) {
    Native(l).Signal();
    return 0;
}

extern "C" int e7fl_cond_wait(pthread_cond_t* cond, E7FastLock* l) {
    return Wait(cond, l, NULL);
}

extern "C" int e7fl_cond_timedwait(pthread_cond_t* cond, E7FastLock* l, const struct timespec* abstime) {
    return Wait(cond, l, abstime);
}

// ---- the clock ----
//
// libsymcxx's symcxx_clock_gettime (what clock_gettime and std::chrono become)
// fakes CLOCK_MONOTONIC from gettimeofday under a pthread mutex: ~91 us a read
// on the phone. Monotonic time comes from the kernel's fast counter instead,
// other clocks from the original. -Wl,--wrap=symcxx_clock_gettime

extern "C" int __real_symcxx_clock_gettime(clockid_t id, struct timespec* ts);
extern "C" int __wrap_symcxx_clock_gettime(clockid_t id, struct timespec* ts) {
    const int kMonotonic = 4;   // libsymcxx's CLOCK_MONOTONIC (Open C has none)
    static TInt freq = 0;
    static TBool up = ETrue;
    static TUint32 last = 0;
    static TUint64 high = 0;    // wraps of the 32-bit counter, in counts
    if (id != kMonotonic || ts == NULL || freq < 0) {
        return __real_symcxx_clock_gettime(id, ts);
    }
    Lock();
    if (freq == 0) {
        TInt f = 0, countsUp = 1;
        if (HAL::Get(HALData::EFastCounterFrequency, f) != KErrNone || f <= 0) {
            f = -1;
        }
        if (HAL::Get(HALData::EFastCounterCountsUp, countsUp) == KErrNone) {
            up = countsUp != 0;
        }
        freq = f;
        if (f < 0) {
            Unlock();
            return __real_symcxx_clock_gettime(id, ts);
        }
    }
    TUint32 c = User::FastCounter();
    if (!up) {
        c = ~c;
    }
    if (c < last) {
        high += TUint64(1) << 32;
    }
    last = c;
    const TUint64 counts = high + c;
    Unlock();
    ts->tv_sec = (time_t) (counts / TUint64(freq));
    ts->tv_nsec = (long) ((counts % TUint64(freq)) * 1000000000ULL / TUint64(freq));
    return 0;
}
