// Debug aid (cmake -DE7_TRACE=ON): with -finstrument-functions on the game's C
// files, every function entry lands in a per-thread ring buffer. A helper
// thread rewrites trace.txt (next to the game data) once a second with the
// last entries of every thread, so after a thread dies the file shows what it
// was doing. Addresses: subtract e7g_apply_quality's runtime address printed
// in the file and add its link address from PaperBoat.sym.
#include <cstdint>
#include <cstdio>
#include <pthread.h>
#include <unistd.h>

#include "e7_frontend.h"
#include "port/os/OS.h"

#define NOINST __attribute__((no_instrument_function))

namespace {
constexpr int kSlots = 24;
constexpr int kDepth = 64;
struct Ring {
    volatile uintptr_t tid;
    volatile uint32_t pos;
    volatile uintptr_t fn[kDepth];
};
Ring sRings[kSlots];
volatile int sStarted;
volatile int sCrumbs[16];

NOINST Ring* RingFor(uintptr_t tid) {
    for (int i = 0; i < kSlots; i++) {
        if (sRings[i].tid == tid) {
            return &sRings[i];
        }
        if (sRings[i].tid == 0) {
            sRings[i].tid = tid;
            return &sRings[i];
        }
    }
    return &sRings[kSlots - 1];
}

NOINST void* Dumper(void*) {
    for (;;) {
        sleep(1);
        FILE* f = fopen("trace.txt", "w");
        if (f == nullptr) {
            continue;
        }
        fprintf(f, "ref e7g_apply_quality=%p\n", (void*) &e7g_apply_quality);
        {
            OS_BlockedWait w[32];
            const int n = OS_MesgSnapshotBlockedWaits(w, 32);
            fprintf(f, "blocked(%d):", n);
            for (int i = 0; i < n; i++) {
                fprintf(f, " [tid=%lx q=%p %s]", w[i].tid, (void*) w[i].mq, w[i].isSend ? "send" : "recv");
            }
            fprintf(f, "\n");
        }
        fprintf(f, "crumbs:");
        for (int i = 0; i < 16; i++) {
            fprintf(f, " %d", sCrumbs[i]);
        }
        fprintf(f, "\n");
        for (int i = 0; i < kSlots; i++) {
            if (sRings[i].tid == 0) {
                continue;
            }
            const uint32_t pos = sRings[i].pos;
            fprintf(f, "thread %lx pos=%u:", (unsigned long) sRings[i].tid, pos);
            for (int k = kDepth - 1; k >= 0; k--) {
                const uint32_t idx = (pos + kDepth - 1 - k) % kDepth;
                if (sRings[i].fn[idx] != 0) {
                    fprintf(f, " %lx", (unsigned long) sRings[i].fn[idx]);
                }
            }
            fprintf(f, "\n");
        }
        fclose(f);
    }
    return nullptr;
}
} // namespace

extern "C" NOINST void __cyg_profile_func_enter(void* fn, void* caller) {
    (void) caller;
    if (!sStarted) {
        sStarted = 1;
        pthread_t t;
        pthread_create(&t, nullptr, Dumper, nullptr);
    }
    Ring* r = RingFor((uintptr_t) pthread_self());
    const uint32_t p = r->pos;
    r->fn[p % kDepth] = (uintptr_t) fn;
    r->pos = p + 1;
}

extern "C" NOINST void __cyg_profile_func_exit(void* fn, void* caller) {
    (void) fn;
    (void) caller;
}

// Breadcrumbs: e7_crumb(slot, value) from any thread; the last values are in
// trace.txt after the thread dies. Starts the dumper on first use.
extern "C" NOINST void e7_crumb(int slot, int value) {
    if (!sStarted) {
        sStarted = 1;
        pthread_t t;
        pthread_create(&t, nullptr, Dumper, nullptr);
    }
    sCrumbs[slot & 15] = value;
}
