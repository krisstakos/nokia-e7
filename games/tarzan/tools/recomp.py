#!/usr/bin/env python3
"""Static recompiler: Disney's Tarzan (N64, USA 1.0) -> C, tuned for 32-bit ARM.

    recomp.py ROM BUILD_JSON OUTDIR

ROM is your own copy; BUILD_JSON is build.json of RetroReversing/tarzan-n64-decomp (names and
addresses of the functions). The output holds code made from the ROM: never commit it.

How MIPS maps to C (see rt/recomp.h for the macros):
  * a0-a3 are C arguments, v0/v1 the return value, sp is the global tz_sp. s0-s7 are only ever
    saved and restored by compiled code, so they, like everything else, are plain locals.
  * Which arguments and results are really used comes from a liveness pass over the whole program.
  * RAM is an array of native words: 32-bit accesses are direct, bytes are at addr^3, halves at addr^2.
  * Each even FP register is two locals, fN (single) and dN (double); a forward pass finds which one
    an mfc1/swc1 means.
  * Overlays share addresses. Calls inside a section are direct C calls, calls into another
    overlay go through the table that the loader (rt/os.c) fills.
"""
import json, struct, sys, os, collections, hashlib

SHA1 = '44c63a89e1e8f9eeee0aa4b45442822feb3cc579'

# replaced by rt/ (n = number of int arguments in registers)
HLE = {}
def hle(names, n=4):
    for x in names.split(): HLE[x] = n
hle('osInitialize osWritebackDCacheAll noopPostOsInitHook osYieldThread osGetTime osGetCount __osDisableInt '
    'osViSwapContext corrupted_init saveCartBusTiming getRspStatus __osSpGetStatus isAiFifoFull '
    'viGetCurrentContext osPiGetCmdQueue osContStartQuery0', 0)
hle('osGetThreadPri osStartThread osDestroyThread osCreateViManager osVirtualToPhysical osContGetReadData '
    'osContStartReadData osContStartQuery osContGetQuery osViBlack osViSetMode osViSwapBuffer osSpTaskLoad '
    'osSpTaskStartGo osSpTaskYielded setRspSignal0 osAiSetFrequency osViSetSpecialFeatures __osRestoreInt '
    '__osSpSetStatus osEepromProbe setFpuControlStatus', 1)
hle('osInvalDCache osInvalICache osWritebackDCache osSetThreadPri osAiSetNextBuffer bzero osContGetInitData '
    'osPfsIsPlug', 2)
hle('osCreateMesgQueue osSendMesg osJamMesg osRecvMesg osSetEventMesg osViSetEvent memcpy bcopy osContInit '
    'osPfsInitPak memmove memsetBytes osMotorInit __osMotorAccess osPfsNumFiles osPfsFreeBlocks', 3)
hle('osCreateThread osCreatePiManager osPiStartDma osSetTimer osEepromLongRead osEepromLongWrite '
    'osPfsAllocateFile osPfsDeleteFile osPfsReadWriteFile osPfsFileState osPfsFindFile osPfsRepairId osPfsChecker '
    'osEepromRead osEepromWrite', 4)

# bottom layer of libultra (exceptions, TLB, hardware registers): nothing reaches it once the above is replaced.
# A generated stub reports it if something does.
# 80060F10 is code in the data section: it makes a range of cache lines dirty and returns its end
LEVEL_DONE = 'recordProbeBonus'      # books a finished level: rt/pad.c saves it afterwards
TEXT = {'drawTextString': 'a2', 'drawText': 'a0', 'measureTextWidth': 'a0'}     # strings on their way to the screen: rt/view.c puts in the real key names
EXTRA_MAIN = {0x80060F10: 'cacheMakeDirty'}
hle('cacheMakeDirty', 2)
hle('isBoundingBoxVisible', 1)        # rt/view.c: wider view for 16:9

LOW = set('''__osProbeTLB func_800430A0 func_8004362C __osEnqueueAndYield __osEnqueueThread __osPopThread func_80043884
 __osSetCompare func_80044F00 func_80044F20 func_80044F50 func_80044F60 func_800452E0 func_80045340 __osDequeueThread
 __osSetGlobalIntMask __osResetGlobalIntMask osPiRawStartDma __osEPiRawStartDma __osEPiRawReadIo __osEPiRawWriteIo
 __osSpSetPc __osSpRawStartDma siRawReadIo siWriteWord __osSiRawStartDma siIsBusy __osDevMgrMain viMgrMain __osViInit
 __osTimerServicesInit __osTimerInterrupt __osSetTimerIntr __osInsertTimer initPiAccessQueue piAccessWait piAccessRelease
 __osPackReadData __osPackRequestData __osContGetInitData __osPackEepReadData __osPackEepWriteData __osEepStatus
 __osContRamRead __osContRamWrite __osPfsRequestData __osPfsRequestOneChannel __osPfsGetOneChannelData __osPfsGetStatus
 __osPfsDeclearPage __osPfsReleasePages __osPfsSelectBank __osPfsRWInode __osPfsCheckRamArea __osRepairPackId
 __osCheckPackId __osGetId __osCheckId __osIdCheckSum __osSumcalc __osContAddressCrc __osContDataCrc
 pfsCountInodePageCopies enablePiAccessQueue waitForPiAccess releasePiAccess'''.split())
for x in LOW: HLE[x] = 0

R = ('zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra').split()
FC = ['f', 'un', 'eq', 'ueq', 'olt', 'ult', 'ole', 'ule', 'sf', 'ngle', 'seq', 'ngl', 'lt', 'nge', 'le', 'ngt']

def s16(x): return x - 0x10000 if x & 0x8000 else x


