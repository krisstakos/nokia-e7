#!/usr/bin/env python3
"""pixdiff.py build/sm64pix: per demo, how far the two renderers' pictures are apart."""
import sys, glob, os
import numpy as np
d = sys.argv[1]
for a in sorted(glob.glob(d + "/d*-r0.raw")):
    b = a.replace("-r0", "-r1")
    x, y = (np.fromfile(f, np.uint8).reshape(-1, 360, 640, 3)[:, ::-1].astype(int) for f in (a, b))
    info = [l.split() for l in open(a.replace(".raw", ".txt")) if l[0].isdigit()]
    n = min(len(x), len(y))
    e = np.abs(x[:n] - y[:n]).max(-1)
    far = (e > 16).mean((1, 2)) * 100
    print("%s: %d/%d pictures, levels %s, mean diff %.3f, pixels off by >16: mean %.3f%%, worst %.3f%% (frame %s)" % (
        os.path.basename(a)[:2], len(x), len(y), sorted({i[1] for i in info}), e.mean(), far.mean(), far.max(), info[int(far.argmax())][0]))
    k = int(far.argmax())
    from PIL import Image
    Image.fromarray(np.concatenate([x[k], y[k], np.minimum(e[k][..., None].repeat(3, -1) * 4, 255)], 1).astype(np.uint8)).save(a.replace("-r0.raw", ".png"))
