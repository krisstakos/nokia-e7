/*
 * Fixed-address memory on Symbian^3 for the N64 address conventions the game
 * relies on: the ROM image at the E7 cart base PORT_CART_BASE (absolute asset
 * symbols, port/src/romassets_*.s) and the 8 MB DRAM arena at
 * PORT_DRAM_V1_BASE (absolute symbols, port/src/dram_syms.S).
 *
 * Symbian has no mmap(MAP_FIXED). Instead one disconnected local chunk
 * reserves a large window of the process's local address space (reserving
 * costs no RAM); pages are committed only where the game needs them. The
 * kernel picks the window's base, so it must start below the cart address
 * and reach past the arena's end: e7MemCommitAt() fails (and the boot stops
 * with the reason in the log) otherwise.
 *
 * There is no KSEG0 mirror: 0x80000000 is ROM space on the phone. The E7
 * build sets PORT_DRAM_K0_BASE == PORT_DRAM_V1_BASE (e7/CMakeLists.txt).
 */
/* Symbian descriptors are 16-bit (euser exports only those) */
#ifndef _UNICODE
#define _UNICODE
#endif
#include <e32std.h>
#include <stdlib.h>
#include "e7_mem.h"

extern "C" void sysLogPrintf(int level, const char *fmt, ...);

namespace {
RChunk s_chunk;
bool s_open;
uintptr_t s_base;
size_t s_size;

/* A window from (wherever the kernel puts it) to past the arena's end. */
const TInt kReserve = 0x30000000;   /* 768 MB of address space, no RAM */
const TInt kPage = 0x1000;

bool openWindow()
{
    if (s_open)
        return true;
    TInt size = kReserve;
    TInt err = KErrNoMemory;
    /* halve until the kernel accepts; the window must still reach the arena */
    while (size >= 0x08000000 && (err = s_chunk.CreateDisconnectedLocal(0, 0, size)) != KErrNone)
        size >>= 1;
    if (err != KErrNone) {
        sysLogPrintf(0, "e7mem: CreateDisconnectedLocal failed (%d)", err);
        return false;
    }
    s_open = true;
    s_base = (uintptr_t)s_chunk.Base();
    s_size = (size_t)s_chunk.MaxSize();
    return true;
}
}

extern "C" void *e7MemCommitAt(uintptr_t addr, size_t len)
{
    if (!openWindow())
        return 0;
    uintptr_t lo = addr & ~(uintptr_t)(kPage - 1);
    uintptr_t hi = (addr + len + kPage - 1) & ~(uintptr_t)(kPage - 1);
    if (lo < s_base || hi > s_base + s_size) {
        sysLogPrintf(0, "e7mem: %08x..%08x is outside the reserved window %08x..%08x",
                     (unsigned)lo, (unsigned)hi, (unsigned)s_base, (unsigned)(s_base + s_size));
        return 0;
    }
    TInt err = s_chunk.Commit((TInt)(lo - s_base), (TInt)(hi - lo));
    if (err != KErrNone) {
        sysLogPrintf(0, "e7mem: commit %08x+%x failed (%d)", (unsigned)lo, (unsigned)(hi - lo), err);
        return 0;
    }
    Mem::FillZ((TAny *)lo, (TInt)(hi - lo));
    return (void *)addr;
}

/* ---- the process's own memory -------------------------------------------- */
namespace {
struct Range { uintptr_t lo, hi; };
const int kMaxHost = 128;
Range s_host[kMaxHost];
volatile int s_nhost;

void addHost(uintptr_t lo, size_t len, const char *what)
{
    if (!len)
        return;
    const uintptr_t hi = lo + len;
    for (int i = 0; i < s_nhost; i++)
        if (s_host[i].lo == lo) {          /* rescan: grow in place */
            if (hi > s_host[i].hi) s_host[i].hi = hi;
            return;
        }
    if (s_nhost >= kMaxHost) {
        sysLogPrintf(2, "e7mem: host map full, %08lx..%08lx %s dropped",
                     (unsigned long)lo, (unsigned long)hi, what);
        return;
    }
    s_host[s_nhost].lo = lo;
    s_host[s_nhost].hi = hi;
    s_nhost++;
    sysLogPrintf(3, "e7mem: host %08x..%08x %s", (unsigned)lo, (unsigned)hi, what);
}
}

extern "C" void e7MemScanHost(void)
{
    openWindow();
    TModuleMemoryInfo mi;
    if (RProcess().GetMemoryInfo(mi) == KErrNone) {
        addHost(mi.iCodeBase, mi.iCodeSize, "code");
        addHost(mi.iConstDataBase, mi.iConstDataSize, "rodata");
        addHost(mi.iInitialisedDataBase, mi.iInitialisedDataSize, "data");
        addHost(mi.iUninitialisedDataBase, mi.iUninitialisedDataSize, "bss");
    }
    /* every chunk of this process: $DAT, heaps (Qt's and Open C's), stacks */
    TFullName pattern = RProcess().FullName();
    pattern.Append(_L("::*"));
    TFindChunk find(pattern);
    TFullName name;
    while (find.Next(name) == KErrNone) {
        RChunk c;
        if (c.Open(find) != KErrNone)
            continue;
        const uintptr_t b = (uintptr_t)c.Base();
        if (b != s_base) {
            TBuf8<64> n8;
            n8.Copy(name.Right(name.Length() < 63 ? name.Length() : 63));
            addHost(b, (size_t)c.MaxSize(), (const char *)n8.PtrZ());
        }
        /* never Close(): EKA2L1 unmaps a chunk (our own code chunk among
         * them) when an extra handle to it closes. A few handles held for
         * the process's life, two scans per run. */
    }
    /* the process heap's whole reservation (EPOCHEAPSIZE max): it grows
     * after the scan, and EKA2L1 does not list it as a named chunk */
    {
        RHeap &h = User::Heap();
        addHost((uintptr_t)h.Base(), (size_t)h.MaxLength(), "heap");
        TThreadStackInfo si;
        if (RThread().StackInfo(si) == KErrNone)
            addHost((uintptr_t)si.iLimit, (size_t)(si.iBase - si.iLimit), "stack");
    }
    /* whatever the scan missed (an emulator without chunk enumeration): the
     * C heap and this thread's stack */
    void *probe = malloc(16);
    int onStack;
    if (!e7MemIsHost((uintptr_t)probe))
        addHost((uintptr_t)probe & ~(uintptr_t)0xfffff, 0x100000, "malloc (probe)");
    if (!e7MemIsHost((uintptr_t)&onStack))
        addHost((uintptr_t)&onStack & ~(uintptr_t)0xfffff, 0x100000, "stack (probe)");
    free(probe);
}

extern "C" int e7MemIsHost(uintptr_t a)
{
    const int n = s_nhost;
    for (int i = 0; i < n; i++)
        if (a >= s_host[i].lo && a < s_host[i].hi)
            return 1;
    return 0;
}

/* Before Qt and the GL widget map anything (main): the phone's GL mappings
 * take low address space, and a window reserved after them can start above
 * the DRAM arena. Not logged here: the log opens in the working directory,
 * which main sets later; e7MemWindow() logs the window. */
extern "C" void e7MemReserve(void)
{
    openWindow();
}

extern "C" void e7MemWindow(uintptr_t *base, size_t *size)
{
    static bool logged;
    if (openWindow() && !logged) {
        logged = true;
        sysLogPrintf(3, "e7mem: reserved %08x..%08x", (unsigned)s_base, (unsigned)(s_base + s_size));
    }
    *base = s_base;
    *size = s_size;
}
