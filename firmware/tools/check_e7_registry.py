"""Read-only E7 dump comparison and in-memory ECom catalog experiment."""
from hashlib import sha256
from pathlib import Path
import struct
import sys

from check_e7_hid import IMAGE, DIGEST, blocks, bp_page

FILES = IMAGE.parents[2] / 'parts/rofs1/rofs/files'
CATALOG = FILES / 'Private/10009d8f/ecom-0-0.spi'
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'webeditor'))
from e7hid import HID, records, INTERFACE


def compare(folder):
    if sha256(IMAGE.read_bytes()).hexdigest() != DIGEST:
        raise ValueError('Different core firmware')
    core = b''.join(data for kind, _, addr, data, _ in blocks(IMAGE)
                    if kind == 0x54 and 0x13a0400 <= addr < 0x2b80400)
    def page(i):
        p, size, flags = struct.unpack_from('<IHH', core, 0x3980 + i*8)
        raw = core[3072+p:3072+p+size]
        decoded = bp_page(raw) if flags == 257 else raw
        if len(decoded) != 4096:
            raise ValueError('Bad ROM page')
        return decoded

    files = {'btengsrv.exe': (FILES/'sys/bin/btengsrv.exe').read_bytes(),
             '10204dac.txt': (FILES/'Private/10202BE9/10204dac.txt').read_bytes(),
             CATALOG.name: CATALOG.read_bytes()}
    for name in ('btfeatures.dll', 'bthidengplugin.dll', 'bthidserver.exe',
                 'btmanclient.dll', 'generichid.dll', 'bthidclient.dll'):
        pos = core.lower().index(name.encode('utf-16le'))
        size, addr = struct.unpack_from('<II', core, pos-10)
        index, offset = divmod(addr-0x80000000, 4096)
        pages = (offset+size+4095)//4096
        files[name] = b''.join(page(i) for i in range(index,index+pages))[offset:offset+size]
    mismatch = False
    for name, expected in files.items():
        path = folder / name
        if not path.is_file():
            print(name, 'not supplied')
            continue
        same = path.read_bytes() == expected
        print(name, 'identical' if same else 'DIFFERENT')
        mismatch |= not same
    if mismatch:
        raise ValueError('Phone and project differ')


def experiment():
    data = CATALOG.read_bytes()
    entries = records(data)
    targets = [raw for name, raw in entries if name == HID]
    signature = struct.pack('<IHIHI', 0x2001e308, 1, 0x2000277b, 1, 0x2001e309)
    if len(targets) != 1 or signature not in targets[0] or data.count(signature) != 1:
        raise ValueError('Unexpected HID registration')
    kept = [(name, raw) for name, raw in entries if name != HID]
    simulated = data[:32] + b''.join(raw for _, raw in kept)
    if records(simulated) != kept or signature in simulated:
        raise ValueError('Catalog round trip failed')
    print('Manager interface entries:', [name for name, raw in entries if INTERFACE in raw])
    print(f'In memory only: {len(entries)} entries, {len(targets[0])} HID bytes, '
          f'{len(kept)} other records unchanged. Runtime loading untested.')


if __name__ == '__main__':
    if len(sys.argv) > 1:
        compare(Path(sys.argv[1]))
    experiment()
