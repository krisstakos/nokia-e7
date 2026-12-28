#!/usr/bin/env python3
# Split the recompiled game code (srczz/*.h, normally pasted into ONE giant C
# function by src/zz.c) into one C function per file, so it compiles in
# parallel and GCC can optimise each function properly on the ARM11.
#
#   zzsplit.py <srczz dir> <out dir>
#
# Every MIPS address that is a label gets a codemap entry pointing at the
# function of the file that holds it; the function's entry switch jumps to the
# label. Inside a file, branches stay gotos. A goto to another file's label
# (a JAL, a tail jump, shared code) becomes ZZ_GOTO_EXT(fn, addr), which is a
# direct tail call (no stack growth: GCC turns `return f(x)` into a branch).
# A jump-register return to another file just returns the address to the
# dispatcher (EMU_Invoke's loop). Code running off the end of a file falls
# into the next one, so each function ends by "jumping" to its end address.
#
# Python 3.5 compatible (the nokia-cxx image).
import os
import re
import sys

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)

# the renderer functions that work on the scratchpad (V1 = 0x1F800000 all
# through them): compiled with V1 as a constant (see below). The value says
# whether their other guest accesses also check the scratchpad inline
# (C2C_SCRATCH_INLINE, src/emu.h): yes where those are mostly scratchpad
# table lookups (V0 = index + V1), no in 420F4 (they are mostly RAM).
SCRATCH_HOT = {'zz_420f4': False, 'zz_3dfac': True, 'zz_42fa8': True, 'zz_3eb74': True}

RE_V1_SET = re.compile(r'^\s*V1 = 0x1F800000;\s*$', re.M)
RE_V1 = re.compile(r'\bV1\b')

def v1_set_first(code, label):
    """entering at label is safe with any V1 when the straight-line code after
    it sets V1 = 0x1F800000 before reading V1 or branching"""
    after = code.split(label + ':', 1)[1].split('\n')
    for ln in after[1:]:
        if RE_V1_SET.match(ln):
            return True
        if RE_V1.search(ln) or re.search(r'\b(if|goto|return|switch|while|for)\b|ZZ_|[{}]', ln):
            return False
    return False

inc = open(os.path.join(src, 'zz_include.h')).read().splitlines()

RE_LABEL = re.compile(r'^(ZZ_[0-9A-F]+(?:_[0-9A-F]+)?):', re.M)
RE_MARK = re.compile(r'^ZZ_MARK_TARGET\((0x[0-9A-F]+),(0x[0-9A-F]+),(\w+)\);', re.M)
RE_NATIVE = re.compile(r'^ZZ_MARK_NATIVE\((0x[0-9A-F]+),(0x[0-9A-F]+),(\w+),(\w+)\);')
# SLLV/SRLV/SRAV: MIPS uses the low 5 bits of the shift register. x86 masks
# the count the same way, but ARM shifts by the low byte (>= 32 gives 0 or
# the sign), so the generated `A = B << C;` must mask explicitly.
RE_VSHIFT = re.compile(r'\b([A-Z][A-Z0-9]{1,3}) = ((?:\(int32_t\))?[A-Z][A-Z0-9]{1,3}) (<<|>>) ([A-Z][A-Z0-9]{1,3});')

units = []      # ordered: ('file', name, text) or ('native', start, end, label, fn)
for line in inc:
    m = re.match(r'#include "(zz_[0-9a-f]+)\.h"', line)
    if m:
        name = m.group(1)
        text = open(os.path.join(src, name + '.h')).read()
        if '#ifdef ZZ_INCLUDE_CODE' in text:
            text = RE_VSHIFT.sub(r'\1 = \2 \3 (\4 & 31);', text)
            units.append(('file', name, text))
            continue
        # a reversed function: the file only marks it native
        for l in text.splitlines():
            n = RE_NATIVE.match(l)
            if n:
                units.append(('native', int(n.group(1), 16), int(n.group(2), 16), n.group(3), n.group(4)))
            elif l.strip():
                raise SystemExit('zzsplit: unexpected line in %s.h: %s' % (name, l))
        continue
    m = RE_NATIVE.match(line)
    if m:
        units.append(('native', int(m.group(1), 16), int(m.group(2), 16), m.group(3), m.group(4)))
        continue
    if line.strip():
        raise SystemExit('zzsplit: unexpected line in zz_include.h: ' + line)

label_addr = {}     # label -> address
label_unit = {}     # label -> function name
marks = []          # (start, end, function, is_entry)
for u in units:
    if u[0] == 'native':
        _, start, end, label, fn = u
        label_addr[label] = start
        label_unit[label] = 'ZZN_' + fn
        marks.append((start, end, 'ZZN_' + fn))
        continue
    _, name, text = u
    fname = 'ZZF_' + name[3:].upper()
    for m in RE_MARK.finditer(text):
        s, e, label = int(m.group(1), 16), int(m.group(2), 16), m.group(3)
        label_addr[label] = s
        label_unit[label] = fname
        marks.append((s, e, fname))

RE_GOTO = re.compile(r'goto (ZZ_[0-9A-F]+(?:_[0-9A-F]+)?);')
RE_JR = re.compile(r'^\s*ZZ_JUMPREGISTER\((0x[0-9A-F]+),(\w+)\);\s*$', re.M)

