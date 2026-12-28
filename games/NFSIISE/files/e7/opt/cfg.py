"""
cfg.py -- a parser for the function bodies of the machine translation (src/Cpp/NFS2SE.cpp)
into statement-level control-flow graphs, plus a per-flag liveness analysis of the emulated
x86 flags. The translator emits a small, regular vocabulary, so this matches it line by line
and refuses (raises) on anything it does not understand.
"""
import re

FUNC_RE = re.compile(r"^Fn\(void\) Game::(_[A-Za-z0-9_]+)\(\)$")
LABEL_RE = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*):$")
GOTO_RE = re.compile(r"^goto ([A-Za-z_][A-Za-z0-9_]*);$")
CGOTO_RE = re.compile(r"^goto \*[A-Za-z0-9_]+\[[^\]]+\];$")
IF_RE = re.compile(r"^if \((.*)\)(?: //.*)?$")
WHILE_RE = re.compile(r"^while \(ecx\) //(rep|repe|repne)$")
CALL_RE = re.compile(r"^(?:esp -= 4; )?(_[A-Za-z0-9_]+)\(\);(?: esp \+= 4;)?(?: //call)?$")
TAILCALL_RE = re.compile(r"^(_[A-Za-z0-9_]+)\(\); return; //jmp$")
ICALL_RE = re.compile(r"^call\(.*\);$")
RET_RE = re.compile(r"^(?:esp \+= (?:0x[0-9A-F]+|[0-9]+); )?return;$")   # ret, ret N
OP_RE = re.compile(r"^([a-z_][a-z0-9_]*)\(")

CF, PF, AF, ZF, SF, OF = "cf", "pf", "af", "zf", "sf", "of"
F4 = frozenset([CF, ZF, SF, OF])
F6 = frozenset([CF, PF, AF, ZF, SF, OF])
E = frozenset()

# helper -> (flags read, flags always written, flags maybe written)
OPS = {
    "add": (E, F4, E), "sub": (E, F4, E), "cmp": (E, F4, E),
    "and_": (E, F4, E), "or_": (E, F4, E), "xor_": (E, F4, E), "test": (E, F4, E),
    "adc": (frozenset([CF]), F4, E), "sbb": (frozenset([CF]), F4, E),
    "inc": (E, frozenset([ZF, SF, OF]), E), "dec": (E, frozenset([ZF, SF, OF]), E),
    "shr": (E, frozenset([CF, ZF, SF]), frozenset([OF])),
    "sar": (E, frozenset([CF, ZF, SF]), frozenset([OF])),
    "shl": (E, frozenset([CF, ZF, SF]), frozenset([OF])),
    "bsr": (E, frozenset([ZF]), E),
    "scasb": (E, frozenset([ZF, SF]), E),
    "cmpsb": (E, F4, E),
    "setnbe": (frozenset([CF, ZF]), E, E),
    "sahf": (E, frozenset([CF, PF, AF, ZF, SF]), E),
    "lahf": (frozenset([CF, PF, AF, ZF, SF]), E, E),
    "pushf": (F6, E, E),
    "popf": (E, F6, E),
}
CONDS = {
    "ja": {CF, ZF}, "jb": {CF}, "jbe": {CF, ZF}, "jg": {ZF, SF, OF}, "jge": {SF, OF},
    "jl": {SF, OF}, "jle": {ZF, SF, OF}, "jnb": {CF}, "jns": {SF}, "jnz": {ZF}, "js": {SF},
    "jz": {ZF},
}
# helpers with no effect on the CPU flags (checked: they don't touch `flags`)
NEUTRAL = set("""to32i to16i to8i to64i to32f to64f push32 pop32 push16 pop16 pusha popa leave
movsb movsw movsd stosb stosd imul32 imul16 mul32 idiv32 div32 div8 neg rol ror shrd swap cpuid
finit fnstsw fstcw fldcw fldz fld1 fchs frndint fcompp fild fld fld_st fistp fstp fstp_st fst
fst_st fsqrt fcos fptan fxch_st fcomp fadd fadd_st faddp_st fsub fsub_st fsubp_st fsubr fsubrp_st
fmul fmul_st fmulp_st fdiv fdiv_st fdivp_st fdivr fdivrp_st nfs_idle e7_ff_jolt""".split())


class Unknown(Exception):
    pass


class Node:
    __slots__ = ("kind", "use", "defs", "succ", "line", "text", "callee")

    def __init__(self, kind, line, text, use=E, defs=E, callee=None):
        self.kind = kind          # stmt, cond, call, icall, tail, exit, nop
        self.use = frozenset(use)
        self.defs = frozenset(defs)
        self.succ = []
        self.line = line
        self.text = text
        self.callee = callee


class Func:
    def __init__(self, name, start, end):
        self.name = name
        self.start = start        # index of the "Fn(void) Game::..." line
        self.end = end            # index of the closing "}" line
        self.nodes = []
        self.entry = None


def find_functions(lines):
    funcs = []
    i = 0
    n = len(lines)
    while i < n:
        m = FUNC_RE.match(lines[i])
        if m and i + 1 < n and lines[i + 1] == "{":
            j = i + 2
            while lines[j] != "}":
                j += 1
            funcs.append(Func(m.group(1), i, j))
            i = j
        i += 1
    return funcs


def cond_use(expr):
    expr = expr.strip()
    m = re.match(r"^!?(j[a-z]+)\(\)$", expr)
    if m:
        if m.group(1) not in CONDS:
            raise Unknown("condition " + expr)
        return CONDS[m.group(1)]
    m = re.match(r"^!?flags\.(zf|cf|sf|of)$", expr)
    if m:
        return {m.group(1)}
    if "flags" in expr or re.search(r"\bj[a-z]+\(", expr):
        raise Unknown("condition " + expr)
    return set()


