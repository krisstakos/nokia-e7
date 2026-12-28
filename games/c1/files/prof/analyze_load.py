#!/usr/bin/env python3
"""
Split each level load (markers 5..15, build with LOADMARKS=1 in prof/run.sh) into phases and
estimate their CPU time on the E7 (high cost model from analyze.py).

  python3 sources/c1/prof/analyze_load.py build/c1prof
"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze as A

NAMES = {5:'ld0 start',6:'ld1 killed',7:'ld2 NSInit done',8:'ld3 objects created',9:'ld4 first spawn',
         10:'ns0 index read',11:'ns1 loading screen',12:'ns2 subsys+pages',13:'ns3 tex/audio pages',
         14:'tex0',15:'tex1',1:'gl begin'}

def ms_hi(d): return A.ms(A.cycles(d, 1))

def main(d):
    rows = A.load(os.path.join(d, 'insn.csv'))
    i, n, k = 0, len(rows), 0
    while i < n:
        if rows[i][0] != 5:
            i += 1; continue
        j = i
        while j < n and rows[j][0] != 1: j += 1
        blk = rows[i:j+1]
        k += 1
        # texture conversion inside the block: tex0 -> tex1 pairs
        tex_c = {c: 0 for c in rows[0][1]}; tex_n = 0
        last = {}
        for idx, (mid, c) in enumerate(blk):
            if mid == 14: last = c
            elif mid == 15 and last:
                for key in c: tex_c[key] += c[key] - last[key]
                tex_n += 1; last = {}
        marks = {mid: c for mid, c in blk if mid in (5,6,7,8,9,10,11,12,13,1)}
        seq = [(5,6,'tear down (NSKill)'), (6,10,'read index file'), (10,11,'loading screen'),
               (11,12,'subsystem init + page read'), (12,13,'texture/audio page setup'),
               (13,7,'second init pass'), (7,8,'create objects'), (8,9,'first spawn')]
        total = A.diff(marks[5], marks[1]) if 5 in marks and 1 in marks else None
        print("=== load %d: %d texture conversions, total %.1f ms" % (k, tex_n, ms_hi(total) if total else 0))
        for a, b, name in seq:
            if a in marks and b in marks:
                dd = A.diff(marks[a], marks[b])
                print("   %-30s %7.1f ms  (%6.2f Minsn)" % (name, ms_hi(dd), dd['insn']/1e6))
        if 9 in marks and 1 in marks:
            rest = A.diff(marks[9], marks[1])
            rest = {key: rest[key] - tex_c[key] for key in rest}
            print("   %-30s %7.1f ms  (%6.2f Minsn)" % ("rest of frame (logic, transform)", ms_hi(rest), rest['insn']/1e6))
            print("   %-30s %7.1f ms  (%6.2f Minsn)" % ("texture conversion", ms_hi(tex_c), tex_c['insn']/1e6))
        i = j + 1

if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else 'build/c1prof')
