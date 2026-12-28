/* Runtime macros for the split recompiled game code (e7/tools/zzsplit.py).
   Same meaning as the ones in src/zz.c, but every srczz file is its own C
   function: a cross-file goto is a tail call, and a jump-register return
   either stays local (goto) or hands the address back to the dispatcher. */
#ifndef C2C_ZZRT_H
#define C2C_ZZRT_H

#include "common.h"
#include "emu.h"
#include "cop0.h"
#include "gte.h"

#define ZZ_JUMPREGISTER_BEGIN(reg) do { jr_dest = (reg); } while (0)
#define ZZ_JUMPREGISTER(addr,label) do { if (jr_dest == (addr)) goto label; } while (0)
#define ZZ_JUMPREGISTER_END() do { return jr_dest; } while (0)

#define ZZ_CLOCKCYCLES(clocks,address) do { EMU_Cycle(clocks); EMU_RunInterrupts(); } while (0)
#define ZZ_CLOCKCYCLES_JR(clocks) do { EMU_Cycle(clocks); EMU_RunInterrupts(); } while (0)

/* GCC turns this into a branch (sibling call) at -O1 and above */
#define ZZ_GOTO_EXT(fn,addr) return fn(addr)

#define ZZ_BadEntry(address) EMU_ExecuteBadEntryPointCode(address)

#endif