def stmt_effect(text):
    """(kind, use, defs, callee) for a simple statement"""
    m = TAILCALL_RE.match(text)
    if m:
        return "tail", E, E, m.group(1)
    m = CALL_RE.match(text)
    if m:
        return "call", E, E, m.group(1)
    if ICALL_RE.match(text):
        return "icall", E, E, None
    if RET_RE.match(text):
        return "exit", E, E, None
    if "flags" in text:
        raise Unknown("flags in " + text)
    m = OP_RE.match(text)
    if m and m.group(1) in OPS:
        use, defs, maybe = OPS[m.group(1)]
        return "stmt", use, defs, None
    if m and m.group(1) not in NEUTRAL and not m.group(1).endswith("_wrap") \
            and not m.group(1).startswith("_"):
        raise Unknown("helper " + m.group(1))
    return "stmt", E, E, None


def build_cfg(func, lines):
    """statement nodes with successors; labels resolved; raises Unknown"""
    body = []                       # (lineidx, stripped)
    i = func.start + 2
    while i < func.end:
        s = lines[i].strip()
        if s.startswith("static const void *const") and s.endswith("{"):
            while lines[i].strip() != "};":
                i += 1
            i += 1
            continue
        if s == "" or s.startswith("//") or s.startswith("#"):
            i += 1
            continue
        body.append((i, s))
        i += 1

    nodes = []
    labels = {}
    pending = []                    # (node, label) gotos to resolve
    fallthrough = []                # nodes whose next statement is the following node
    loop_stack = []                 # ("loop"|"if", head node, [break nodes])

    def add(node, falls=True):
        for f in fallthrough:
            f.succ.append(node)
        fallthrough.clear()
        nodes.append(node)
        if falls:
            fallthrough.append(node)
        return node

    k = 0
    while k < len(body):
        li, s = body[k]
        m = LABEL_RE.match(s)
        if m:
            n = add(Node("nop", li, s))
            labels[m.group(1)] = n
            k += 1
            continue
        m = GOTO_RE.match(s)
        if m:
            n = add(Node("nop", li, s), falls=False)
            pending.append((n, m.group(1)))
            k += 1
            continue
        if CGOTO_RE.match(s):
            n = add(Node("nop", li, s), falls=False)
            pending.append((n, "*"))
            k += 1
            continue
        m = IF_RE.match(s)
        if m:
            use = cond_use(m.group(1))
            li2, s2 = body[k + 1]
            n = add(Node("cond", li, s, use=use))
            m2 = GOTO_RE.match(s2)
            if m2:
                pending.append((n, m2.group(1)))
            elif s2 == "break;":
                if not loop_stack:
                    raise Unknown("break outside loop")
                loops = [b for b in loop_stack if b[0] == "loop"]
                if not loops:
                    raise Unknown("break outside loop")
                loops[-1][2].append(n)
            elif s2 == "return;":
                ex = Node("exit", li2, s2)
                nodes.append(ex)
                n.succ.append(ex)
            elif s2 == "{":
                # if (cond) { ... } -- the block falls into what follows it
                loop_stack.append(("if", n, []))
                k += 2
                continue
            else:
                raise Unknown("if body " + s2)
            k += 2
            continue
        m = WHILE_RE.match(s)
        if m:
            if body[k + 1][1] != "{":
                raise Unknown("while without block")
            head = add(Node("cond", li, s))
            loop_stack.append(("loop", head, []))
            k += 2
            continue
        if s == "{":
            raise Unknown("bare block at %d" % li)
        if s == "}":
            if not loop_stack:
                raise Unknown("unbalanced } at %d" % li)
            typ, head, breaks = loop_stack.pop()
            if typ == "loop":
                for f in fallthrough:
                    f.succ.append(head)      # back edge
                fallthrough.clear()
                fallthrough.append(head)     # loop condition false
                fallthrough.extend(breaks)
            else:
                # the cond node's first successor is the block (added by fallthrough)
                fallthrough.append(head)     # condition false: skip the block
            k += 1
            continue
        kind, use, defs, callee = stmt_effect(s)
        if kind in ("exit", "tail"):
            n = add(Node(kind, li, s, callee=callee), falls=False)
        else:
            n = add(Node(kind, li, s, use=use, defs=defs, callee=callee))
        k += 1
    # falling off the end of the function
    end = Node("exit", func.end, "}")
    for f in fallthrough:
        f.succ.append(end)
    nodes.append(end)
    for n, lab in pending:
        if lab == "*":
            n.succ.extend(labels.values())
        else:
            if lab not in labels:
                raise Unknown("label " + lab)
            n.succ.append(labels[lab])
    func.nodes = nodes
    func.entry = nodes[0]
    return func


def liveness(func, exit_live, after_call_live=None):
    """per-node live-in flag sets. exit_live: flags live after the function returns
    (also at tail calls); after_call_live(callee) -> flags the callee may produce that
    are used later is what we want to find, so calls are treated as neutral here."""
    live_in = {id(n): set() for n in func.nodes}
    changed = True
    order = list(reversed(func.nodes))
    while changed:
        changed = False
        for n in order:
            out = set()
            if n.kind in ("exit", "tail"):
                out = set(exit_live)
            for s in n.succ:
                out |= live_in[id(s)]
            new = (out - n.defs) | n.use
            if new != live_in[id(n)]:
                live_in[id(n)] = new
                changed = True
    return live_in


def live_out(func, live_in, n, exit_live):
    out = set(exit_live) if n.kind in ("exit", "tail") else set()
    for s in n.succ:
        out |= live_in[id(s)]
    return out
