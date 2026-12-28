#!/usr/bin/env python3
"""
optimize.py -- source-to-source rewrites of the machine translation src/Cpp/NFS2SE.cpp for the
Nokia E7 (ARM11, one core). The upstream file stays untouched; this writes NFS2SE_e7.cpp.

    optimize.py IN OUT [--only pass,pass] [--symbian]

Every pass is a pure text transform with a self-check (it fails loudly when the code it
expects is not there, so a changed upstream file can't be silently mis-patched).
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


def fail(msg):
    sys.exit("optimize.py: " + msg)


def replace_once(src, old, new, what):
    n = src.count(old)
    if n != 1:
        fail("%s: expected 1 match, found %d" % (what, n))
    return src.replace(old, new)


# --- pass: idle -------------------------------------------------------------------------------
# The race loop (sub_471B80) polls sub_45B8F0() for the next 60 Hz game tick and, while there is
# none, runs round its loop again: a busy wait that takes the whole CPU between frames. On a
# one-core phone that starves the GUI thread (input, sound) and the GL driver. Call nfs_idle()
# on that path; the platform decides what waiting means (e7: yield; host bench: sleep).
def pass_idle(src):
    src = replace_once(
        src,
        "loc_47213C:\n\tcmp(to32i(dword_540F24), (int32_t)0);\n\tif (jz())\n\t\tgoto loc_471BDD;\n",
        "loc_47213C:\n\tcmp(to32i(dword_540F24), (int32_t)0);\n\tif (jz())\n\t{\n\t\tnfs_idle(); //e7: waiting for the next tick\n\t\tgoto loc_471BDD;\n\t}\n",
        "idle: race wait loop")
    src = replace_once(
        src,
        'extern "C" int32_t CloseHandle_wrap(int32_t arg0);\n',
        'extern "C" void nfs_idle(void);\nextern "C" int32_t CloseHandle_wrap(int32_t arg0);\n',
        "idle: declaration")
    return src


# --- pass: flags ------------------------------------------------------------------------------
# The emulated x86 flags live in the Game object, and add/sub/cmp go through out-of-line helpers
# (Fn = noinline) that store all four flags to memory on every instruction. Data-flow analysis
# (cfg.py) shows the flags almost never cross a function boundary, so each function gets its own
# local copy and inline helpers working on it: the compiler drops the flags nobody reads and turns
# cmp+jcc into a native compare and branch. Where the analysis does find flags crossing a call or
# return, exactly those are synced with the Game object.
from cfg import find_functions, build_cfg, liveness, live_out, Unknown, OPS, F6

FLAG_HELPERS = r"""
/* e7: x86 flag helpers working on a function-local copy of the flags (see e7/opt/optimize.py) */
#define XI static inline __attribute__((__always_inline__))
template<typename T> XI bool x_msb(const T v) { return v & numeric_limits<make_signed_t<T>>::min(); }
template<typename T> XI void x_zs(CPU::Flags &f, const T v) { f.zf = !v; f.sf = x_msb(v); }
XI void x_clr_co(CPU::Flags &f) { f.of = f.cf = 0; }
template<bool cf, typename T1, typename T2> XI T1 x_addh(CPU::Flags &f, const T1 a, const T2 b)
{
	ASSERT_SIZES(a, b);
	const T1 v = a + b;
	x_zs(f, v);
	f.of = (x_msb(a) != x_msb(v)) && (x_msb(a) == x_msb(b));
	if (cf) f.cf = UNSIGNED(v) < UNSIGNED(a);
	return v;
}
template<bool cf, typename T1, typename T2> XI T1 x_subh(CPU::Flags &f, const T1 a, const T2 b)
{
	ASSERT_SIZES(a, b);
	const T1 v = a - b;
	x_zs(f, v);
	f.of = (x_msb(a) != x_msb(v)) && (x_msb(a) != x_msb(b));
	if (cf) f.cf = UNSIGNED(a) < UNSIGNED(b);
	return v;
}
template<typename T1, typename T2> XI void x_add(CPU::Flags &f, T1 &a, const T2 b) { a = x_addh<true>(f, a, b); }
template<typename T1, typename T2> XI void x_sub(CPU::Flags &f, T1 &a, const T2 b) { a = x_subh<true>(f, a, b); }
template<typename T> XI void x_inc(CPU::Flags &f, T &a) { a = x_addh<false>(f, a, (GET_TYPE(a))1); }
template<typename T> XI void x_dec(CPU::Flags &f, T &a) { a = x_subh<false>(f, a, (GET_TYPE(a))1); }
template<typename T1, typename T2> XI void x_adc(CPU::Flags &f, T1 &a, const T2 b) { a = x_addh<true>(f, a, b + (T2)f.cf); }
template<typename T1, typename T2> XI void x_sbb(CPU::Flags &f, T1 &a, const T2 b) { a = x_subh<true>(f, a, b + (T2)f.cf); }
template<typename T1, typename T2> XI void x_cmp(CPU::Flags &f, const T1 a, const T2 b) { x_subh<true>(f, a, b); }
template<typename T1, typename T2> XI void x_and_(CPU::Flags &f, T1 &a, const T2 b) { ASSERT_SIZES(a, b); a &= b; x_zs(f, a); x_clr_co(f); }
template<typename T1, typename T2> XI void x_or_(CPU::Flags &f, T1 &a, const T2 b) { ASSERT_SIZES(a, b); a |= b; x_zs(f, a); x_clr_co(f); }
template<typename T1, typename T2> XI void x_xor_(CPU::Flags &f, T1 &a, const T2 b) { ASSERT_SIZES(a, b); a ^= b; x_zs(f, a); x_clr_co(f); }
template<typename T1, typename T2> XI void x_test(CPU::Flags &f, const T1 a, const T2 b) { ASSERT_SIZES(a, b); const T1 v = a & b; x_zs(f, v); x_clr_co(f); }
template<typename T1, typename T2> XI void x_shr(CPU::Flags &f, T1 &a, const T2 b)
{
	if (b == 1) f.of = x_msb(a);
	f.cf = ((UNSIGNED(a)) >> (b - 1)) & 1;
	UNSIGNED_REF(a) >>= b;
	x_zs(f, a);
}
template<typename T1, typename T2> XI void x_sar(CPU::Flags &f, T1 &a, const T2 b)
{
	if (b == 1) f.of = 0;
	f.cf = ((SIGNED(a)) >> (b - 1)) & 1;
	SIGNED_REF(a) >>= b;
	x_zs(f, a);
}
template<typename T1, typename T2> XI void x_shl(CPU::Flags &f, T1 &a, const T2 b)
{
	f.cf = (UNSIGNED(a) >> ((sizeof(a) << 3) - b)) & 1;
	a <<= b;
	if (b == 1) f.of = (f.cf != x_msb(a));
	x_zs(f, a);
}
template<typename T> XI void x_bsr(CPU::Flags &f, T &a, const uint32_t b)
{
	if (b) { a = 0x1F - __builtin_clz(b); f.zf = 0; }
	else f.zf = 1;
}
XI void x_scasb(CPU::Flags &f, const int8_t al_, int32_t &edi_)
{
	const int8_t v = al_ - *(int8_t *)edi_;
	x_zs(f, v);
	edi_ += 1;
}
XI void x_cmpsb(CPU::Flags &f, int32_t &esi_, int32_t &edi_)
{
	x_cmp(f, *(int8_t *)esi_, *(int8_t *)edi_);
	esi_ += 1;
	edi_ += 1;
}
XI void x_setnbe(CPU::Flags &f, int8_t &v) { v = (!f.cf && !f.zf); }
#undef XI
#define E7_BARRIER __asm__ __volatile__("" ::: "memory")
"""

JCC = {
    "ja": "(!flags.cf && !flags.zf)", "jb": "(flags.cf)", "jbe": "(flags.cf || flags.zf)",
    "jg": "(!flags.zf && (flags.sf == flags.of))", "jge": "(flags.sf == flags.of)",
    "jl": "(flags.sf != flags.of)", "jle": "(flags.zf || (flags.sf != flags.of))",
    "jnb": "(!flags.cf)", "jns": "(!flags.sf)", "jnz": "(!flags.zf)", "js": "(flags.sf)",
    "jz": "(flags.zf)",
}
FLAG_ORDER = ["cf", "pf", "af", "zf", "sf", "of"]
FULL_COPY_OPS = ("pushf", "popf", "sahf", "lahf")


def flag_sync(direction, flags):
    """statements moving the given flags between the local copy and the Game object"""
    fl = [f for f in FLAG_ORDER if f in flags]
    if direction == "load":
        return " ".join("flags.%s = CPU::flags.%s;" % (f, f) for f in fl)
    return " ".join("CPU::flags.%s = flags.%s;" % (f, f) for f in fl)


def flags_fixpoint(funcs):
    """EXIT_LIVE (flags a function must hand back to its callers) and ENTRY_LIVE per function"""
    exit_live = {f.name: set() for f in funcs}
    while True:
        changed = False
        entry_live = {}
        lives = {}
        for f in funcs:
            li = liveness(f, exit_live[f.name])
            lives[f.name] = li
            entry_live[f.name] = li[id(f.entry)]
            for n in f.nodes:
                if n.kind == "call" and n.callee in exit_live:
                    lo = live_out(f, li, n, exit_live[f.name])
                    if not lo <= exit_live[n.callee]:
                        exit_live[n.callee] |= lo
                        changed = True
                elif n.kind == "tail" and n.callee in exit_live:
                    if not exit_live[f.name] <= exit_live[n.callee]:
                        exit_live[n.callee] |= exit_live[f.name]
                        changed = True
                elif n.kind == "icall":
                    if live_out(f, li, n, exit_live[f.name]):
                        fail("flags: flags live after an indirect call in " + f.name)
        if not changed:
            return exit_live, entry_live, lives


def barrier_labels(f, lines):
    """labels that start a loop (target of a goto further down) with no call in its body"""
    labels = {}
    for i in range(f.start + 2, f.end):
        m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*):", lines[i])
        if m:
            labels[m.group(1)] = i
    out = []
    for i in range(f.start + 2, f.end):
        m = re.search(r"\bgoto ([A-Za-z_][A-Za-z0-9_]*);", lines[i])
        if not m or m.group(1) not in labels:
            continue
        t = labels[m.group(1)]
        if t >= i:
            continue
        body = lines[t + 1:i]
        if any(re.search(r"\b_[A-Za-z0-9_]+\(\);|\bcall\(|_wrap\(|nfs_idle", l) for l in body):
            continue
        out.append((t, m.group(1)))
    return out


def pass_flags(src):
    lines = src.split("\n")
    funcs = find_functions(lines)
    for f in funcs:
        try:
            build_cfg(f, lines)
        except Unknown as e:
            fail("flags: can't parse %s: %s" % (f.name, e))
    exit_live, entry_live, lives = flags_fixpoint(funcs)
    stats = {"exit_sync": 0, "call_sync": 0, "full": 0}
    op_re = re.compile(r"^(\t+)(%s)\(" % "|".join(
        k for k in OPS if k not in FULL_COPY_OPS + ("scasb", "cmpsb", "setnbe")))
    jcc_re = re.compile(r"\b(%s)\(\)" % "|".join(JCC))
    for f in funcs:
        body = lines[f.start + 2:f.end]
        full = any(re.search(r"\b(%s)\(\)" % "|".join(FULL_COPY_OPS), l) for l in body)
        node_at = {}
        for n in f.nodes:
            node_at.setdefault(n.line, []).append(n)
        ex = exit_live[f.name]
        if full:
            stats["full"] += 1
            store = "CPU::flags = flags;"
        else:
            store = flag_sync("store", ex)
            if ex:
                stats["exit_sync"] += 1
        for i in range(f.start + 2, f.end):
            l = lines[i]
            st = l.strip()
            # helpers -> local-flags versions
            l = op_re.sub(lambda m: "%sx_%s(flags, " % (m.group(1), m.group(2)), l)
            l = jcc_re.sub(lambda m: JCC[m.group(1)], l)
            l = l.replace("scasb();", "x_scasb(flags, al, edi);")
            l = l.replace("cmpsb();", "x_cmpsb(flags, esi, edi);")
            l = re.sub(r"\bsetnbe\(", "x_setnbe(flags, ", l)
            l = l.replace("sahf();", "flags.setLo((ah & 0xD7) | 0x02);")
            l = l.replace("lahf();", "ah = (flags.getLo() & 0xD7) | 0x02;")
            l = l.replace("pushf();", "push16(flags.getWord());")
            l = l.replace("popf();", "{ uint16_t w_; pop16(w_); flags.setWord(w_); }")
            for n in node_at.get(i, []):
                if n.kind in ("call", "icall"):
                    pre = ""
                    if n.kind == "call" and n.callee in entry_live and entry_live[n.callee]:
                        pre = flag_sync("store", entry_live[n.callee]) + " "
                        stats["call_sync"] += 1
                    # reloading every flag is free where it is dead (the compiler drops it)
                    m = re.match(r"^(\t+)(.*?)(\s*//.*)?$", l)
                    l = m.group(1) + pre + m.group(2) + " " + flag_sync("load", F6) + (m.group(3) or "")
                elif n.kind == "exit" and st.endswith("return;") and store:
                    # "return;" and "esp += N; return;" (ret N)
                    l = l[:l.rindex("return;")] + "{ %s return; }" % store + l[l.rindex("return;") + len("return;"):]
            lines[i] = l
        # Loops without a call: some poll memory another thread or the timer writes (waiting
        # for the loader, the next tick). The old out-of-line helpers made every iteration
        # reload memory; with everything inlined the compiler may hoist the load and spin
        # forever, so such loop heads get a compiler barrier (no instruction emitted).
        for lab_line, lab_name in barrier_labels(f, lines):
            if not lines[lab_line].endswith(" E7_BARRIER;"):
                lines[lab_line] = lines[lab_line] + " E7_BARRIER;"
                stats["barriers"] = stats.get("barriers", 0) + 1
        # the exit at the closing brace
        if store:
            lines[f.end] = "\t" + store + "\n}"
        decl = "\tCPU::Flags flags = CPU::flags;" if full else "\tCPU::Flags flags; " + flag_sync("load", F6)
        lines[f.start + 1] = "{\n" + decl
    out = "\n".join(lines)
    # nothing may still reach the Game object's flags through the member helpers
    bodies = out[out.index("\nFn(void) Game::"):]
    left = re.findall(r"^\t+(?:add|sub|cmp|and_|or_|xor_|test|adc|sbb|inc|dec|shr|sar|shl|bsr|scasb|cmpsb|setnbe|sahf|lahf|pushf|popf|j[a-z]+)\(.*$", bodies, re.M)
    if left:
        fail("flags: %d helper calls left unconverted, e.g. %s" % (len(left), left[0]))
    out = replace_once(out, "\nstruct Game : public Application\n", FLAG_HELPERS + "\nstruct Game : public Application\n", "flags: helpers")
    print("optimize.py: flags: %d functions, %d sync exits, %d sync calls, %d full copies, %d loop barriers" % (
        len(funcs), stats["exit_sync"], stats["call_sync"], stats["full"], stats.get("barriers", 0)))
    return out


def pass_fpu_(src):
    import fpu
    return fpu.pass_fpu(src, fail)


def pass_regs_(src):
    import regs
    return regs.pass_regs(src, fail)


def pass_hand_(src):
    import hand
    return hand.pass_hand(src, fail)


def pass_trace(src):
    """Record main game function entries without mixing in audio/worker calls."""
    lines = src.split("\n")
    out = []
    names = []
    for i, l in enumerate(lines):
        out.append(l)
        if l == "{" and i > 0:
            m = re.match(r"^Fn\(void\) Game::(_[A-Za-z0-9_]+)\(\)$", lines[i - 1])
            if m:
                out.append("\tif (this == main_game_thread) { "
                           "e7_tr_ring[e7_tr_pos & 255] = %d; ++e7_tr_pos; }" % len(names))
                names.append(m.group(1))
    hdr = ('extern void *main_game_thread;\n'
           'extern "C" { extern volatile unsigned e7_tr_ring[256]; extern volatile unsigned e7_tr_pos; }')
    TRACE_NAMES[:] = names
    return hdr + "\n" + "\n".join(out)


TRACE_NAMES = []

def pass_wide(src):
    """widescreen: when the game has set up a 3D projection (_sub_433910: focal x = half width /
    tan(horizontal fov)), the renderer may narrow it (OpenGL2.c e7_wide_wrap) so a 16:9 view
    fits the 640x480 frame, which it then shows stretched to the full screen (hor+)"""
    head = "Fn(void) Game::_sub_433910()\n{\n"
    a = src.index(head)
    b = src.index("\n}\n", a)
    body = src[a:b]
    n = body.count("\tesp += 0x1C; return;")
    if n != 2:
        fail("wide: _sub_433910 has %d exits, expected 2" % n)
    body = body.replace("\tesp += 0x1C; return;", "\te7_wide_wrap(dword_4D5294);\n\tesp += 0x1C; return;")
    return src[:a] + 'extern "C" void e7_wide_wrap(int8_t *focal_x);\n' + body + src[b:]


def pass_align(src):
    """to32i/to16i/to64i take any address the x86 code computed, and x86 doesn't care about
    alignment (structs in the game's packed data, pointers into file buffers). ARMv6 does plain
    unaligned LDR/STR/LDRH/STRH in hardware, but not LDM/STM/LDRD/STRD, which GCC merges
    neighbouring int32_t accesses into: an alignment fault, fatal on the phone (EKA2L1 doesn't
    check; qemu does). Accessing through aligned(1) types keeps single loads and stores."""
    hdr = ("typedef int64_t __attribute__((aligned(1), may_alias)) e7_i64u;\n"
           "typedef int32_t __attribute__((aligned(1), may_alias)) e7_i32u;\n"
           "typedef int16_t __attribute__((aligned(1), may_alias)) e7_i16u;\n")
    n = 0
    for t, u in (("int64_t", "e7_i64u"), ("int32_t", "e7_i32u"), ("int16_t", "e7_i16u")):
        old = "static FnInl(%s &) to%si(const T addr)\n\t{\n\t\treturn *(%s *)addr;" % (t, t[3:5], t)
        new = "static FnInl(%s &) to%si(const T addr)\n\t{\n\t\treturn *(%s *)addr;" % (u, t[3:5], u)
        n += src.count(old)
        src = src.replace(old, new)
    if n != 3:
        fail("align: found %d of the 3 accessors" % n)
    a = src.index("struct Application : public CPU")
    return src[:a] + hdr + src[a:]


def pass_chp(src):
    """___CHP (the Watcom runtime's "chop": RC = truncate, frndint, RC back) is a no-op in this
    translation (frndint is one: the x87 -> int stores truncate like C casts), but each call
    costs a call, the registers synced through CPU::, and in an FPU-rewritten function the x87
    stack stored to memory and loaded back. Drop the calls (___CHP itself stays for __CHP)."""
    call = "\tesp -= 4; ___CHP(); esp += 4; //call"
    n = src.count(call + "\n")
    if n < 100:
        fail("chp: %d calls, expected 125" % n)
    return src.replace(call + "\n", "\t//e7: ___CHP() dropped: a no-op here\n")


def pass_ff(src):
    """force feedback for everyone (the phone's vibra): the game's FF module (0x4780C0..0x4795FF)
    turns itself on at race start (_sub_4790E0) only if the player's controls are bound to a
    joystick (_sub_4780C0), so with the touch buttons or tilt KEYS nothing reached the motor.
    Make that check always true, and hand every jolt to e7_ff_jolt(direction in degrees,
    duration in ms, magnitude 0..10000). All the collision effects (car and wall hits, scrapes,
    landings, crashes) go through _sub_4781F0; at loc_478201 its rate limit has let the jolt
    through and eax, edx, ebx point to the direction, duration and magnitude. The DirectInput
    calls stay: a real FF joystick (other platforms) still gets its forces."""
    head = "Fn(void) Game::_sub_4790E0()\n{\n"
    a = src.index(head)
    b = src.index("\n}\n", a)
    body = src[a:b]
    call = "\tesp -= 4; _sub_4780C0(); esp += 4; //call\n"
    if body.count(call) != 1:
        fail("ff: _sub_4790E0 has %d calls of _sub_4780C0, expected 1" % body.count(call))
    body = body.replace(call, "\teax = 1; //e7: force feedback (vibra) with any controls, not only a joystick\n")
    src = src[:a] + body + src[b:]
    src = replace_once(
        src,
        "\tif (jge())\n\t\tgoto loc_478201;\n\tpop32(esi);\n\treturn;\nloc_478201:\n",
        "\tif (jge())\n\t\tgoto loc_478201;\n\tpop32(esi);\n\treturn;\nloc_478201:\n"
        "\te7_ff_jolt(to32i(eax), to32i(edx), to32i(ebx)); //e7: the jolt to the vibra\n",
        "ff: _sub_4781F0 jolt")
    a = src.index("Fn(void) Game::_sub_4781F0()")
    return src[:a] + 'extern "C" void e7_ff_jolt(int32_t dir, int32_t ms, int32_t mag);\n' + src[a:]


def init_packed_pointers_at_runtime(src):
    # The translated data keeps x86 byte offsets. Symbian rejects relocations at
    # unaligned addresses, so write pointer fields when the game starts.
    start = "} static _data alignas(4) = {\n"
    if src.count(start) != 1:
        fail("packed pointers: expected one _data initializer")
    declarations, rest = src.split(start)
    initializer, rest = rest.split("\n};", 1)
    members = {member: fields for fields, member in re.findall(
        r"^\tstruct packed \{([^{}]+)\} (\w+);$", declarations, re.MULTILINE)}
    assignments = []
    rows = []
    renamed = set()
    for row in initializer.splitlines():
        if "(void *)" not in row:
            rows.append(row)
            continue
        match = re.fullmatch(r"\t\{([^{}]+)\}, /\* (\w+) \*/", row)
        if not match or match.group(2) not in members:
            fail("packed pointers: unexpected initializer " + row[:80])
        values, member = match.group(1).split(","), match.group(2)
        fields = []
        for declaration in members[member].rstrip(";").split(";"):
            field = re.fullmatch(r"(void \*|\w+ )(\w+)(?:\[(\d+)\])?", declaration)
            if not field:
                fail("packed pointers: unexpected field " + declaration)
            pointer = field.group(1) == "void *"
            if field.group(3):
                fields.extend(("%s[%d]" % (field.group(2), i), pointer) for i in range(int(field.group(3))))
            else:
                fields.append((field.group(2), pointer))
        if len(values) != len(fields):
            fail("packed pointers: initializer size mismatch for " + member)
        for i, (field, pointer) in enumerate(fields):
            if pointer and values[i].startswith("(void *)"):
                assignments.append("\t_data.e7_%s.%s = %s;" % (member, field, values[i]))
                values[i] = "nullptr"
                renamed.add(member)
            elif "(void *)" in values[i]:
                fail("packed pointers: unexpected pointer in " + member + "." + field)
        rows.append("\t{" + ",".join(values) + "}, /* " + member + " */")
    if not assignments:
        fail("packed pointers: no pointer fields found")
    # Keep the game's address macros while making the actual members accessible.
    declarations = re.sub(r"(\} )(\w+)(;\n)", lambda match:
                          match.group(1) + "e7_" + match.group(2) + match.group(3)
                          if match.group(2) in renamed else match.group(0), declarations)
    declarations = re.sub(r"(&_data\.)(\w+)", lambda match:
                          match.group(1) + "e7_" + match.group(2)
                          if match.group(2) in renamed else match.group(0), declarations)
    init = ("\n\nstatic void e7_init_packed_pointers()\n{\n"
            "\tstatic bool initialized = false;\n\tif (initialized)\n\t\treturn;\n"
            + "\n".join(assignments) + "\n\tinitialized = true;\n}\n")
    src = declarations + start + "\n".join(rows) + "\n};" + init + rest
    entry = 'extern "C" void nfs2seEntrypoint()\n{\n'
    return replace_once(src, entry, entry + "\te7_init_packed_pointers();\n",
                        "packed pointers: game entry point")


PASSES = [
    ("ff", pass_ff),         # first: it patches the plain translation
    ("chp", pass_chp),
    ("align", pass_align),
    ("wide", pass_wide),
    ("idle", pass_idle),
    ("fpu", pass_fpu_),      # before "flags": it only adds lines the flags pass can still parse
    ("flags", pass_flags),
    ("regs", pass_regs_),    # after "flags": it works on lines, flags parses the control flow
    ("hand", pass_hand_),    # last: hot functions written by hand (e7/opt/hand.py)
]


def main():
    args = sys.argv[1:]
    symbian = "--symbian" in args
    if symbian:
        args.remove("--symbian")
    only = None
    if "--only" in args:
        i = args.index("--only")
        only = set(args[i + 1].split(","))
        del args[i:i + 2]
    if len(args) != 2:
        fail("usage: optimize.py IN OUT [--only pass,pass] [--symbian]")
    src = open(args[0]).read()
    for name, fn in PASSES:
        if only is None or name in only:
            src = fn(src)
            print("optimize.py: applied", name)
    if symbian:
        src = init_packed_pointers_at_runtime(src)
    if os.environ.get("E7_TRACE"):
        src = pass_trace(src)
        open(args[1].replace(".tmp", "") + ".names", "w").write("\n".join(TRACE_NAMES) + "\n")
        print("optimize.py: applied trace")
    open(args[1], "w").write(src)


if __name__ == "__main__":
    main()
