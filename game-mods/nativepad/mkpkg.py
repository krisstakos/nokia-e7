#!/usr/bin/env python3
"""mkpkg.py UNPACKED_DIR(files.json, x/) OUT_DIR NAME UID VERSION(a,b,c) EXE DLL [SAVE_DIR]
Collect a game's own files, the patched exe, the pad DLL and the user's save into OUT_DIR with a game.pkg for pack.sh."""
import json, os, shutil, sys
src, out, name, uid, ver, exe, dll = sys.argv[1:8]; save = sys.argv[8] if len(sys.argv) > 8 else None
os.makedirs(out + '/f', exist_ok=True)
L = ['&EN', '#{"%s"},(%s),%s' % (name, uid, ver), '%{"Personal mod"}', ':"Personal mod"', '[0x20022E6D], 0, 0, 0, {"Series60ProductID"}']
priv = None; got = False
for f, n, op in json.load(open(src + '/files.json')):
    b = os.path.basename(f); t = out + '/f/' + b
    if n.lower().endswith('.exe'): shutil.copy(exe, t); got = True
    else:
        if os.path.exists(t): os.remove(t)
        shutil.copy(f, t)
    if n.lower().startswith('!:\\private\\' + uid[2:].lower()): priv = '!:\\private\\' + uid[2:]
    L.append('"f/%s"-"%s"' % (b, n))
assert got and priv
shutil.copy(dll, out + '/f/'); d = os.path.basename(dll); L.append('"f/%s"-"!:\\sys\\bin\\%s"' % (d, d))
for s in sorted(os.listdir(save)) if save else []:
    shutil.copy(save + '/' + s, out + '/f/save_' + s); L.append('"f/save_%s"-"%s\\%s"' % (s, priv, s))
open(out + '/game.pkg', 'w').write('\n'.join(L) + '\n')
