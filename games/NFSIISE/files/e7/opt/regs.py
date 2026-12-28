"""
regs.py -- the "regs" pass of optimize.py: the emulated x86 registers in function locals.

eax..edi live in the Game object, and the game writes its memory through plain pointers, so the
compiler has to assume every store may change a register and reloads them all the time (on ARM
each access is a load or store relative to `this`). This pass gives every function local copies
that shadow the members (same names, so the code is unchanged):

    union { int32_t eax; int16_t ax; struct { int8_t al; int8_t ah; }; }; eax = CPU::eax;

The members are made exact again wherever other code can see them:
  - before a call into translated code the locals the callee may use (transitively) are stored,
    after it they are reloaded;
  - indirect calls and native code that gets `this` (it can call back into the game) store and
    reload everything;
  - every exit stores everything the function uses (a value only read is stored unchanged).
Other threads (audio, the timer, CreateThread) have Game objects of their own.

The member helpers that use registers without naming them (push32 uses esp, movsd uses esi and
edi, ...) are rewritten into free functions that get them passed, so that they see the locals.
The pass runs after "flags" and works on lines: it needs no control flow.
"""
import re

FUNC_RE = re.compile(r"^Fn\(void\) Game::(_[A-Za-z0-9_]+)\(\)$")
GCALL_RE = re.compile(r"\b(_[A-Za-z0-9_]+)\(\);")
ICALL_RE = re.compile(r"^(\t+)call\(")

REGS = ["eax", "ebx", "ecx", "edx", "esp", "ebp", "esi", "edi"]
SUB = {
    "eax": ["ax", "al", "ah"], "ebx": ["bx", "bl", "bh"], "ecx": ["cx", "cl", "ch"],
    "edx": ["dx", "dl", "dh"], "esp": ["sp"], "ebp": ["bp"], "esi": ["si"], "edi": ["di"],
}
TOKEN = {}
for r in REGS:
    TOKEN[r] = r
    for s in SUB[r]:
        TOKEN[s] = r
TOKEN_RE = re.compile(r"(?<![A-Za-z0-9_.>:])(%s)\b" % "|".join(sorted(TOKEN, key=len, reverse=True)))
ALL = frozenset(REGS)

