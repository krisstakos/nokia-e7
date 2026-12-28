/*
 * E7 diagnostics for the kernel heartbeat (port/src/libultra.c, D38): Symbian
 * has no signals or backtrace(), so a stalled game thread is located by
 * reading its registers with RThread::Context (briefly suspended). The PC and
 * LR are logged; symbolize them against GoldenEye.sym (e7/README.md).
 */
#ifndef _UNICODE
#define _UNICODE
#endif
#include <e32std.h>
#include <hal.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "e7_diag.h"

#include <stdio.h>
#include <stdint.h>
extern "C" void sysLogPrintf(int level, const char *fmt, ...);

extern "C" unsigned long e7ThreadId(void)
{
    return (unsigned long)(TUint)RThread().Id();
}

/* The N64 OS is preemptive by priority (scheduler 30 > audio 20 > game 10);
 * the port's pthreads all start at the Qt thread's priority, so on the single
 * core the audio chain (VI tick -> scheduler -> audio thread) queued behind
 * 70-80 ms render frames and the sound broke up. Same order on Symbian,
 * process-relative, render (Qt thread) at Normal with the game thread. */
extern "C" void e7ThreadPriority(int n64pri)
{
    RThread().SetPriority(n64pri >= 30 ? EPriorityMuchMore
                        : n64pri >= 20 ? EPriorityMore : EPriorityNormal);
}

/* Symbian starts every thread with the VFP in full IEEE mode: each denormal
 * operand or result traps into the kernel's support code, and the VFP11 waits
 * for possible traps. RunFast flushes denormals to zero in hardware, as the
 * N64's CPU was set up to do. */
int e7RunFast = 1;
extern "C" void e7FpRunFast(void)
{
    if (e7RunFast) User::SetFloatingPointMode(EFpModeRunFast);
}

enum { MAX_CPU = 12 };
static struct { TUint id; const char *name; RThread h; TInt64 last; int open; } s_cpu[MAX_CPU];
static volatile int s_ncpu;
static RFastLock s_cpuLock;
static int s_cpuLockOk;

/* first call: the main thread at startup, before any other thread exists */
extern "C" void e7CpuRegister(const char *name)
{
    if (!s_cpuLockOk) s_cpuLockOk = s_cpuLock.CreateLocal() == KErrNone;
    if (!s_cpuLockOk) return;
    s_cpuLock.Wait();
    if (s_ncpu < MAX_CPU) {
        const int i = s_ncpu;
        s_cpu[i].id = (TUint)RThread().Id();
        s_cpu[i].name = name;
        s_cpu[i].open = s_cpu[i].h.Open(RThread().Id()) == KErrNone;   /* process-owned handle */
        s_ncpu = i + 1;
    }
    s_cpuLock.Signal();
}

/* render thread only */
static TUint fastUs(int who)
{
    static struct { TUint last; TUint64 total; } s[2];
    TUint &last = s[who].last;
    TUint64 &total = s[who].total;
    static TInt freq = 0;
    if (!freq && HAL::Get(HALData::EFastCounterFrequency, freq) != KErrNone) freq = 1000000;
    const TUint now = User::FastCounter();
    total += TUint(now - last);
    last = now;
    return TUint(total * 1000000 / TUint(freq));
}

extern "C" void e7CpuReport(char *buf, int len)
{
    static TUint lastWall = 0;
    const TUint wall = fastUs(0), span = wall - lastWall;
    lastWall = wall;
    int used = snprintf(buf, len, "cpu:"), sum = 0;
    for (int i = 0; i < s_ncpu; i++) {
        TTimeIntervalMicroSeconds t;
        if (!s_cpu[i].open || s_cpu[i].h.GetCpuTime(t) != KErrNone) continue;
        const TInt64 d = t.Int64() - s_cpu[i].last;
        s_cpu[i].last = t.Int64();
        const int permil = span ? (int)(d * 1000 / span) : 0;
        sum += permil;
        if (used < len) used += snprintf(buf + used, len - used, " %s %d.%d%%", s_cpu[i].name, permil / 10, permil % 10);
    }
    if (used < len) snprintf(buf + used, len - used, " | all %d.%d%%", sum / 10, sum % 10);
}

/* The sampler (from the SpaghettiKart port): every 3 ms, the registers and
 * return addresses of the registered thread that ran most since the last
 * sample. 25 s into a level it removes sample.on, runs the speed test stretches
 * (e7TestNext; only with speedtest.on), samples for ~20 s and writes samples.bin. */
