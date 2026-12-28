"""
fpu.py -- the "fpu" pass of optimize.py: the emulated x87 register stack in function locals.

The translation keeps the x87 stack in the Game object (double regs[8] + a top index) and every
FPU instruction reads `top` and loads/stores a register in memory. Game memory is written through
plain pointers (and the code is built with -fno-strict-aliasing), so the compiler can't keep any
of it in registers. But within a function the stack depth is static: compiled code pushes and
pops the same way on every path. So for each function this computes the depth at every
statement (relative to entry) and gives each stack position k = 1, 2, ... (k-th value pushed by
this function, counted from the entry's top) its own local `double e7_fK`. st(i) at depth d is
position d - i. Positions <= 0 are values the caller left on the stack: those stay in memory.

The Game object's stack is made exact again wherever other code can see it: before each call
(positions 1..d stored, top set), after it (positions reloaded, the callee may have pushed or
popped, its net effect is known from the same analysis), and at every exit (returns go through
one exit label). A function whose depth is not consistent, or that calls code whose effect is
unknown, is left as it is.

Only separate lines are added and `return;` becomes `goto e7_fpu_exit;`, so the flags pass (which
parses the code with cfg.py too) can run after this one.
"""
import re

from cfg import find_functions, build_cfg, Unknown

# op -> (stack effect, rewrite(args, R) -> statement); R(i) = the lvalue of st(i) before the op,
# P = the lvalue of the pushed position (st(0) after a push)
PUSH, POP, POP2 = 1, -1, -2

OP_LINE = re.compile(r"^(\t+)([a-z_0-9]+)\((.*)\);(\s*//.*)?$")

FPU_OPS = set("""finit fnstsw fstcw fldcw fldz fld1 fchs frndint fcompp fild fld fld_st fistp
fstp fstp_st fst fst_st fsqrt fcos fptan fxch_st fcomp fadd fadd_st faddp_st fsub fsub_st
fsubp_st fsubr fsubrp_st fmul fmul_st fmulp_st fdiv fdiv_st fdivp_st fdivr fdivrp_st""".split())

DELTA = {
    "fldz": 1, "fld1": 1, "fild": 1, "fld": 1, "fld_st": 1, "fptan": 1,
    "fistp": -1, "fstp": -1, "fstp_st": -1, "fcomp": -1, "faddp_st": -1, "fsubp_st": -1,
    "fsubrp_st": -1, "fmulp_st": -1, "fdivp_st": -1, "fdivrp_st": -1,
    "fcompp": -2,
}
# ops that don't touch the register stack (they stay as they are)
KEEP = {"finit", "fnstsw", "fstcw", "fldcw", "frndint"}

HELPERS = r"""
/* e7: FILD as in Game::fild: the integer is copied to an aligned temporary first (VFP faults on
 * unaligned loads) */
template<typename T> static inline __attribute__((__always_inline__)) double x_fild(const T &val)
{
	static_assert(!is_floating_point<decay_t<decltype(val)>>::value, "FILD requires integer!");
	alignas(max<size_t>(sizeof(T), 4)) MAYBE_VOLATILE const auto valAligned = val;
	return valAligned;
}
"""