HELPERS = r"""
/* e7: the register-using member helpers, with the registers passed in (regs pass) */
#define XI inline __attribute__((__always_inline__))
union E7Reg { int32_t r32; int16_t r16; struct { int8_t lo; int8_t hi; } r8; };
template<typename T> static XI void r_push32(int32_t &sp_, const T v) { static_assert(sizeof(T) == 4, ""); sp_ -= 4; *(int32_t *)sp_ = (int32_t)v; }
template<typename T> static XI void r_push16(int32_t &sp_, const T v) { static_assert(sizeof(T) == 2, ""); sp_ -= 4; *(int32_t *)sp_ = (uint16_t)v; }
template<typename T> static XI void r_pop32(int32_t &sp_, T &v) { static_assert(sizeof(T) == 4, ""); v = *(int32_t *)sp_; sp_ += 4; }
template<typename T> static XI void r_pop16(int32_t &sp_, T &v) { static_assert(sizeof(T) == 2, ""); v = *(int32_t *)sp_; sp_ += 4; }
template<typename T> static XI void r_movs(int32_t &si_, int32_t &di_) { typedef T __attribute__((aligned(1))) U; *(U *)di_ = *(U *)si_; si_ += sizeof(T); di_ += sizeof(T); }
static XI void r_stosb(int32_t &di_, const int8_t v) { *(int8_t *)di_ = v; di_ += 1; }
static XI void r_stosd(int32_t &di_, const int32_t v) { *(int32_t __attribute__((aligned(1))) *)di_ = v; di_ += 4; }
static XI void r_mul32(int32_t &a_, int32_t &d_, const uint32_t v) { const uint64_t r = (uint64_t)(uint32_t)a_ * (uint64_t)v; a_ = r; d_ = r >> 32; }
static XI void r_imul32(int32_t &a_, int32_t &d_, const int32_t v) { const uint64_t r = (int64_t)a_ * (int64_t)v; a_ = r; d_ = r >> 32; }
/* div/idiv divide edx:eax. Mostly edx is 0 (xor edx, edx) or eax's sign (cdq): then a 32-bit
   divide gives the same quotient and remainder (one __aeabi_(u)idivmod, against __udivmoddi4) */
static XI void r_div32(int32_t &a_, int32_t &d_, const uint32_t v) {
    if (__builtin_expect(d_ == 0, 1)) { const uint32_t n = (uint32_t)a_; a_ = n / v; d_ = n % v; return; }
    const uint64_t n = ((uint64_t)(uint32_t)d_ << 32) | (uint32_t)a_; a_ = n / v; d_ = n % v; }
static XI void r_idiv32(int32_t &a_, int32_t &d_, const int32_t v) {
    if (__builtin_expect(d_ == (a_ >> 31), 1) && (v != -1 || a_ != INT32_MIN)) { const int32_t n = a_; a_ = n / v; d_ = n % v; return; }
    const int64_t n = ((uint64_t)(uint32_t)d_ << 32) | (uint32_t)a_; a_ = n / v; d_ = n % v; }
#undef XI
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


def call_args(line, name):
    """the argument text of the first `name(...)` call in line, and its span"""
    m = re.search(r"\b%s\(" % name, line)
    if not m:
        return None
    i = m.end()
    depth = 1
    j = i
    while depth:
        if line[j] == "(":
            depth += 1
        elif line[j] == ")":
            depth -= 1
        j += 1
    return line[i:j - 1], m.start(), j


def rewrite_helpers(line, fail):
    """member helpers with implicit registers -> explicit ones"""
    for name in ("push32", "push16", "pop32", "pop16"):
        while True:
            a = call_args(line, name)
            if not a:
                break
            args, s, e = a
            line = line[:s] + "r_%s(esp, %s)" % (name, args) + line[e:]
    rep = {
        "pusha();": "{ const int32_t e7_t = esp; r_push32(esp, eax); r_push32(esp, ecx); r_push32(esp, edx); "
                    "r_push32(esp, ebx); r_push32(esp, e7_t); r_push32(esp, ebp); r_push32(esp, esi); r_push32(esp, edi); }",
        "popa();": "{ int32_t e7_t; r_pop32(esp, edi); r_pop32(esp, esi); r_pop32(esp, ebp); r_pop32(esp, e7_t); "
                   "r_pop32(esp, ebx); r_pop32(esp, edx); r_pop32(esp, ecx); r_pop32(esp, eax); esp = e7_t; }",
        "leave();": "esp = ebp; r_pop32(esp, ebp);",
        "movsb();": "r_movs<int8_t>(esi, edi);",
        "movsw();": "r_movs<int16_t>(esi, edi);",
        "movsd();": "r_movs<int32_t>(esi, edi);",
        "stosb();": "r_stosb(edi, al);",
        "stosd();": "r_stosd(edi, eax);",
        "cpuid();": ";",
    }
    for k, v in rep.items():
        line = line.replace(k, v)
    for name in ("mul32", "imul32", "div32", "idiv32"):
        a = call_args(line, name)
        if a and len(split_args(a[0])) == 1:
            args, s, e = a
            line = line[:s] + "r_%s(eax, edx, %s)" % (name, args) + line[e:]
    a = call_args(line, "div8")
    if a:
        args, s, e = a
        line = line[:s] + ("{ const uint16_t e7_a = (uint16_t)ax; const uint8_t e7_v = (%s); "
                           "al = e7_a / e7_v; ah = e7_a %% e7_v; }" % args) + line[e:].lstrip(";")
    if re.search(r"\b(getEdxEax|pushf|popf|sahf|lahf|scasb|cmpsb|stosw|lodsb|lodsd|xchg)\(", line):
        fail("regs: helper left in " + line.strip())
    return line


def regs_in(text):
    text = text.split("//")[0]
    return {TOKEN[m.group(1)] for m in TOKEN_RE.finditer(text)}


def decl(r, subs_used):
    if not subs_used:
        return "int32_t %s = CPU::%s;" % (r, r)
    s = SUB[r]
    d = "E7Reg e7_%s; e7_%s.r32 = CPU::%s; int32_t &%s = e7_%s.r32; int16_t &%s = e7_%s.r16;" % (
        r, r, r, r, r, s[0], r)
    if len(s) == 3:
        d += " int8_t &%s = e7_%s.r8.lo; int8_t &%s = e7_%s.r8.hi;" % (s[1], r, s[2], r)
    return d


def store(rs):
    return "".join("CPU::%s = %s; " % (r, r) for r in REGS if r in rs)


def load(rs):
    return "".join("%s = CPU::%s; " % (r, r) for r in REGS if r in rs)


def rewrite_line(l, u, st_all, ld_all, touch):
    code, sep, comment = l.partition("//")
    m = ICALL_RE.match(l)
    if m:
        args, s, e = call_args(l, "call")
        assert l[e] == ";", l
        return "%s{ const auto e7_t = %s; esp -= 4; %s((void(*)(void *))e7_t)(this); %sesp += 4; }%s" % (
            m.group(1), args, store(u | {"esp"}), load(u | {"esp"}), l[e + 1:])
    tail = re.search(r"\b(_[A-Za-z0-9_]+)\(\); return;", code)
    if tail:
        return code[:tail.start()] + st_all + code[tail.start():] + sep + comment
    if "this" in code:
        # native code that can call back into the game: everything synced; the result it
        # returns in eax is assigned after the reload
        m = re.match(r"^(\t+)(eax = )?(.*)$", code)
        if m.group(2):
            return "%s%s{ const int32_t e7_r = %s %seax = e7_r; }%s" % (
                m.group(1), st_all, m.group(3).strip(), load(u - {"eax"}), sep + comment)
        return m.group(1) + st_all + m.group(3) + " " + ld_all + sep + comment

    def call_sync(mc):
        t = touch.get(mc.group(1), ALL) & u
        return store(t) + mc.group(0) + " " + load(t)
    code = GCALL_RE.sub(call_sync, code)
    code = re.sub(r"\breturn;", "{ %sreturn; }" % st_all, code)
    return code + sep + comment


def pass_regs(src, fail):
    lines = src.split("\n")
    funcs = []
    i = 0
    while i < len(lines):
        m = FUNC_RE.match(lines[i])
        if m and lines[i + 1] == "{":
            j = i + 2
            while lines[j] != "}":
                j += 1
            funcs.append((m.group(1), i, j))
            i = j
        i += 1
    names = {f[0] for f in funcs}
    # 1. helpers made explicit; registers each function names; its callees
    used, callees, opaque = {}, {}, {}
    for name, s, e in funcs:
        u, cs, op = set(), set(), False
        for k in range(s + 2, e):
            l = rewrite_helpers(lines[k], fail)
            lines[k] = l
            code = l.split("//")[0]
            u |= regs_in(code)
            for c in GCALL_RE.findall(code):
                if c in names:
                    cs.add(c)
                else:
                    op = True       # a Game member that isn't translated code: assume anything
            if ICALL_RE.match(l) or "this" in code:
                op = True
        used[name], callees[name], opaque[name] = u, cs, op
    # 2. registers each function may touch, with everything it calls
    touch = {n: (set(ALL) if opaque[n] else set(used[n])) for n in names}
    changed = True
    while changed:
        changed = False
        for n in names:
            t = touch[n]
            before = len(t)
            for c in callees[n]:
                t |= touch[c]
            if len(t) != before:
                changed = True
    # 3. rewrite
    import os
    rng = os.environ.get("E7_REGS_RANGE")      # "a:b": only functions a..b-1 (bisecting)
    lo, hi = map(int, rng.split(":")) if rng else (0, len(funcs))
    for idx, (name, s, e) in enumerate(funcs):
        u = used[name]
        if not u or not lo <= idx < hi:
            continue
        subs = set()
        for k in range(s + 2, e):
            for m in TOKEN_RE.finditer(lines[k].split("//")[0]):
                if m.group(1) != TOKEN[m.group(1)]:
                    subs.add(TOKEN[m.group(1)])
        st_all = store(u)
        ld_all = load(u)
        for k in range(s + 2, e):
            lines[k] = "\n".join(rewrite_line(l, u, st_all, ld_all, touch) for l in lines[k].split("\n"))
        assert lines[s + 1].startswith("{") and lines[e].endswith("}")
        lines[s + 1] = "{\n\t" + " ".join(decl(r, r in subs) for r in REGS if r in u) + lines[s + 1][1:]
        lines[e] = lines[e][:-1] + "\t" + st_all + "\n}"
    out = "\n".join(lines)
    out = out.replace("\nstruct Game : public Application\n", HELPERS + "\nstruct Game : public Application\n", 1)
    print("optimize.py: regs: %d functions, %d opaque" % (
        sum(1 for f in funcs if used[f[0]]), sum(1 for n in names if opaque[n])))
    return out