extern "C" int g_StageNum;
volatile int e7TestMode = -1;
static volatile int s_test;   /* 0 off, 1 asked for, 2 stretches running, 3 sampling */
static volatile int s_testStep;
extern "C" int e7TestNext(void)
{
    static const signed char order[] = { 0, 1, 2, 3, 0, 1, 2, 3, 0 };
    if (s_test != 2) return e7TestMode = -1;
    if (s_testStep >= (int)sizeof(order)) { s_test = 3; return e7TestMode = -1; }
    return e7TestMode = order[s_testStep++];
}
extern "C" unsigned e7ThreadCpuUs(void)
{
    TTimeIntervalMicroSeconds t(0);
    return RThread().GetCpuTime(t) == KErrNone ? (unsigned)t.Int64() : 0;
}
extern "C" void e7ShortSleep(void) { User::AfterHighRes(500); }

/* every thread on the phone over 1% since the last call, ours or not */
extern "C" void e7SystemCpuReport(char *buf, int len)
{
    enum { MAXT = 400 };
    static struct { TUint id; TInt64 us; } old[MAXT], cur[MAXT];
    static int nold;
    static TUint lastWall;
    static struct { int permil; char name[40]; } top[14];
    const TUint wall = fastUs(1), span = wall - lastWall;
    lastWall = wall;
    int n = 0, nt = 0, all = 0;
    TFindThread find(_L("*"));
    TFullName full;
    while (find.Next(full) == KErrNone && n < MAXT) {
        RThread t;
        if (t.Open(find) != KErrNone) continue;
        TTimeIntervalMicroSeconds c;
        const TInt err = t.GetCpuTime(c);
        const TUint id = (TUint)t.Id();
        t.Close();
        if (err != KErrNone) continue;
        cur[n].id = id; cur[n].us = c.Int64(); n++;
        for (int i = 0; i < nold; i++) {
            if (old[i].id != id) continue;
            const int pm = span ? (int)((c.Int64() - old[i].us) * 1000 / span) : 0;
            const TBool idle = full.Right(6) == _L("::Null");
            if (!idle) all += pm;
            if (pm >= 10 && nt < 14) {
                top[nt].permil = pm;
                int k = 0;
                for (int j = 0; j < full.Length() && k < 39; j++) {
                    if (full[j] == '[') { while (j < full.Length() && full[j] != ']') j++; continue; }
                    top[nt].name[k++] = (char)full[j];
                }
                top[nt].name[k] = 0;
                nt++;
            }
            break;
        }
    }
    memcpy(old, cur, sizeof(cur[0]) * n);
    nold = n;
    int used = snprintf(buf, len, "phone: busy %d.%d%%", all / 10, all % 10);
    for (int i = 0; i < nt && used < len; i++)
        used += snprintf(buf + used, len - used, ", %s %d.%d", top[i].name, top[i].permil / 10, top[i].permil % 10);
}

