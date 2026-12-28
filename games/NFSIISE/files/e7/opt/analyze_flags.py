#!/usr/bin/env python3
"""report where emulated x86 flags cross function boundaries (entry / after calls)"""
import sys
from collections import Counter
from cfg import find_functions, build_cfg, liveness, live_out, Unknown

lines = open(sys.argv[1]).read().split("\n")
funcs = find_functions(lines)
bad = []
entry_live = {}
after_call = []
for f in funcs:
    try:
        build_cfg(f, lines)
    except Unknown as e:
        bad.append((f.name, str(e)))
        continue
    li = liveness(f, set())
    if li[id(f.entry)]:
        entry_live[f.name] = li[id(f.entry)]
    for n in f.nodes:
        if n.kind in ("call", "icall"):
            lo = live_out(f, li, n, set())
            if lo:
                after_call.append((f.name, n.line + 1, n.text, sorted(lo)))
print("functions:", len(funcs), "unparsed:", len(bad))
for b in bad[:20]:
    print("  unparsed", b)
print("flags live at entry:", len(entry_live))
for k, v in list(entry_live.items())[:30]:
    print("  ", k, sorted(v))
print("flags live after a call:", len(after_call))
for a in after_call[:30]:
    print("  ", a)