class Ins:
    __slots__ = ('pc', 'w', 'op', 'rs', 'rt', 'rd', 'sa', 'fn', 'imm', 'kind', 'target', 'uses', 'defs', 'aux', 'fk')

    def __init__(s, pc, w):
        s.pc, s.w = pc, w
        s.op, s.rs, s.rt, s.rd, s.sa, s.fn = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
        s.imm = s16(w & 0xffff)
        s.kind, s.target, s.aux, s.fk = None, None, None, 'S'
        o = s.op
        if o == 0:
            if s.fn == 8: s.kind = 'jr'
            elif s.fn == 9: s.kind = 'jalr'
        elif o == 1:
            if s.rt in (0, 1, 2, 3): s.kind = 'bl' if s.rt & 2 else 'b'
            elif s.rt in (16, 17): s.kind = 'bal'
        elif o == 2: s.kind = 'j'
        elif o == 3: s.kind = 'jal'
        elif o in (4, 5, 6, 7): s.kind = 'b'
        elif o in (20, 21, 22, 23): s.kind = 'bl'
        elif o == 17 and s.rs == 8: s.kind = 'bl' if s.rt & 2 else 'b'
        if s.kind in ('b', 'bl', 'bal'): s.target = (pc + 4 + s.imm * 4) & 0xffffffff
        elif s.kind in ('j', 'jal'): s.target = (pc & 0xf0000000) | ((w & 0x3ffffff) << 2)

    def aux2(s, n): return s.fk

    # a branch that is always taken (beq zero,zero / b)
    def always(s): return s.op in (4, 20) and s.rs == s.rt or s.op == 1 and s.rt == 1 and s.rs == 0


class Section:
    def __init__(s, name, rom, vram, size): s.name, s.rom, s.vram, s.size, s.funcs = name, rom, vram, size, {}


class Func:
    def __init__(s, name, pc, end, sec):
        s.name, s.pc, s.end, s.sec = name, pc, end, sec
        s.args, s.fargs = 0, set()       # a0..a(args-1); 'f12' 'd12' 'f14' 'd14'
        s.ret = set()                    # subset of v0 v1 f0 d0 someone reads
        s.ins, s.labels, s.tables, s.blocks = {}, set(), {}, None


