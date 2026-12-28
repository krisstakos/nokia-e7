"""Read-only cross-check of the RM-626 HID driver and Bluetooth dispatch paths."""
from functools import lru_cache
from hashlib import sha256
from pathlib import Path
import re
import struct
import sys

from e32decomp import bp_page, decompress
from fpsx import blocks

ROOT = Path(__file__).resolve().parents[2]
IMAGE = ROOT / 'firmware/workspace/reborn-mod-12-09/src/RM-626/RM-626_111.040.1511_79u_prd.core.fpsx'
DIGEST = '432c6a0eb64e6e4042942f0c371656c945add10b4261e67adb3ca6d7f7e09091'


def verify(path):
    if sha256(path.read_bytes()).hexdigest() != DIGEST:
        raise ValueError('Different firmware. Recheck the offsets before using this trace.')
    core = b''.join(data for kind, _, addr, data, _ in blocks(path)
                    if kind == 0x54 and 0x13a0400 <= addr < 0x2b80400)

    @lru_cache(None)
    def page(index):
        pos, size = struct.unpack_from('<IH', core, 0x3980 + index * 8)
        data = bp_page(core[0xc00 + pos:0xc00 + pos + size])
        if len(data) != 4096:
            raise ValueError('Bad ROM page')
        return data

    def read(addr, n):
        i, offset = divmod(addr - 0x80000000, 4096)
        if offset + n > 4096:
            raise ValueError('Trace spans two pages')
        return page(i)[offset:offset+n]

    def expect(addr, pattern):
        wanted = bytes.fromhex(pattern)
        if read(addr, len(wanted)) != wanted:
            raise ValueError(f'Unexpected code at {addr:#x}')

    def slot(table, offset):
        return struct.unpack('<I', read(table + offset, 4))[0] & ~1

    # Search all mapped pages for the exact Thumb pointer to the session
    # entry point. This does not detect dynamic ordinal lookup or other IPC.
    if '--scan-rom' in sys.argv:
        hits = []
        for index in range(7762):
            pos, size, flags = struct.unpack_from('<IHH', core, 0x3980 + index * 8)
            data = core[0xc00+pos:0xc00+pos+size]
            if flags == 257:
                data = bp_page(data)
            if flags not in (1, 256, 257) or len(data) != 4096:
                raise ValueError(f'Unexpected ROM page {index}')
            hits.extend(0x80000000 + 4096*index + m.start()
                        for m in re.finditer(bytes.fromhex('ad 4c 95 81'), data))
        print('HID client ordinal 7 references:', [hex(v) for v in hits])
        if hits != [0x81954f88, 0x8195bf1c]:
            raise ValueError('Recheck HID client export table and plug-in references')

    # btfeatures.dll ordinal 1 reads CenRep key 5 and defaults to mode 2.
    expect(0x81949d54, '95 9c 94 81')
    expect(0x81949c94, '38 b5 02 24 11 48 00 94 00 68')
    expect(0x81949ca8, '05 21 28 00 6a 46 ff f7 c0 ef')
    expect(0x81949ce0, '28 9d 94 81')
    expect(0x81949d28, 'ac 4d 20 10')
    files = path.parents[2] / 'parts/rofs1/rofs/files'
    if files.is_dir():
        manager, _ = decompress((files / 'sys/bin/btengsrv.exe').read_bytes())
        for offset, pattern in [
            (0x1e34, '13 b5 00 24 84 b0 fe f7 10 eb 00 28 1e d0 01 28 02 d0 02 28 1a d1 18 e0'),
            (0x1e4c, 'fc 48 03 90 03 a9 05 a8 fe f7 06 eb 00 28 10 d1'),
            (0x1e5c, 'f8 48 02 a9 80 1e 02 90 05 a8 fe f7 fe ea 00 28 07 d1'),
            (0x1e6e, 'f5 48 01 90 01 a9 05 a8 fe f7 f6 ea 00 28 00 d0 01 24 20 00 06 b0 10 bd'),
            (0x1fa8, 'ff f7 44 ff 00 28 14 d0 60 68 04 21 fe f7 7a ea'),
            (0x2240, '7b 89 20 10 09 e3 01 20'),
        ]:
            if not manager.startswith(bytes.fromhex(pattern), offset):
                raise ValueError(f'Unexpected Bluetooth manager code at {offset:#x}')
        repo = (files / 'Private/10202BE9/10204dac.txt').read_text(encoding='utf-16')
        mode = re.search(r'(?m)^0x5\s+int\s+([012])\b', repo)
        if not mode:
            raise ValueError('Missing or unknown Bluetooth feature mode')
        print('ROFS1 Bluetooth feature mode:', mode[1], '(file default only)')
        # Equality falls through to MOVS r4, #1. The caller skips on zero.
        print('Mode 1 allows HID (2001E309), 1020897B and 10208979 through this filter')

    # Confirm the listener API imports against this ROM's SDK ordinals.
    for table, imports in [
        (0x80905efc, [(0x8194e320, 141), (0x8194e328, 139),
                      (0x8194e338, 11), (0x8194e6e8, 37)]),
        (0x80689598, [(0x8194e700, 206), (0x8194e708, 226)])
    ]:
        for thunk, ordinal in imports:
            pos = table - 0x80000000 + 0xc00 + 4 * (ordinal - 1)
            expect(thunk + 4, core[pos:pos+4].hex())
    expect(0x8194f86e, '11 21 01 23 01 f0 ed fb')
    expect(0x8194f87c, '13 21 00 23 01 f0 e6 fb')
    expect(0x81950fa4, '01 21 68 46 fd f7 ba e9')
    print('HID listener setup matches both PSMs and requests authentication')
    # Resolve ECom entry points against the uncompressed ROM export table.
    ecom = struct.unpack_from('<39I', core, 0xc00 + 0x5f4a6c)
    for thunk, ordinal in [(0x81a3b798, 4), (0x81a3b8c0, 14)]:
        expect(thunk + 4, struct.pack('<I', ecom[ordinal - 1]).hex())
    # Generic HID SDK ordinals for SearchL, IsApplication, UsagePage and Usage.
    for thunk, ordinal in [(0x81955778, 8), (0x81955828, 52),
                           (0x81955830, 61), (0x81955838, 58)]:
        expect(thunk + 4, read(0x81a3e738 + 4 * (ordinal - 1), 4).hex())
    expect(0x81955c80, 'c8 60 95 81')
    expect(0x81a3bd28, 'f4 e2 a3 81')
    expect(0x81a3bd2c, 'cc e0 a3 81')
    expect(0x81a3e0cc, '26 1d 20 10')
    expect(0x81956050, '06 e3 01 20 13 59 95 81')
    for offset, site, instruction in [(24, 0x81a3bcda, '82 69'),
                                       (12, 0x81a3bce4, 'c2 68'),
                                       (16, 0x81a3beb2, '0b 69')]:
        expect(site, instruction)
        print(f'Driver +{offset} -> mouse {slot(0x819560c8, offset):#x}')

    # Thumb function pointers include bit zero. Check both ends of each call.
    wrapper = slot(0x81a3e348, 32)
    expect(wrapper + 18, '1a 06 01 68 12 0e 8d 69 33 00 39 00 a8 47')
    transport = slot(0x81954260, 24)
    expect(transport, '70 b5 15 00 05 9c 1e 00 74 38 fe f7 cc ff 23 00 32 00 29 00 00 f0 27 ff')
    expect(0x81951a7a, '0d 00 16 00')
    expect(0x81951a98, '29 00 50 31')
    expect(0x81951aa4, '00 2e 04 d0 31 00')
    print(f'MDriverAccess +32 -> {wrapper:#x}, BT transport +24 -> {transport:#x}')
    source = (ROOT / 'common/e7pad/e7pad_bt_symbian.cpp').read_text()
    init = re.search(r'KDs3Enable\[\]\s*=\s*\{([^}]+)\}', source).group(1)
    expected = bytes(int(x, 0) for x in init.split(','))
    # Model the inferred header, ID and unsegmented data. No Bluetooth I/O.
    packet = bytes([0x50 + 3, 0xf4, 0x42, 3, 0, 0])
    if packet != expected:
        raise ValueError('Model no longer matches Pad Test')
    print('Modeled DS3 packet matches Pad Test:', packet.hex(' '))


