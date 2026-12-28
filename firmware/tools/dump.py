import sys
import os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fpsx import blocks
src, out = sys.argv[1], sys.argv[2]
seen=set()
with open(out,'wb') as o:
    for t,p,addr,d,name in blocks(src):
        if t==0x5d:
            if name not in seen: print('cert %-12s addr=%08x' % (name.decode(),addr)); seen.add(name)
            continue
        o.seek(addr); o.write(d)