protos = set()
nfiles = 0
for u in units:
    if u[0] != 'file':
        continue
    _, name, text = u
    fname = 'ZZF_' + name[3:].upper()
    code = text.split('#ifdef ZZ_INCLUDE_CODE', 1)[1].split('#endif', 1)[0]
    local = set(RE_LABEL.findall(code))
    entries = [(label_addr[l], l) for l in local]
    entries.sort()
    end = max(e for (s, e, f) in marks if f == fname)
    used_ext = set()

    def jr(m):
        target = m.group(2)
        if target in local:
            return m.group(0)
        return ''           # handled by ZZ_JUMPREGISTER_END (returns to the dispatcher)
    code = RE_JR.sub(jr, code)

    def goto(m):
        target = m.group(1)
        if target in local:
            return m.group(0)
        if target not in label_addr:
            raise SystemExit('zzsplit: %s: unknown label %s' % (name, target))
        tf = label_unit[target]
        used_ext.add(tf)
        return 'ZZ_GOTO_EXT(%s,0x%08X);' % (tf, label_addr[target])
    code = RE_GOTO.sub(goto, code)

    nxt = [f for (s, e, f) in marks if s == end]
    tail = []
    if nxt:
        tail.append('\tZZ_GOTO_EXT(%s,0x%08X);' % (nxt[0], end))
        if nxt[0] != fname:
            used_ext.add(nxt[0])
    else:
        tail.append('\treturn 0x%08X;' % end)

    def body(fn, code, guard=None, storage=''):
        b = [storage + 'uint32_t %s(uint32_t address)' % fn, '{',
             '\tuint32_t jr_dest;', '\t(void)jr_dest;']
        if guard:
            b += guard
        b += ['\tswitch (address)', '\t{']
        for a, l in entries:
            b.append('\tcase 0x%08X: goto %s;' % (a, l))
        b += ['\tdefault: return ZZ_BadEntry(address);', '\t}', code.strip('\n')] + tail + ['}']
        return b

    lines = ['/* generated by e7/tools/zzsplit.py from srczz/%s.h - do not edit */' % name]
    if SCRATCH_HOT.get(name):
        lines.append('#define C2C_SCRATCH_INLINE 1 /* lives on the scratchpad, see src/emu.h */')
    lines.append('#include "zzrt.h"')
    for f in sorted(used_ext):
        lines.append('extern uint32_t %s(uint32_t address);' % f)
    if name in SCRATCH_HOT:
        # V1 only ever holds the scratchpad base in these functions: a copy
        # with V1 as a constant turns every V1+k access into a direct load or
        # store. Entered with any other V1 (never seen), the generic copy runs.
        safe = [a for (a, l) in entries if v1_set_first(code, l)]
        spec = RE_V1_SET.sub('\tEMU_GPR(EMU_REG_V1) = 0x1F800000;', code)
        guard = ['\tif (__builtin_expect(EMU_GPR(EMU_REG_V1) != 0x1F800000, 0))', '\t{']
        if safe:
            guard.append('\t\tswitch (address) { %s break; default: return %s_any(address); }'
                         % (' '.join('case 0x%08X:' % a for a in safe), fname))
        else:
            guard.append('\t\treturn %s_any(address);' % fname)
        guard.append('\t}')
        lines.append('static uint32_t %s_any(uint32_t address) __attribute__((noinline, cold));' % fname)
        lines += ['#undef V1', '#define V1 0x1F800000u']
        lines += body(fname, spec, guard)
        lines += ['#undef V1', '#define V1 EMU_GPR(EMU_REG_V1)']
        lines += body(fname + '_any', code, storage='static ')
    else:
        lines += body(fname, code)
    open(os.path.join(out, name + '.c'), 'w').write('\n'.join(lines) + '\n')
    protos.add(fname)
    nfiles += 1

# codemap registration + native wrappers
t = ['/* generated by e7/tools/zzsplit.py - do not edit */', '#include "zzrt.h"']
for f in sorted(protos):
    t.append('extern uint32_t %s(uint32_t address);' % f)
natives = [u for u in units if u[0] == 'native']
for _, s, e, label, fn in natives:
    t.append('extern void %s(void);' % fn)
    t.append('uint32_t ZZN_%s(uint32_t address) { EMU_NativeCall((void *)&%s); return RA; }' % (fn, fn))
t.append('void ZZ_Init(void)')
t.append('{')
t.append('\tstatic const struct { uint32_t start, end; uint32_t (*fn)(uint32_t); } marks[] = {')
for s, e, f in marks:
    t.append('\t\t{ 0x%08X, 0x%08X, %s },' % (s, e, f))
t.append('\t};')
t.append('\tfor (unsigned i = 0; i < sizeof(marks) / sizeof(marks[0]); i++)')
t.append('\t{')
t.append('\t\tEMU_codemap[(marks[i].start & 0x1FFFFF) >> 2] = marks[i].fn;')
t.append('\t\tfor (uint32_t a = marks[i].start + 4; a < marks[i].end; a += 4)')
t.append('\t\t\tEMU_codemap[(a & 0x1FFFFF) >> 2] = EMU_ExecuteBadEntryPointCode;')
t.append('\t}')
t.append('}')
open(os.path.join(out, 'zz_table.c'), 'w').write('\n'.join(t) + '\n')
print('zzsplit: %d functions, %d labels, %d natives' % (nfiles, len(marks), len(natives)))