class Program:
    def __init__(p, rom, meta):
        p.rom = rom
        p.secs = []
        p.make_sections(meta)
        p.warn = collections.Counter()

    def word(p, sec, a): return struct.unpack_from('>I', p.rom, a - sec.vram + sec.rom)[0]

    def make_sections(p, meta):
        groups = collections.defaultdict(list)
        for f in meta['functions']: groups[f['vram'] - f['rom']].append(f)
        gl = sorted(groups.values(), key=lambda l: min(f['rom'] for f in l))
        starts = []
        for l in gl:
            d = l[0]['vram'] - l[0]['rom']
            v0 = min(f['vram'] for f in l)
            base = 0x80000400 if v0 < 0x80100000 else 0x8015C000 if v0 < 0x80200000 else 0x80232000 if v0 < 0x80240000 else 0x80240000
            starts.append((base - d, base, l))
        names = collections.Counter(f['name'] for f in meta['functions'])
        for i, (rom0, base, l) in enumerate(starts):
            end = starts[i + 1][0] if i + 1 < len(starts) else 0x14AF48 + 0x1000
            s = Section('main' if i == 0 else 'ov_%06X' % rom0, rom0, base, end - rom0)
            s.index = i
            l = sorted(l, key=lambda f: f['vram'])
            for j, f in enumerate(l):
                n = f['name'] if names[f['name']] == 1 else '%s_%06X' % (f['name'], f['rom'])
                e = l[j + 1]['vram'] if j + 1 < len(l) else base + s.size
                if f['name'] == 'func_80247C7C_code_80240000_112060': continue    # data
                s.funcs[f['vram']] = Func(n, f['vram'], e, s)
                if f['name'] in HLE: s.funcs[f['vram']].hle = f['name']
            p.secs.append(s)
        p.main = p.secs[0]
        for a, n in EXTRA_MAIN.items():
            g = p.main.funcs[a] = Func(n, a, a + 4, p.main); g.hle = n
        # functions that are only reached through pointers in data, or that the list lacks
        extra = meta.get('extra', {})
        for s in p.secs:
            for a in extra.get(s.name, []): p.split(s, int(a, 16))

    def split(p, s, a):
        if a in s.funcs: return
        prev = max([x for x in s.funcs if x < a], default=None)
        f = Func('sub_%s_%08X' % (s.name, a), a, s.funcs[prev].end if prev else s.vram + s.size, s)
        if prev: s.funcs[prev].end = a
        s.funcs[a] = f

    def fill_gaps(p):
        """functions that the decompilation's list lacks: code between the known ones"""
        n = 0
        for s in p.secs:
            known = sorted(s.funcs)
            code_end = max(x for x in known if not (s is p.main and x in EXTRA_MAIN))
            lo = min(known) if s is p.main else s.vram
            done = set()
            for a in known:
                f = s.funcs[a]
                if hasattr(f, 'hle'): done.update(range(a, f.end, 4))
                else: p.scan(f); done.update(f.ins)
            a = lo
            while a < code_end:
                if a in done or p.word(s, a) == 0: a += 4; continue
                # plausible code: reaches jr ra, or falls into the next function, without an unknown opcode
                e, ok = a, False
                while e < code_end and e not in done:
                    w = p.word(s, e)
                    if w == 0x03e00008: ok = True; break
                    if w >> 26 in (16, 18, 19, 28, 29, 30, 31, 50, 51, 52, 54, 58, 59, 60, 62): break
                    e += 4
                if e in s.funcs and e - a >= 8: ok = True
                if not ok: a = e + 4; continue
                p.split(s, a); n += 1
                f = s.funcs[a]
                try: p.scan(f)
                except Exception: pass
                done.update(f.ins); a += 4
        return n

    def find(p, sec, a):
        """C function for a call from sec to address a; None = decided at run time"""
        if a in sec.funcs: return sec.funcs[a]
        if a in p.main.funcs: return p.main.funcs[a]
        return None

    # ---- control flow -------------------------------------------------------------------------
    def scan(p, f):
        todo, ins = [f.pc], {}
        f.labels, f.tables, f.ins = set(), {}, ins
        get = lambda a: Ins(a, p.word(f.sec, a))
        while todo:
            a = todo.pop()
            while True:
                if a in ins and ins[a].aux != 'ds': break
                if not (f.pc <= a < f.end): break     # falls into the next function: emitted as a tail call
                i = ins[a] = get(a)
                if i.kind is None:
                    a += 4; continue
                if a + 4 not in ins: ins[a + 4] = get(a + 4); ins[a + 4].aux = 'ds'
                k = i.kind
                if k in ('b', 'bl', 'bal'):
                    if k == 'bal': raise Exception('bal at %x' % a)
                    if f.pc <= i.target < f.end: f.labels.add(i.target); todo.append(i.target)
                    if i.always(): break
                    a += 8; continue
                if k == 'j':
                    if f.pc <= i.target < f.end: f.labels.add(i.target); todo.append(i.target)
                    break
                if k == 'jr':
                    if i.rs == 31: break
                    t = p.jump_table(f, i)
                    if t:
                        f.tables[a] = t
                        for x in t[2]: f.labels.add(x); todo.append(x)
                    else: p.warn['jr without table in ' + f.name] += 1
                    break
                a += 8
        # labels at fallthrough points after gaps are not needed: code is emitted in address order

    def jump_table(p, f, jr):
        reg, a, lw = jr.rs, jr.pc, None
        ga = lambda a: Ins(a, p.word(f.sec, a))
        for b in range(a - 4, max(f.pc, a - 40) - 4, -4):
            i = ga(b)
            if i.op == 35 and i.rt == reg: lw = i; break
        if not lw: return None
        hi, lo, bound = None, lw.imm, None
        want = {lw.rs}
        for b in range(lw.pc - 4, max(f.pc, lw.pc - 120) - 4, -4):
            i = ga(b)
            if hi is None:
                if i.op == 0 and i.fn == 33 and i.rd in want: want |= {i.rs, i.rt}
                elif i.op == 9 and i.rt in want and i.rs in want | {i.rt} and i.rs != 29: lo += i.imm; want.add(i.rs)
                elif i.op == 15 and i.rt in want: hi = (i.w & 0xffff) << 16
            if i.op == 11 and bound is None: bound = i.imm
            if hi is not None and bound is not None: break
        if hi is None: return None
        t = (hi + lo) & 0xffffffff
        sec = f.sec
        out = []
        while len(out) < (bound or 512) and sec.vram <= t + 4 * len(out) < sec.vram + sec.size:
            x = p.word(sec, t + 4 * len(out))
            if not (f.pc <= x < f.end and x & 3 == 0): break
            out.append(x)
        if bound and len(out) != bound: p.warn['short table in %s: %d of %d' % (f.name, len(out), bound)] += 1
        return (lw.pc, t, out) if out else None

    # ---- what an instruction reads and writes -------------------------------------------------
    def effects(p, f, i):
        """(uses, defs) as sets of variable names; FP kinds must be known (i.aux for moves)"""
        o, fn = i.op, i.fn
        rs, rt, rd = R[i.rs], R[i.rt], R[i.rd]
        if i.w == 0: return (), ()
        if o == 0:
            if fn in (0, 2, 3): return (rt,), (rd,)
            if fn in (4, 6, 7): return (rt, rs), (rd,)
            if fn == 9: return (rs,), ()
            if fn == 8: return (() if i.rs == 31 else (rs,)), ()
            if fn in (16, 18): return ({16: 'hi', 18: 'lo'}[fn],), (rd,)
            if fn in (17, 19): return (rs,), ({17: 'hi', 19: 'lo'}[fn],)
            if 24 <= fn <= 31: return (rs, rt), ('hi', 'lo')
            if 32 <= fn <= 47: return (rs, rt), (rd,)
            if fn in (13, 12, 15) or fn >= 48: return (), ()
            if fn in (56, 58, 59, 60, 62, 63): return (rt,), (rd,)
            raise Exception('special %d at %x in %s' % (fn, i.pc, f.name))
        if o in (2, 3): return (), ()
        if o == 1: return (rs,), ()
        if o in (4, 5, 20, 21): return (rs, rt), ()
        if o in (6, 7, 22, 23): return (rs,), ()
        if 8 <= o <= 14: return (rs,), (rt,)
        if o == 15: return (), (rt,)
        if o in (34, 38): return (rs, rt), (rt,)
        if 32 <= o <= 39: return (rs,), (rt,)
        if o in (40, 41, 42, 43, 46): return (rs, rt), ()
        if o == 47: return (), ()
        if o == 49: return (rs,), p.fdef_word(i, i.rt)
        if o == 53: return (rs,), ('d%d' % i.rt,)
        if o == 57: return (rs,) + p.fuse_word(i, i.rt), ()
        if o == 61: return (rs, 'd%d' % i.rt), ()
        if o == 17:
            r = i.rs
            ft, fs, fd = i.rt, i.rd, i.sa
            if r == 4: return (rt,), p.fdef_word(i, fs)
            if r == 0: return p.fuse_word(i, fs), (rt,)
            if r == 2: return (), (rt,)
            if r == 6: return (rt,), ()
            if r == 8: return ('cc',), ()
            k = {16: 'f', 17: 'd', 20: 'f', 21: 'd'}[r]
            if fn >= 48: return (k + str(fs), k + str(ft)), ('cc',)
            if fn in (0, 1, 2, 3): return (k + str(fs), k + str(ft)), (k + str(fd),)
            if fn in (4, 5, 6, 7): return (k + str(fs),), (k + str(fd),)
            if fn in (12, 13, 14, 15, 32, 36): return (k + str(fs),), ('f%d' % fd,)
            if fn in (33, 37, 8, 9, 10, 11): return (k + str(fs),), ('d%d' % fd,)
        raise Exception('op %d at %x in %s (%08x)' % (o, i.pc, f.name, i.w))

    def fdef_word(p, i, n):
        if n & 1: return ('d%d' % (n - 1),)
        return ('f%d' % n, 'd%d' % n)

    def fuse_word(p, i, n):
        if n & 1: return ('d%d' % (n - 1),)
        return ('d%d' % n,) if i.aux2(n) == 'D' else ('f%d' % n,)

    # ---- FP register kinds (single / double) at mfc1 and swc1 ----------------------------------
    def fp_kinds(p, f):
        f.kind = {}
        if not any(i.op in (17, 49, 53, 57, 61) for i in f.ins.values()): f.hasfp = False; return
        f.hasfp = True
        state = {f.pc: {}}
        todo = [f.pc]
        def step(i, st):
            o = i.op
            if o == 57 or (o == 17 and i.rs == 0):
                n = i.rt if o == 57 else i.rd
                if not n & 1: f.kind[i.pc] = st.get(n, 'S')
            if o == 49 or (o == 17 and i.rs == 4):
                n = i.rt if o == 49 else i.rd
                if n & 1: st[n - 1] = 'D'
                else: st[n] = 'S'
            elif o == 53: st[i.rt] = 'D'
            elif o == 17 and i.rs in (16, 17, 20, 21) and i.fn < 48:
                st[i.sa] = 'S' if (i.fn in (12, 13, 14, 15, 32, 36) or (i.rs == 16 and i.fn < 8)) else 'D'
        f.state_at_call = {}
        n = 0
        while todo:
            a = todo.pop(); st = dict(state[a])
            n += 1
            if n > 20000: raise Exception('fp loop ' + f.name)
            def go(t, st):
                if not (t in f.ins): return
                old = state.get(t)
                if old is None: state[t] = dict(st); todo.append(t)
                else:
                    new = dict(old); ch = False
                    for k, v in st.items():
                        if k not in new: new[k] = v; ch = True
                    if ch: state[t] = new; todo.append(t)
            i = f.ins[a]
            if i.kind is None: step(i, st); go(a + 4, st); continue
            step(f.ins[a + 4], st)
            if i.kind in ('b', 'bl', 'j'):
                go(i.target, st)
                if i.kind != 'j' and not i.always(): go(a + 8, st)
            elif i.kind in ('jal', 'jalr'):
                f.state_at_call[a] = dict(st)
                for k in list(st):
                    if k < 20: del st[k]
                go(a + 8, st)
            elif i.kind == 'jr':
                f.state_at_call[a] = dict(st)
                if a in f.tables:
                    for t in f.tables[a][2]: go(t, st)

    # ---- whole-program liveness ----------------------------------------------------------------
    CALLDEF = frozenset('v0 v1 at a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 t8 t9 hi lo cc ra '
                        'f0 d0 f2 d2 f4 d4 f6 d6 f8 d8 f10 d10 f12 d12 f14 d14 f16 d16 f18 d18'.split())

    def build_blocks(p, f):
        """list of nodes in address order: each is (pc, [effects...], call, succs)"""
        nodes = {}
        for a, i in f.ins.items():
            i.fk = f.kind.get(a, 'S')
            i.uses, i.defs = p.effects(f, i)
            i.uses = tuple(x for x in i.uses if x != 'zero'); i.defs = tuple(x for x in i.defs if x != 'zero')
        skip = set()
        for a in sorted(f.ins):
            i = f.ins[a]
            if i.aux == 'ds' and a not in f.labels: continue
            if i.kind is None:
                nodes[a] = ((i,), None, [a + 4])
            else:
                d = f.ins[a + 4]
                if i.kind == 'b': nodes[a] = ((i, d), None, [i.target] + ([] if i.always() else [a + 8]))
                elif i.kind == 'bl': nodes[a] = ((i, d), None, [i.target] + ([] if i.always() else [a + 8]))
                elif i.kind == 'j': nodes[a] = ((i, d), None, [i.target])
                elif i.kind == 'jal': nodes[a] = ((d,), ('d', p.find(f.sec, i.target)), [a + 8])
                elif i.kind == 'jalr': nodes[a] = ((i, d) if False else (d,), ('p', i), [a + 8])
                elif i.kind == 'jr':
                    if i.rs == 31: nodes[a] = ((d,), 'ret', [])
                    else: nodes[a] = ((i, d), None, list(f.tables[a][2]) if a in f.tables else [])
        f.nodes = nodes

    def call_uses(p, c, f, a):
        if c[0] == 'd' and c[1] is not None:
            g = c[1]
            return set(R[4:4 + g.args]) | g.fargs
        u = {'a0', 'a1', 'a2', 'a3'}
        st = getattr(f, 'state_at_call', {}).get(a, {}) if f.hasfp else {}
        for n in (12, 14):
            if n in st: u.add(('f' if st[n] == 'S' else 'd') + str(n))
        return u

    def live(p, f):
        """one backward pass to a fixed point; returns live-in at entry"""
        n = f.nodes
        order = sorted(n, reverse=True)
        L = f.L = getattr(f, 'L', None) or {a: frozenset() for a in n}
        ch = True
        while ch:
            ch = False
            for a in order:
                ins, call, succ = n[a]
                out = set()
                for s in succ:
                    if s in L: out |= L[s]
                    elif not (f.pc <= s < f.end) or s not in n:     # tail call
                        g = p.find(f.sec, s)
                        if g: out |= set(R[4:4 + g.args]) | g.fargs
                if call == 'ret': out |= f.ret
                elif call:
                    after = frozenset(out); f.after[a] = after
                    out -= p.CALLDEF
                    out |= p.call_uses(call, f, a)
                for i in reversed(ins):
                    if i.kind == 'bl': pass
                    d = i.defs
                    if i.op == 17 and i.rs == 4 and i.rd & 1 or i.op == 49 and i.rt & 1: d = ()   # half of a double
                    if len(ins) == 2 and ins[0].kind == 'bl' and i is ins[1]: d = ()
                    out.difference_update(d); out.update(i.uses)
                if call and call != 'ret' and call[0] == 'p': out.add(R[call[1].rs])
                if out != L[a]: L[a] = frozenset(out); ch = True
        return L.get(f.pc, frozenset())

    def analyse(p):
        fs = [f for s in p.secs for f in s.funcs.values()]
        for f in fs:
            if hasattr(f, 'hle'):
                f.args = HLE[f.hle]; f.ret = {'v0', 'v1'} if f.hle == 'osGetTime' else {'v0'}; continue
            p.scan(f); p.fp_kinds(f); p.build_blocks(f); f.after = {}
        fs = [f for f in fs if not hasattr(f, 'hle')]
        dyn = set()
        rnd = 0
        while True:
            rnd += 1; ch = False
            for f in fs:
                li = p.live(f)
                na = max([0] + [k + 1 for k in range(4) if R[4 + k] in li])
                fa = {x for x in ('f12', 'd12', 'f14', 'd14') if x in li}
                if na > f.args or not fa <= f.fargs:
                    f.args = max(na, f.args); f.fargs |= fa; ch = True
                for a, aft in f.after.items():
                    want = {x for x in ('v0', 'v1', 'f0', 'd0') if x in aft}
                    c = f.nodes[a][1]
                    if c[0] == 'd' and c[1] is not None:
                        if not want <= c[1].ret: c[1].ret |= want; ch = True
                    elif not want <= dyn: dyn |= want; ch = True
                for a, (ins, call, succ) in f.nodes.items():       # tail calls hand their result on
                    for s in succ:
                        if s not in f.nodes:
                            g = p.find(f.sec, s)
                            if g and not f.ret <= g.ret: g.ret |= f.ret; ch = True
            for f in fs:
                if not dyn <= f.ret: f.ret |= dyn; ch = True
            print('  round %d, results read through pointers: %s' % (rnd, sorted(dyn)), file=sys.stderr)
            if not ch: break
        p.fs = fs

    # ---- C output ------------------------------------------------------------------------------
    def check_calls(p):
        for f in p.fs:
            for a, i in f.ins.items():
                if i.kind == 'jal' and p.find(f.sec, i.target) is None and not any(i.target in s.funcs for s in p.secs):
                    p.warn['%s calls %08x, which is no known function' % (f.name, i.target)] += 1

    def cname(p, f): return ('hle_' + f.hle) if hasattr(f, 'hle') else 'z_' + f.name

    def rtype(p, f): return 'u64' if 'v1' in f.ret else 'u32' if 'v0' in f.ret else 'void'

    def proto(p, f): return '%s %s(%s)' % (p.rtype(f), p.cname(f), ', '.join('u32 ' + r for r in R[4:4 + f.args]) or 'void')

    def expr(p, f, i):
        """C statement for a plain instruction"""
        o, fn = i.op, i.fn
        r = lambda n: '0' if n == 0 else R[n]
        rs, rt, rd = r(i.rs), r(i.rt), R[i.rd]
        if i.w == 0: return ''
        ea = '%s + %d' % (rs, i.imm) if i.imm else rs
        if i.rs == 0: ea = '0x%xu' % (i.imm & 0xffffffff)
        if o == 0:
            if fn in (12, 15) or fn >= 48 and fn < 56: return ''
            if fn == 13: return 'tz_break(0x%08xu);' % i.pc
            if fn == 17: return 'hi = %s;' % rs
            if fn == 19: return 'lo = %s;' % rs
            if fn == 24: return '{ s64 m = (s64)(s32)%s * (s32)%s; lo = (u32)m; hi = (u32)((u64)m >> 32); }' % (rs, rt)
            if fn == 25: return '{ u64 m = (u64)%s * %s; lo = (u32)m; hi = (u32)(m >> 32); }' % (rs, rt)
            if fn == 26: return 'DIV(%s, %s);' % (rs, rt)
            if fn == 27: return 'DIVU(%s, %s);' % (rs, rt)
            if i.rd == 0: return ''
            e = {0: '%s << %d' % (rt, i.sa), 2: '%s >> %d' % (rt, i.sa), 3: '(u32)((s32)%s >> %d)' % (rt, i.sa),
                 4: '%s << (%s & 31)' % (rt, rs), 6: '%s >> (%s & 31)' % (rt, rs), 7: '(u32)((s32)%s >> (%s & 31))' % (rt, rs),
                 16: 'hi', 18: 'lo',
                 32: '%s + %s' % (rs, rt), 33: '%s + %s' % (rs, rt), 34: '%s - %s' % (rs, rt), 35: '%s - %s' % (rs, rt),
                 36: '%s & %s' % (rs, rt), 37: '%s | %s' % (rs, rt), 38: '%s ^ %s' % (rs, rt), 39: '~(%s | %s)' % (rs, rt),
                 42: '(s32)%s < (s32)%s' % (rs, rt), 43: '(u32)%s < (u32)%s' % (rs, rt)}.get(fn)
            if e is None: raise Exception('no C for special %d at %x in %s' % (fn, i.pc, f.name))
            if fn in (33, 37) and i.rt == 0: e = rs
            if fn in (33, 37) and i.rs == 0: e = rt
            return '%s = %s;' % (rd, e)
        if 8 <= o <= 15:
            if i.rt == 0: return ''
            u = i.w & 0xffff
            e = {8: ea, 9: ea, 10: '(s32)%s < %d' % (rs, i.imm), 11: '%s < 0x%xu' % (rs, i.imm & 0xffffffff), 12: '%s & 0x%x' % (rs, u),
                 13: '%s | 0x%x' % (rs, u) if i.rs else '0x%xu' % u, 14: '%s ^ 0x%x' % (rs, u), 15: '0x%xu' % (u << 16)}[o]
            return '%s = %s;' % (r(i.rt), e)
        if o in (32, 33, 35, 36, 37):
            m = {32: 'LB', 33: 'LH', 35: 'LW', 36: 'LBU', 37: 'LHU'}[o]
            return ('%s = ' % rt if i.rt else '(void)') + '%s(%s);' % (m, ea)
        if o in (40, 41, 43): return '%s(%s, %s);' % ({40: 'SB', 41: 'SH', 43: 'SW'}[o], ea, rt)
        if o == 34: return '%s = LWL(%s, %s);' % (rt, rt, ea)
        if o == 38: return '%s = LWR(%s, %s);' % (rt, rt, ea)
        if o == 42: return 'SWL(%s, %s);' % (ea, rt)
        if o == 46: return 'SWR(%s, %s);' % (ea, rt)
        if o == 47: return ''
        D = lambda n: 'd%d' % n
        F = lambda n: 'f%d' % n
        def defword(n, v):
            if n & 1: return 'd%d = SETHI(d%d, %s);' % (n - 1, n - 1, v)
            s = 'f%d = I2F(%s);' % (n, v)
            if 'hi%d' % n in f.fset: s += ' d%d = SETLO(d%d, %s);' % (n, n, v)
            return s
        def useword(n):
            if n & 1: return 'HI(d%d)' % (n - 1)
            return 'LO(d%d)' % n if f.kind.get(i.pc) == 'D' else 'F2I(f%d)' % n
        if o == 49:
            if not i.rt & 1 and 'hi%d' % i.rt not in f.fset: return 'f%d = LF(%s);' % (i.rt, ea)
            return defword(i.rt, 'LW(%s)' % ea)
        if o == 57:
            if not i.rt & 1 and f.kind.get(i.pc) != 'D': return 'SF(%s, f%d);' % (ea, i.rt)
            return 'SW(%s, %s);' % (ea, useword(i.rt))
        if o == 53: return 'd%d = LD(%s);' % (i.rt, ea)
        if o == 61: return 'SD(%s, d%d);' % (ea, i.rt)
        if o == 17:
            x = i.rs
            if x == 4: return defword(i.rd, rt)
            if x == 0: return '%s = %s;' % (rt, useword(i.rd)) if i.rt else ''
            if x == 2: return '%s = 0;' % rt
            if x == 6: return ''
            ft, fs, fd = i.rt, i.rd, i.sa
            S = x in (16, 20)
            V = F if S else D
            if fn >= 48:
                a, b = V(fs), V(ft)
                c = {1: 'UNORD(%s, %s)', 2: '%s == %s', 3: '!(%s != %s && !UNORD(%s, %s))', 4: '%s < %s', 5: '!(%s >= %s)', 6: '%s <= %s', 7: '!(%s > %s)'}.get(fn & 7, '0 && %s == %s')
                return 'cc = %s;' % (c % ((a, b, a, b) if c.count('%s') == 4 else (a, b)))
            if x in (16, 17):
                a, b = V(fs), V(ft)
                sfx = 'f' if S else ''
                e = {0: '%s + %s' % (a, b), 1: '%s - %s' % (a, b), 2: '%s * %s' % (a, b), 3: '%s / %s' % (a, b),
                     4: 'SQRT%s(%s)' % ('F' if S else '', a), 5: 'FABS%s(%s)' % ('F' if S else '', a), 6: a, 7: '-' + a}.get(fn)
                if e: return '%s = %s;' % (V(fd), e)
                if fn == 13: return 'f%d = I2F(TRUNCW(%s));' % (fd, a)
                if fn in (12, 36): return 'f%d = I2F(ROUNDW(%s));' % (fd, a)
                if fn == 14: return 'f%d = I2F(CEILW(%s));' % (fd, a)
                if fn == 15: return 'f%d = I2F(FLOORW(%s));' % (fd, a)
                if fn == 32: return 'f%d = (float)%s;' % (fd, a)
                if fn == 33: return 'd%d = (double)%s;' % (fd, a)
            if x == 20 and fn == 32: return 'f%d = (float)(s32)F2I(f%d);' % (fd, fs)
            if x == 20 and fn == 33: return 'd%d = (double)(s32)F2I(f%d);' % (fd, fs)
            if x == 21 and fn == 32: return 'f%d = (float)D2L(d%d);' % (fd, fs)
            if x == 21 and fn == 33: return 'd%d = (double)D2L(d%d);' % (fd, fs)
        raise Exception('no C for %08x at %x in %s' % (i.w, i.pc, f.name))

    def cond(p, i):
        r = lambda n: '0' if n == 0 else R[n]
        rs, rt, o = r(i.rs), r(i.rt), i.op
        if i.always(): return '1'
        if o in (4, 20): return '%s == %s' % (rs, rt)
        if o in (5, 21): return '%s != %s' % (rs, rt)
        if o in (6, 22): return '(s32)%s <= 0' % rs
        if o in (7, 23): return '(s32)%s > 0' % rs
        if o == 1: return '(s32)%s %s 0' % (rs, '>=' if i.rt & 1 else '<')
        if o == 17: return 'cc' if i.rt & 1 else '!cc'

    def call(p, f, a, c, i):
        """C text for a call; c is a node's call record"""
        aft = f.after.get(a, frozenset())
        pre, post = '', ''
        if c[0] == 'd' and c[1] is not None:
            g = c[1]
            fn, args, rt = p.cname(g), R[4:4 + g.args], p.rtype(g)
            for x in sorted(g.fargs): pre += 'tz_%s.%s = %s; ' % ('f' + x[1:], x[0], x)
            if hasattr(g, 'hle') and g.hle.startswith('os'): pre += 'TZ_SITE(0x%08xu); ' % a
        else:
            for x in sorted(p.call_uses(c, f, a)):
                if x[0] in 'fd': pre += 'tz_%s.%s = %s; ' % ('f' + x[1:], x[0], x)
            tgt = R[c[1].rs] if c[0] == 'p' else '0x%08xu' % i.target
            rt = 'u64' if 'v1' in aft else 'u32'
            fn, args = 'TZ_FN(%s, %s)' % (rt, tgt), R[4:8]
        e = '%s(%s)' % (fn, ', '.join(args))
        if 'v1' in aft and rt == 'u64': e = '{ u64 r = %s; v0 = (u32)r; v1 = (u32)(r >> 32); }' % e
        elif 'v0' in aft: e = 'v0 = (u32)%s;' % e
        else: e += ';'
        for x in ('f0', 'd0'):
            if x in aft: post += ' %s = tz_f0.%s;' % (x, x[0])
        return pre + e + post

    def ret(p, f, a):
        s = ''
        if f.hasfp:
            st = f.state_at_call.get(a, {})
            if 0 in st and f.ret & {'f0', 'd0'}:
                s = 'tz_f0.%s = %s0; ' % (('f', 'f') if st[0] == 'S' else ('d', 'd'))
        t = p.rtype(f)
        if f.frame: s += 'tz_sp = sp; '
        return s + {'void': 'return;', 'u32': 'return v0;', 'u64': 'return RET64(v0, v1);'}[t]

    def tail(p, f, target):
        g = p.find(f.sec, target)
        s = 'tz_sp = sp; ' if f.frame else ''
        if g is None:
            p.warn['tail call to unknown %08x in %s' % (target, f.name)] += 1
            return s + 'tz_bad_jump(0x%08xu); return%s;' % (target, '' if p.rtype(f) == 'void' else ' 0')
        for x in sorted(g.fargs): s += 'tz_%s.%s = %s; ' % ('f' + x[1:], x[0], x)
        e = '%s(%s)' % (p.cname(g), ', '.join(R[4:4 + g.args]))
        return s + (e + '; return;' if p.rtype(f) == 'void' else 'return %s;' % e)

    def is_poll(p, f, i):
        """a loop that only waits for memory to change (an interrupt, on the N64)"""
        rng = [f.ins.get(x) for x in range(i.target, i.pc + 8, 4)]
        if None in rng or len(rng) > 24: return False
        loads = False; defs = set(); consts = set()
        for x in rng:
            if x.kind in ('jal', 'jalr', 'jr') or x.op in (40, 41, 42, 43, 46, 57, 61): return False
            if x.op in (32, 33, 35, 36, 37): loads = True
            for d in x.defs:
                if x.op == 15 or x.op in (9, 13) and R[x.rs] in consts: consts.add(d)
                else: defs.add(d)
        if not loads: return False
        for x in rng:
            if x.op in (32, 33, 35, 36, 37) and R[x.rs] in defs: return False
            if x.op == 9 and x.rs == x.rt and R[x.rt] not in consts: return False
        return True

    def emit(p, f):
        out = []
        ins = f.ins
        f.fset = {'hi%d' % ((x.rd if x.op == 17 else x.rt) - 1) for x in ins.values()
                  if (x.op == 17 and x.rs == 4 and x.rd & 1) or (x.op == 49 and x.rt & 1)}
        names = set()
        for i in ins.values(): names.update(i.uses); names.update(i.defs)
        names -= set(R[4:4 + f.args]); names.discard('zero')
        f.frame = 'sp' in names
        for g in f.fargs: names.add(g)
        if 'v1' in f.ret: names |= {'v0', 'v1'}
        elif 'v0' in f.ret: names.add('v0')
        for a, (x, c, s) in f.nodes.items():
            if c and c != 'ret':
                names |= {u for u in p.call_uses(c, f, a) if u not in R[4:4 + f.args]}
                names |= {u for u in f.after.get(a, ()) if u in ('v0', 'v1', 'f0', 'd0')}
            for t in s:
                if t not in f.nodes:
                    g = p.find(f.sec, t)
                    if g: names |= set(R[4:4 + g.args]) - set(R[4:4 + f.args]) | g.fargs
        out.append('/* %08X %s */\n%s\n{' % (f.pc, f.sec.name, p.proto(f)))
        iv = sorted(n for n in names if n in R and n != 'sp' or n in ('hi', 'lo'))
        fv = sorted(n for n in names if n[0] == 'f' and n[1:].isdigit())
        dv = sorted(n for n in names if n[0] == 'd' and n[1:].isdigit())
        ini = lambda n: 'tz_f%s.%s' % (n[1:], n[0]) if n in f.fargs else '0'
        if iv: out.append('\tu32 ' + ', '.join(n + ' = 0' for n in iv) + ';')
        if fv: out.append('\tfloat ' + ', '.join('%s = %s' % (n, ini(n)) for n in fv) + ';')
        if dv: out.append('\tdouble ' + ', '.join('%s = %s' % (n, ini(n)) for n in dv) + ';')
        if 'cc' in names: out.append('\tint cc = 0;')
        if f.frame: out.append('\tu32 sp = tz_sp;')
        for a in f.tables: out.append('\tu32 jt_%X = 0;' % a)
        out.append('\tTZ_ENTER(0x%08xu);' % f.pc)
        if f.name == LEVEL_DONE: out.append('\ttz_level_done = 1;')
        if f.name in TEXT: out.append('\t%s = tz_text(%s);' % (TEXT[f.name], TEXT[f.name]))
        lwpc = {t[0]: (a, t[1]) for a, t in f.tables.items()}
        has_call = any(c and c != 'ret' for _, c, _ in f.nodes.values())
        def plain(i):
            s = ''
            if i.pc in lwpc:
                a, t = lwpc[i.pc]
                s = 'jt_%X = (%s + %d - 0x%08xu) >> 2; ' % (a, R[i.rs], i.imm, t)
            s += p.expr(f, i)
            # the prologue and epilogue are the only places that move sp
            if i.op in (8, 9) and i.rt == 29 and has_call: s += ' tz_sp = sp;'
            elif i.rt == 29 and i.op in (8, 9): pass
            return s
        def go(t):
            return 'goto L_%08X;' % t if t in ins and t in f.labels else '{ %s }' % p.tail(f, t)
        keys = sorted(f.nodes)
        for n, a in enumerate(keys):
            i = ins[a]; _, c, succ = f.nodes[a]
            if a in f.labels: out.append('L_%08X:;' % a)
            k = i.kind
            if k is None:
                s = plain(i)
                if s: out.append('\t' + s)
                nxt = a + 4
            else:
                d = ins[a + 4]; ds = plain(d); nxt = a + 8
                if k in ('b', 'bl'):
                    poll = 'TZ_POLL(); ' if i.target <= a and p.is_poll(f, i) else ''
                    if poll: p.polls.append(f.name)
                    cnd = p.cond(i)
                    if i.target == a and not poll and i.always(): out.append('\ttz_idle();')
                    if i.always(): out.append('\t%s %s%s' % (ds, poll, go(i.target))); nxt = None
                    elif k == 'bl': out.append('\tif (%s) { %s %s%s }' % (cnd, ds, poll, go(i.target)))
                    elif set(d.defs) & set(i.uses): out.append('\t{ int t = %s; %s if (t) { %s%s } }' % (cnd, ds, poll, go(i.target)))
                    else: out.append('\t%s if (%s) { %s%s }' % (ds, cnd, poll, go(i.target)))
                elif k == 'j':
                    idle = 'tz_idle(); ' if i.target == a else ''
                    poll = 'TZ_POLL(); ' if i.target <= a and not idle and p.is_poll(f, i) else ''
                    if poll: p.polls.append(f.name)
                    out.append('\t%s %s%s%s' % (ds, idle, poll, go(i.target))); nxt = None
                elif k in ('jal', 'jalr'):
                    t = p.call(f, a, c, i)
                    if k == 'jalr' and R[i.rs] in d.defs: out.append('\t{ u32 tt = %s; %s %s }' % (R[i.rs], ds, t.replace(', %s)' % R[i.rs], ', tt)', 1)))
                    else: out.append('\t%s %s' % (ds, t))
                elif k == 'jr':
                    nxt = None
                    if i.rs == 31: out.append('\t%s %s' % (ds, p.ret(f, a)))
                    elif a in f.tables:
                        t = f.tables[a]
                        out.append('\t%s switch (jt_%X) {' % (ds, a))
                        for m, x in enumerate(t[2][:-1]): out.append('\tcase %d: goto L_%08X;' % (m, x))
                        out.append('\tdefault: goto L_%08X;\n\t}' % t[2][-1])
                    else: out.append('\ttz_bad_jump(%s);' % R[i.rs])
            if nxt is not None and (n + 1 == len(keys) or keys[n + 1] != nxt):
                out.append('\t' + (go(nxt) if nxt in ins and nxt in f.nodes else p.tail(f, nxt)))
                if nxt in f.nodes: f.labels.add(nxt); p.relabel = True
        out.append('}\n')
        return '\n'.join(out)

    def write(p, outdir, per=48):
        os.makedirs(outdir, exist_ok=True)
        for x in os.listdir(outdir):
            if x.startswith('rc_'): os.remove(os.path.join(outdir, x))
        p.polls = []
        h = ['/* generated from the ROM by tools/recomp.py: do not commit */', '#include "recomp.h"']
        for s in p.secs:
            for f in s.funcs.values():
                if hasattr(f, 'hle'): h.append('extern %s;' % p.proto(f))
                else: h.append(p.proto(f) + ';')
        open(outdir + '/rc_funcs.h', 'w').write('\n'.join(dict.fromkeys(h)) + '\n')
        n = 0
        for s in p.secs:
            l = [f for a, f in sorted(s.funcs.items()) if not hasattr(f, 'hle')]
            for k in range(0, len(l), per):
                body = []
                for f in l[k:k + per]:
                    while True:
                        p.relabel = False; q = len(p.polls); t = p.emit(f)
                        if not p.relabel: break
                        del p.polls[q:]
                    body.append(t)
                open('%s/rc_%02d_%03d.c' % (outdir, s.index, k // per), 'w').write('#include "rc_funcs.h"\n\n' + '\n'.join(body))
                n += 1
        t = ['#include "rc_funcs.h"', '#include "sections.h"', '']
        for s in p.secs:
            t.append('static const tz_entry e_%s[] = {' % s.name)
            for a, f in sorted(s.funcs.items()): t.append('\t{ 0x%08x, (void *)%s, "%s" },' % (a, p.cname(f), f.name))
            t.append('};')
        for x in sorted(LOW): t.insert(3, 'u32 hle_%s(void) { tz_lowlevel("%s"); return 0; }' % (x, x))
        t.append('const tz_section tz_sections[] = {')
        for s in p.secs: t.append('\t{ 0x%06x, 0x%08x, 0x%x, e_%s, %d, "%s" },' % (s.rom, s.vram, s.size, s.name, len(s.funcs), s.name))
        t.append('};\nconst int tz_nsections = %d;' % len(p.secs))
        open(outdir + '/rc_table.c', 'w').write('\n'.join(t) + '\n')
        return n


def main():
    rom = open(sys.argv[1], 'rb').read()
    if hashlib.sha1(rom).hexdigest() != SHA1: sys.exit('not Tarzan (USA) 1.0 in .z64 order: SHA-1 must be ' + SHA1)
    meta = json.load(open(sys.argv[2]))
    ex = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'extra_functions.json')
    if os.path.exists(ex): meta['extra'] = json.load(open(ex))
    p = Program(rom, meta)
    print('%d functions added in gaps' % p.fill_gaps())
    p.analyse()
    p.check_calls()
    n = p.write(sys.argv[3])
    nf = sum(len(s.funcs) for s in p.secs)
    print('%d functions in %d sections -> %d files' % (nf, len(p.secs), n))
    print('waiting loops:', sorted(set(p.polls)))
    for w in sorted(p.warn): print('warning:', w)

if __name__ == '__main__': main()
