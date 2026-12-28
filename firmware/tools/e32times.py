import sys, os, struct, datetime
root = sys.argv[1]
EPOCH = datetime.datetime(1,1,1)  # Symbian TTime: microseconds since 0AD
rows=[]
for dp,dn,fn in os.walk(root):
    for n in fn:
        p=os.path.join(dp,n); h=open(p,'rb').read(0x40)
        if len(h)<0x30 or h[16:20]!=b'EPOC': continue
        u1,u2,u3 = struct.unpack_from('<III',h,0)
        comp = struct.unpack_from('<I',h,0x1c)[0]
        tv = h[0x20:0x24]
        t = struct.unpack_from('<Q',h,0x24)[0]
        try: ts = EPOCH+datetime.timedelta(microseconds=t)-datetime.timedelta(days=366)
        except Exception: ts=None
        rows.append((ts, os.path.relpath(p,root), u3, '%d.%02d.%d'%(tv[0],tv[1],struct.unpack('<H',tv[2:])[0])))
rows.sort(key=lambda r:(r[0] or datetime.datetime.min))
from collections import Counter
print('years:', sorted(Counter(r[0].year if r[0] else 0 for r in rows).items()))
for r in rows:
    if r[0] is None or r[0].year>=2013 or r[3]!="2.04.0": print(r[0], '%08x'%r[2], r[3], r[1])