enum { SW = 13, MAXS = 6000 };
static void *samplerMain(void *)
{
    int inLevel = 0;
    while (inLevel < 25) { User::After(1000000); inLevel = g_StageNum != 90 ? inLevel + 1 : 0; }
    remove("sample.on");   /* one run, finished or not */
    FILE *st = fopen("speedtest.on", "rb");
    if (st) { fclose(st); remove("speedtest.on"); }
    s_test = st ? 2 : 3;
    while (s_test == 2) User::After(500000);
    TUint *rec = (TUint *)malloc(MAXS * SW * 4);
    if (!rec) return 0;
    RThread().SetPriority(EPriorityMuchMore);
    TModuleMemoryInfo mi;
    if (RProcess().GetMemoryInfo(mi) != KErrNone) { free(rec); return 0; }
    const TUint lo = mi.iCodeBase, hi = lo + mi.iCodeSize;
    const int nt = s_ncpu;
    TInt64 last[MAX_CPU];
    TThreadStackInfo si[MAX_CPU];
    int have[MAX_CPU];
    for (int i = 0; i < nt; i++) {
        TTimeIntervalMicroSeconds t;
        have[i] = s_cpu[i].open && s_cpu[i].h.StackInfo(si[i]) == KErrNone;
        last[i] = s_cpu[i].open && s_cpu[i].h.GetCpuTime(t) == KErrNone ? t.Int64() : 0;
    }
    TInt freq = 1000000;
    HAL::Get(HALData::EFastCounterFrequency, freq);
    TUint fc = User::FastCounter();
    int n = 0;
    while (n < MAXS && g_StageNum != 90) {
        User::AfterHighRes(3000);
        int best = -1;
        TInt64 most = 0, sum = 0;
        for (int i = 0; i < nt; i++) {
            TTimeIntervalMicroSeconds t;
            if (!s_cpu[i].open || s_cpu[i].h.GetCpuTime(t) != KErrNone) continue;
            const TInt64 d = t.Int64() - last[i];
            last[i] = t.Int64();
            sum += d;
            if (d > most) { most = d; best = i; }
        }
        const TUint now = User::FastCounter(), wall = TUint(TUint64(TUint(now - fc)) * 1000000 / TUint(freq));
        fc = now;
        TUint *r = rec + n * SW;
        memset(r, 0, SW * 4);
        r[0] = TUint(best + 1);
        r[1] = wall;
        r[2] = TUint(sum);
        if (best >= 0) {
            TUint regs[32];
            TPtr8 d((TUint8 *)regs, sizeof(regs));
            s_cpu[best].h.Context(d);
            if (d.Length() >= 16 * 4) {
                r[3] = regs[15];
                r[4] = regs[14];
                const TUint sp = regs[13];
                int k = 0;
                if (have[best] && sp >= si[best].iLimit && sp < si[best].iBase)
                    for (const TUint *w = (const TUint *)(sp & ~3u); w < (const TUint *)si[best].iBase && w < (const TUint *)(sp & ~3u) + 1024 && k < 8; w++)
                        if (*w >= lo && *w < hi && !(*w & 3)) r[5 + k++] = *w;
            }
        }
        n++;
    }
    RThread().SetPriority(EPriorityLess);
    FILE *f = fopen("samples.bin", "wb");
    if (f) {
        TUint hdr[5] = { 0x32504d53 /* SMP2 */, lo, (TUint)mi.iCodeSize, (TUint)n, (TUint)nt };
        fwrite(hdr, 4, 5, f);
        for (int i = 0; i < nt; i++) { char nm[16] = { 0 }; strncpy(nm, s_cpu[i].name, 15); fwrite(nm, 1, 16, f); }
        fwrite(rec, SW * 4, n, f);
        fclose(f);
    }
    free(rec);
    return 0;
}

extern "C" int e7Testing(void) { return s_test; }
extern "C" void e7SamplerStart(void)
{
    FILE *f = fopen("sample.on", "rb");
    if (!f) return;
    fclose(f);
    s_test = 1;
    pthread_t t;
    if (pthread_create(&t, 0, samplerMain, 0) == 0) pthread_detach(t);
}

extern "C" void e7DumpThread(unsigned long tid, const char *name)
{
    RThread t;
    if (t.Open(TThreadId((TUint)tid)) != KErrNone) {
        sysLogPrintf(3, "thread %lu %s: cannot open", tid, name);
        return;
    }
    TBuf8<32 * 4> regs;   // TArmRegSet: R0..R15, CPSR (+ spare)
    t.Suspend();
    t.Context(regs);
    t.Resume();
    const TUint32 *r = (const TUint32 *)regs.Ptr();
    if (regs.Length() >= 16 * 4)
    {
        sysLogPrintf(3, "thread %lu %s: pc=%08x lr=%08x sp=%08x r0=%08x",
                     tid, name, r[15], r[14], r[13], r[0]);
        // code addresses on its stack (newest first), absolute: symbolize
        // against GoldenEye.sym with the e7DumpThread address printed here
        // (the exe's code is relocated at load; sysImageBase is 0 on E7)
        TThreadStackInfo si;
        if (t.StackInfo(si) == KErrNone && r[13] >= si.iLimit && r[13] < si.iBase) {
            const uintptr_t me = (uintptr_t)&e7DumpThread, lo = me > 0x00a00000 ? me - 0x00a00000 : 0x1000, hi = me + 0x00a00000;
            char line[400];
            int used = 0, found = 0;
            for (const TUint32 *p = (const TUint32 *)r[13]; (TLinAddr)(p + 1) <= si.iBase && found < 28; p++) {
                if (*p >= lo && *p < hi) {
                    used += snprintf(line + used, sizeof(line) - used, " %x", (unsigned)*p);
                    if (used >= (int)sizeof(line)) break;
                    found++;
                }
            }
            sysLogPrintf(3, "thread %lu %s: stack code refs (e7DumpThread at %x):%s", tid, name,
                         (unsigned)me, found ? line : " none");
        }
    }
    else
        sysLogPrintf(3, "thread %lu %s: no context (%d bytes)", tid, name,
                     regs.Length());
    t.Close();
}