def split_args(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def fpu_op(text):
    """(op, args) of an FPU statement, or None"""
    m = OP_LINE.match("\t" + text) if not text.startswith("\t") else OP_LINE.match(text)
    if m and m.group(2) in FPU_OPS:
        return m.group(2), split_args(m.group(3))
    return None


def slot(k):
    return "e7_f%d" % k if k >= 1 else "fpu.regs[(e7_fpu_t0 + %d) & 7]" % (-k)


def rewrite(op, args, d):
    """C++ for an FPU op at stack depth d (before it)"""
    R = lambda i: slot(d - i)       # st(i) before the op
    P = slot(d + 1)                 # the pushed position
    st = lambda i: R(int(i))
    if op in KEEP:
        return None
    if op == "fldz":
        return "%s = 0.0;" % P
    if op == "fld1":
        return "%s = 1.0;" % P
    if op == "fld":
        return "%s = %s;" % (P, args[0])
    if op == "fild":
        return "%s = x_fild(%s);" % (P, args[0])
    if op == "fld_st":
        return "%s = %s;" % (P, st(args[0]))
    if op in ("fistp", "fstp", "fst"):
        return "%s = %s;" % (args[0], R(0))
    if op in ("fstp_st", "fst_st"):
        return "%s = %s;" % (st(args[0]), R(0))
    if op == "fchs":
        return "%s = -%s;" % (R(0), R(0))
    if op == "fsqrt":
        return "%s = sqrt(%s);" % (R(0), R(0))
    if op == "fcos":
        return "%s = cos(%s);" % (R(0), R(0))
    if op == "fptan":
        return "%s = tan(%s); %s = 1.0;" % (R(0), R(0), P)
    if op == "fxch_st":
        return "swap(%s, %s);" % (R(0), st(args[0]))
    if op == "fcomp":
        return "fpu.compare(%s, %s);" % (R(0), args[0])
    if op == "fcompp":
        return "fpu.compare(%s, %s);" % (R(0), R(1))
    for base, sym in (("fadd", "+"), ("fsub", "-"), ("fmul", "*"), ("fdiv", "/")):
        if op == base:
            return "%s %s= %s;" % (R(0), sym, args[0])
        if op in (base + "_st", base + "p_st"):
            return "%s %s= %s;" % (st(args[0]), sym, st(args[1]))
    if op == "fsubr":
        return "%s = %s - %s;" % (R(0), args[0], R(0))
    if op == "fdivr":
        return "%s = %s / %s;" % (R(0), args[0], R(0))
    if op == "fsubrp_st":
        return "%s = %s - %s;" % (st(args[0]), st(args[1]), st(args[0]))
    if op == "fdivrp_st":
        return "%s = %s / %s;" % (st(args[0]), st(args[1]), st(args[0]))
    raise Unknown("fpu op " + op)


class Info:
    def __init__(self, f):
        self.f = f
        self.depth = None       # node id -> depth before the node
        self.delta = None       # net effect (depth at the exits), None: unknown
        self.uses = False       # has FPU ops
        self.max = 0
        self.min = 0


def analyze(info, lines, deltas):
    """depth before each node; returns (ok, delta) -- ok False: inconsistent or unknown callee
    (None: depends on a callee not analyzed yet)"""
    f = info.f
    depth = {id(f.entry): 0}
    work = [f.entry]
    exits = set()
    lo = hi = 0
    while work:
        n = work.pop()
        d = depth[id(n)]
        lo, hi = min(lo, d), max(hi, d)
        out = d
        if n.kind in ("call", "tail"):
            if n.callee not in deltas:
                return False, "unknown callee " + str(n.callee)
            c = deltas[n.callee]
            if c is None:
                return None, n.callee
            out = d + c
        elif n.kind == "icall":
            return False, "indirect call"
        else:
            o = fpu_op(n.text)
            if o:
                info.uses = True
                op, args = o
                out = d + DELTA.get(op, 0)
                # registers read by the op must exist in this function's view: st(i) at d is
                # position d - i; positions <= 0 are the caller's, fine
        if n.kind in ("exit", "tail"):
            exits.add(out)
            continue
        for s in n.succ:
            if id(s) in depth:
                if depth[id(s)] != out:
                    return False, "inconsistent depth at line %d" % (s.line + 1)
            else:
                depth[id(s)] = out
                work.append(s)
    if len(exits) > 1:
        return False, "exits at different depths %s" % sorted(exits)
    info.depth = depth
    info.min, info.max = lo, hi
    return True, (exits.pop() if exits else 0)


def pass_fpu(src, fail):
    lines = src.split("\n")
    funcs = find_functions(lines)
    infos = {}
    for f in funcs:
        try:
            build_cfg(f, lines)
        except Unknown as e:
            fail("fpu: can't parse %s: %s" % (f.name, e))
        infos[f.name] = Info(f)
    deltas = {name: None for name in infos}
    status = {}
    pending = set(infos)
    while pending:
        progress = False
        for name in sorted(pending):
            ok, r = analyze(infos[name], lines, deltas)
            if ok is None:
                continue
            pending.discard(name)
            progress = True
            if ok:
                deltas[name] = r
                status[name] = "ok"
            else:
                status[name] = r
                del deltas[name]     # unknown: callers can't be analyzed either
        if not progress:
            # call cycles: assume the members leave the stack as they found it, check it holds
            for name in pending:
                deltas[name] = 0
            changed = True
            while changed:
                changed = False
                for name in sorted(pending):
                    if name not in deltas:
                        continue
                    ok, r = analyze(infos[name], lines, deltas)
                    if ok is not True or r != 0:
                        status[name] = r if ok is False else "cycle, delta %s" % r
                        del deltas[name]
                        changed = True
            for name in pending:
                if name in deltas:
                    status[name] = "ok"
                    infos[name].depth is not None or fail("fpu: no depths for " + name)
            pending = set()
    # analyses done with a later-invalidated assumption are redone below per function anyway
    rewritten = skipped = 0
    reasons = {}
    for name, info in infos.items():
        if not info.uses:
            continue
        if status.get(name) != "ok":
            skipped += 1
            r = status.get(name, "?")
            r = re.sub(r"_sub_[0-9A-F]+|line \d+|\[.*\]", "X", str(r))
            reasons[r] = reasons.get(r, 0) + 1
            continue
        ok, delta = analyze(info, lines, deltas)
        if ok is not True or delta != deltas[name]:
            fail("fpu: %s changed its mind" % name)
        if info.max > 8 or info.min < -8:
            skipped += 1
            reasons["too deep"] = reasons.get("too deep", 0) + 1
            continue
        emit(info, lines, deltas, delta)
        rewritten += 1
    out = "\n".join(lines)
    out = out.replace("\nstruct Game : public Application\n", HELPERS + "\nstruct Game : public Application\n", 1)
    print("optimize.py: fpu: %d functions rewritten, %d left as they are %s" % (
        rewritten, skipped, sorted(reasons.items(), key=lambda x: -x[1])))
    return out


def sync_store(d):
    s = ["fpu.regs[(e7_fpu_t0 - %d) & 7] = %s;" % (k, slot(k)) for k in range(1, d + 1)]
    s.append("fpu.status.top = (e7_fpu_t0 - %d) & 7;" % d)
    return " ".join(s)


def sync_load(d):
    return " ".join("%s = fpu.regs[(e7_fpu_t0 - %d) & 7];" % (slot(k), k) for k in range(1, d + 1))


def emit(info, lines, deltas, delta):
    f = info.f
    before = {}     # line index -> text to put on a line before it
    after = {}
    for n in f.nodes:
        d = info.depth.get(id(n))
        if d is None:
            continue    # unreachable
        if n.kind == "call":
            before[n.line] = sync_store(d)
            ld = sync_load(d + deltas[n.callee])
            if ld:
                after[n.line] = ld
        elif n.kind == "tail":
            before[n.line] = sync_store(d)
        elif n.kind == "exit" and n.text.endswith("return;"):
            # "return;" and "esp += N; return;" (ret N)
            lines[n.line] = re.sub(r"return;$", "goto e7_fpu_exit;", lines[n.line])
        else:
            o = fpu_op(n.text)
            if o:
                new = rewrite(o[0], o[1], d)
                if new is not None:
                    m = OP_LINE.match(lines[n.line])
                    lines[n.line] = m.group(1) + new + (m.group(4) or "")
    for i in sorted(set(before) | set(after), reverse=True):
        ind = re.match(r"^(\t*)", lines[i]).group(1)
        if i in after:
            lines[i] = lines[i] + "\n" + ind + after[i]
        if i in before:
            lines[i] = ind + before[i] + "\n" + lines[i]
    hi = max(info.max, 0)
    decl = "\tconst uint16_t e7_fpu_t0 = fpu.status.top;"
    if hi:
        decl += " double " + ", ".join("e7_f%d" % k for k in range(1, hi + 1)) + ";"
    lines[f.start + 1] = "{\n" + decl
    lines[f.end] = "e7_fpu_exit:\n\t" + sync_store(delta) + "\n}"