def inspect_capture(log):
    """Read the latest complete descriptor captured from this E7."""
    captures = re.findall(r'(?:^[ \d.]+ desc [0-9a-f]+[ \r]*\n)+', log.read_text(errors='replace'), re.M)
    if not captures:
        raise ValueError('No captured descriptors')
    data = bytes.fromhex(''.join(line.split()[-1] for line in captures[-1].splitlines()))
    # These are the short items used by this DS3 descriptor only.
    if len(data) != 148 or not data.startswith(bytes.fromhex('05010904a101')):
        raise ValueError('Unexpected controller descriptor')
    i = 0
    size = count = rid = depth = 0
    bits = {}
    while i < len(data):
        prefix = data[i]
        n = (0, 1, 2, 4)[prefix & 3]
        if i + n >= len(data) or prefix == 254:
            raise ValueError('Malformed or unsupported item')
        value = int.from_bytes(data[i+1:i+1+n], 'little')
        i += n + 1
        tag = prefix & 0xfc
        if tag == 0x74:
            size = value
        elif tag == 0x94:
            count = value
        elif tag == 0x84:
            rid = value
        elif tag == 0xa0:
            depth += 1
        elif tag == 0xc0:
            depth -= 1
        elif tag in (0x80, 0x90, 0xb0):
            key = (tag, rid)
            bits[key] = bits.get(key, 0) + size * count
    if depth or bits.get((0x80, 1)) != 384:
        raise ValueError('Unexpected report layout')
    print('Application page 1 usage 4 (joystick), input 01 has 48 data bytes')
    print('Advertised feature IDs:', ' '.join(f'{rid:02x}' for tag, rid in bits if tag == 0xb0))


if __name__ == '__main__':
    args = [arg for arg in sys.argv[1:] if arg != '--scan-rom']
    verify(Path(args[0]) if args else IMAGE)
    if len(args) > 1:
        inspect_capture(Path(args[1]))
