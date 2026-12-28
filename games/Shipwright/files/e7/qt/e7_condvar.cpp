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

int Wait(pthread_cond_t* cond, pthread_mutex_t* mutex, const struct timespec* abstime) {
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

    pthread_mutex_unlock(mutex);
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

    pthread_mutex_lock(mutex);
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
