import sys, struct
def blocks(path):
    b = open(path,'rb').read()
    assert b[0]==0xb2
    p = 5+struct.unpack('>I', b[1:5])[0]
    while p < len(b):
        t = b[p]
        if t == 0xff: p+=1; continue
        if t == 0x54: d = p+19
        elif t == 0x5d: d = p+50
        else: raise Exception('unknown type %02x at %x' % (t,p))
        ln, addr = struct.unpack('>II', b[d-9:d-1])
        name = b''
        if t == 0x5d:
            h = b[p+3:d-9]; name = h[21:].lstrip(b"\xff").split(b'\0')[0]
        yield t, p, addr, b[d:d+ln], name
        p = d+ln
if __name__ == '__main__':
    from collections import Counter
    for f in sys.argv[1:]:
        print('==', f)
        cert = Counter(); data=[]
        for t,p,addr,d,name in blocks(f):
            if t==0x5d: cert[name]+=1
            else: data.append((addr,len(d)))
        print(' cert blocks:', dict(cert))
        data.sort()
        # merge contiguous ranges
        rng=[]
        for a,l in data:
            if rng and rng[-1][1]==a: rng[-1][1]=a+l
            else: rng.append([a,a+l])
        for a,e in rng: print('  data %08x-%08x (%d KB)' % (a,e,(e-a)//1024))
