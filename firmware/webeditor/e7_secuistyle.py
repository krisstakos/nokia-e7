"""Create an RM-626 ROFS editor project with the restyled lock-code screen.

ROFS1 changes, nothing else:
  sys/bin/SecUi.dll      patched (firmware/lockscreen/patch_secui.py) to call secuistyle.dll
  sys/bin/secuistyle.dll new (firmware/lockscreen, build.sh)

usage: python3 e7_secuistyle.py <new_project> [path/to/secuistyle.dll]
"""
import argparse
import hashlib
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

import server

REPO = Path(__file__).resolve().parents[2]
# reborn-mod-12-09 output as built 2026-12-12 22:33 (ROFS3 mods, HID disabled)
SOURCE = '10713e7e4231d9e8d5b29863c9189ab797f6b04dd5cb69e5006b34ec5d129746'
SECUI_MD5 = '8ead96e3130142a843051ce4420624d2'     # stock 111.040.1511 SecUi.dll (compressed)


def build(name, style_dll):
    style_dll = Path(style_dll).resolve()
    if style_dll.read_bytes()[16:20] != b'EPOC':
        raise ValueError('not an E32 image: %s' % style_dll)
    source, = (Path(server.WS)/'reborn-mod-12-09/out').glob('*.zip')
    if sha256(source.read_bytes()).hexdigest() != SOURCE:
        raise ValueError('Expected the verified reborn-mod-12-09 build')
    project = server.Project(name, must=False)
    Path(project.d).mkdir(exist_ok=False)
    copy = Path(project.d)/'input.zip'
    shutil.copyfile(source, copy)
    server.create_project(project, str(copy), source.name, 'Restyled lock-code screen from ' + source.name)
    part = project.part('rofs1')
    m = part.man()

    # SecUi.dll: decompress the project's own copy, patch it
    d, f = server.locate(m, ['sys', 'bin', 'SecUi.dll'])
    stock = Path(part.disk(server.store_of(d, f)))
    if hashlib.md5(stock.read_bytes()).hexdigest() != SECUI_MD5:
        raise ValueError('unexpected SecUi.dll in ROFS1')
    tmp = Path(project.d)/'secui'
    tmp.mkdir()
    subprocess.run([sys.executable, str(REPO/'firmware/tools/e32decomp.py'), str(stock), str(tmp/'dec.dll')], check=True)
    subprocess.run([sys.executable, str(REPO/'firmware/lockscreen/patch_secui.py'), str(tmp/'dec.dll'), str(tmp/'SecUi.dll')], check=True)

    # byte-pair compressed, like the rest of ROFS1 (it has about 36 KB to spare)
    bp = str(REPO/'firmware/lockscreen/e32bytepair.py')
    subprocess.run([sys.executable, bp, str(tmp/'SecUi.dll'), str(tmp/'SecUi.bp.dll')], check=True)
    subprocess.run([sys.executable, bp, str(style_dll), str(tmp/'secuistyle.bp.dll')], check=True)
    server.op_put(part, m, ['sys', 'bin', 'SecUi.dll'], lambda dst: shutil.copyfile(tmp/'SecUi.bp.dll', dst))
    server.op_put(part, m, ['sys', 'bin', 'secuistyle.dll'], lambda dst: shutil.copyfile(tmp/'secuistyle.bp.dll', dst))
    part.save_man(m)

    result = server.build_project(project, {})
    if not result['ok'] or [(p['id'], p['changes']) for p in result['parts']
                            if p['rebuilt']] != [('rofs1', 2)]:
        raise ValueError(result)
    output = Path(project.out)/result['output']['name']
    with zipfile.ZipFile(source) as before, zipfile.ZipFile(output) as after:
        changed = {n for n in before.namelist() if before.read(n) != after.read(n)}
        if changed != {part.info['fpsx'], project.meta['vpl']}:
            raise ValueError(changed)
    print('Changed archive members:', sorted(changed))
    print('Experimental. Tested in EKA2L1 only, not on hardware.')
    print(sha256(output.read_bytes()).hexdigest(), output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('new_project')
    parser.add_argument('dll', nargs='?', default=str(REPO/'build/secuistyle/secuistyle.dll'))
    a = parser.parse_args()
    build(a.new_project, a.dll)
