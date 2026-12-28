""""Restart" in the power key menu: a binary patch of SysAp (ROFS1 /sys/bin/sysap.exe).

Only for the RM-626 core 111.040.1511 (STOCK_MD5). The patched file is byte-pair compressed
like the rest of ROFS1 (firmware/lockscreen/e32bytepair.py, the lock-screen mount).

Code addresses below have the code base at 0x8000 (the image's link address).
- ShowPowerKeyPopUpMenuL (0xc57e) puts "Switch off" at index 0, sets iPowerkeyMenuPowerOffShown
  (this+0x184) and counts the item in [sp,#156]. Every later item (lock keypad, profiles, power
  saving, ...) takes its index from that counter, so after the hook at 0xc6d4 inserts "Restart" at
  index 1 and counts it, they all shift by themselves. Not done with a cover display (its item ids
  would no longer line up); the E7 has none.
- PowerKeyPopUpMenuSelectionDoneL (0xb436, r5 = selection, r7 = this) calls
  IsEncryptionOperationOngoingL and then, for selection 0, DoShutdownL(EFalse, -1) at 0xb470. The
  hook after that check sends selection 1 (with "Switch off" shown and no encryption running) to
  the same call with aReset = ETrue, reason 104 = RStarterSession::EUnknownReset: what
  RestartSys::RestartSystem() in the core's custrestartsys.dll passes, a plain restart.
New code goes after the end of the code section. The EXIDX table ends there too and is extended so
that a leave inside the new code (InsertL out of memory) unwinds like ShowPowerKeyPopUpMenuL.
The selection hook makes no calls: it only branches back into the original function.
Nothing needs relocating except the EXIDX limit, which already has a relocation.
"""
import hashlib
import struct

PATH = '/sys/bin/sysap.exe'
STOCK_MD5 = '2f59667b6624da6a13a96002fdc7f0b5'      # ROFS1 sysap.exe, 111.040.1511 core (compressed)
LABEL = 'Restart'
INFO = ('Adds "Restart" under "Switch off" in the menu of the power key. It restarts the phone the '
        'way the system restarts it after a settings change (no reset of settings or data). '
        'Patches SysAp, the system process. Tested on an E7 with 111.040.1511. '
        'To undo, clear this item and rebuild, or flash the original core.')

CB = 0x8000
HOOK_MENU = 0xc6d4        # ldr r0,[sp,#156] ; adds r0,#1 ; str r0,[sp,#156]   (count "Switch off")
MENU_BACK = 0xc6da
HOOK_SEL = 0xb46c         # orrs r0,r5 ; bne 0xb47c    (r0 = encryption ongoing)
SEL_OFF = 0xb470          # subs r2,r0,#1 ; movs r1,#0 ; movs r0,r7 ; bl DoShutdownL ; b exit
SEL_CALL = 0xb474         # movs r0,r7 ; bl DoShutdownL ; b exit
SEL_OTHER = 0xb47c        # the other menu items
INSERTL_STUB = 0x8498     # ARM stub: bafl CDesC16Array::InsertL(TInt, const TDesC16&)
EUNKNOWN_RESET = 104
MENU_UNWIND = 0x8034abb0  # compact pr0: vsp += 212 ; pop {r4-r7,lr}  (ShowPowerKeyPopUpMenuL's frame)
EXIDX_CANTUNWIND = 1

EXPECT = {                # code address -> bytes of the stock image
    0xc698: 'c0 35',                                     # r5 = this + 0xc0
    0xc6bc: 'e8 69 80 6c',                               # cover display test, as in the cave
    0xc6ce: '33 98 01 21 41 60 27 98 40 1c 27 90 00 20',
    0xb436: 'fe b5 0d 00 07 00',
    0xb466: '38 00 ff f7 b8 ff 28 43 05 d1 42 1e 00 21 38 00 fe f7 55 fa 8f e0 60 68',
    INSERTL_STUB: '04 f0 1f e5',                         # ldr pc,[pc,#-4]
}
_NOP2 = 'c0 46 c0 46'
# Pop-ups: id -> (label, what it is, what you lose, [(address, stock bytes, new bytes)]). Each patch skips one call (or
# branches past it) in place; nothing moves, so every combination works, with or without "Restart".
# 0x95b6 = ShowUiNoteL(this, note id).
NOTES = {
    'charging': ('"Charging"', 'Shown when you connect the charger.', 'The charging beep stays.',
                 [(0xa630, 'fd f7 d6 ed', '11 e0 d6 ed')]),            # -> 0xa656: only PlaySound, SysAp's own no-note path
    'full': ('"Battery full" / "Charging complete"', 'Shown when the battery is full.',
             'Its beep goes too. Look at the battery icon instead.',
             [(0xa6ea, 'd9 d0', 'd9 e7')]),                            # beq -> b 0xa6a0 (return); "Not charging" enters later
    'unlocked': ('"Screen and keys unlocked"', 'Shown after you unlock the phone.', 'Nothing else changes.',
                 [(0xd290, 'fc f7 91 f9', _NOP2)]),                    # note 13
    'profile': ('"Activated profile: ..."', 'Shown when you change the profile.',
                'The only confirmation is the profile name itself.',
                [(0xcdce, '4b a8', '50 e0')]),                         # -> 0xce72: past the note, the status update stays
    'sim': ('"Insert SIM card"', 'Shown by the system when something needs a SIM card.',
            'Only for use without a SIM card. Single apps and widgets have their own copy of this text.',
            [(0x130b6, 'f6 f7 7e fa', _NOP2)]),                        # note 6
    'eject': ('"Next time, it is better to select \'Remove memory\'..."', 'Shown after a memory was pulled out without ejecting it.',
              'Pulling a memory out while it is written can still damage files.',
              [(0xbaf4, 'fd f7 5f fd', _NOP2), (0xbb6c, 'fd f7 23 fd', _NOP2)]),     # note 7
}
HEADER = dict(codesize=0x12924, codeoff=0x9c, imports=0x129c0, crel=0x14364, exdesc=0x5d)


def md5(b): return hashlib.md5(b).hexdigest()


def _bl(pc, target, x=False):
    """Thumb BL, or BLX to ARM code (x)"""
    off = target - ((pc + 4) & ~3 if x else pc + 4)
    assert -(1 << 22) <= off < (1 << 22) and not (x and target & 3)
    return struct.pack('<HH', 0xf000 | (off >> 12) & 0x7ff, (0xe800 if x else 0xf800) | (off >> 1) & 0x7ff)


def _prel31(target, at): return (target - at) & 0x7fffffff


def crc32_symbian(b):
    crc = 0
    for x in b:
        crc ^= x
        for _ in range(8):
            crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
    return crc


class _Asm:
    def __init__(self, base):
        self.base, self.c, self.fix, self.lab = base, bytearray(), [], {}

    def here(self): return self.base + len(self.c)
    def h(self, *hw): self.c += struct.pack('<%dH' % len(hw), *hw)
    def label(self, n): self.lab[n] = self.here()
    def bl(self, target, x=False): self.c += _bl(self.here(), target, x)
    def bcc(self, cond, n): self.fix.append(('b', len(self.c), cond, n)); self.h(0)
    def adr(self, reg, n): self.fix.append(('adr', len(self.c), reg, n)); self.h(0)

    def align(self, fill=b'\xc0\x46'):
        while len(self.c) % 4: self.c += fill

    def done(self):
        for kind, off, a, n in self.fix:
            pc, t = self.base + off, self.lab[n]
            if kind == 'adr':
                d = t - ((pc + 4) & ~3)
                assert d % 4 == 0 and 0 <= d < 1024
                struct.pack_into('<H', self.c, off, 0xa000 | a << 8 | d // 4)
            else:
                d = t - (pc + 4)
                assert -256 <= d < 256 and d % 2 == 0
                struct.pack_into('<H', self.c, off, 0xd000 | {'eq': 0, 'ne': 1}[a] << 8 | (d >> 1) & 0xff)
        return bytes(self.c)


def _note_put(code, notes):
    """code section with the pop-ups in notes skipped"""
    for n in notes:
        for a, old, new in NOTES[n][3]:
            old, new, o = bytes.fromhex(old), bytes.fromhex(new), a - CB
            assert code[o:o + len(old)] == old, 'unexpected code at %#x (different firmware?)' % a
            code[o:o + len(new)] = new


def detect(d):
    """uncompressed sysap.exe -> (restart, {pop-ups off}); the caller checks it by building the same thing again"""
    co, cs = struct.unpack_from('<I', d, 0x64)[0], struct.unpack_from('<I', d, 0x30)[0]
    at = lambda a, hx: d[co + a - CB:co + a - CB + len(bytes.fromhex(hx))] == bytes.fromhex(hx)
    return cs != HEADER['codesize'], {n for n, v in NOTES.items() if all(at(a, new) for a, _, new in v[3])}


def patch(data, label=LABEL, restart=True, notes=()):
    """uncompressed stock sysap.exe -> uncompressed patched one"""
    d = bytes(data)
    u32 = lambda o: struct.unpack_from('<I', d, o)[0]
    assert d[16:20] == b'EPOC' and u32(8) == 0x100058f3 and u32(0x1c) == 0, 'not an uncompressed sysap.exe'
    CS, CO, IMP, CREL = u32(0x30), u32(0x64), u32(0x6c), u32(0x70)
    got = dict(codesize=CS, codeoff=CO, imports=IMP, crel=CREL, exdesc=u32(0x90))
    assert got == HEADER and u32(0x60) == CS and u32(0x34) == 0 and u32(0x74) == 0 and u32(0x4c) == CB, \
        'different sysap.exe (header)'
    at = lambda a: CO + a - CB
    for a, hx in EXPECT.items():
        want = bytes.fromhex(hx.replace(' ', ''))
        assert d[at(a):at(a) + len(want)] == want, 'unexpected code at %#x (different firmware?)' % a
    if not restart:
        code = bytearray(d[CO:CO + CS]); _note_put(code, notes)
        return d[:CO] + bytes(code) + d[IMP:]
    desc = at(CB + (HEADER['exdesc'] & ~1))
    ex_base, ex_limit = struct.unpack_from('<2I', d, desc)
    end = CB + CS
    assert ex_limit == end and CS % 4 == 0, 'EXIDX table does not end the code section'

    # new EXIDX entries (2 x 8 bytes) at the old end, then the code
    a = _Asm(end + 16)
    # ---- menu: insert "Restart" at index 1; runs in ShowPowerKeyPopUpMenuL's frame (no push)
    a.label('menu')
    a.h(0x69e8, 0x6c80, 0x2800)        # ldr r0,[r5,#28] ; ldr r0,[r0,#72] ; cmp r0,#0   cover display?
    a.bcc('ne', 'count')
    a.h(0x982f, 0x2101)                # ldr r0,[sp,#188] (item array) ; movs r1,#1
    a.adr(2, 'lit')                    # adr r2,KRestart
    a.bl(INSERTL_STUB, x=True)         # array->InsertL(1, KRestart)
    a.h(0x9827, 0x1c40, 0x9027)        # item counter++
    a.label('count')
    a.h(0x9827, 0x1c40, 0x9027)        # item counter++  (the replaced instructions)
    a.bl(MENU_BACK)                    # back (lr is saved by the function, free to clobber)
    a.align()
    a.label('lit')                     # TLitC16: length (type EBufC = 0), UTF-16 text
    a.c += struct.pack('<I', len(label)) + label.encode('utf-16-le')
    a.align(b'\0')
    # ---- selection: r0 = encryption ongoing, r5 = selected index, r7 = this; no calls
    a.label('sel')
    a.h(0x2800); a.bcc('ne', 'other')  # cmp r0,#0
    a.h(0x2d00); a.bcc('eq', 'off')    # cmp r5,#0  -> Switch off, as before
    a.h(0x2d01); a.bcc('ne', 'other')  # cmp r5,#1
    a.h(0x21c2, 0x0049, 0x5879, 0x2900)  # movs r1,#0xc2 ; lsls r1,#1 ; ldr r1,[r7,r1] ; cmp r1,#0
    a.bcc('eq', 'other')               # "Switch off" (so "Restart") was not in the menu
    a.h(0x2101, 0x2200 | EUNKNOWN_RESET)  # movs r1,#1 ; movs r2,#104
    a.bl(SEL_CALL)                     # DoShutdownL(this, ETrue, EUnknownReset)
    a.label('off'); a.bl(SEL_OFF)
    a.label('other'); a.bl(SEL_OTHER)
    a.align()
    cave = a.done()

    exidx = struct.pack('<4I', _prel31(a.lab['menu'], end), MENU_UNWIND,
                        _prel31(a.lab['sel'], end + 8), EXIDX_CANTUNWIND)
    code = bytearray(d[CO:CO + CS]) + exidx + cave
    _note_put(code, notes)
    put = lambda addr, b: code.__setitem__(slice(addr - CB, addr - CB + len(b)), b)
    put(HOOK_MENU, _bl(HOOK_MENU, a.lab['menu']) + b'\xc0\x46')
    put(HOOK_SEL, _bl(HOOK_SEL, a.lab['sel']))
    struct.pack_into('<I', code, desc - CO + 4, end + 16)         # EXIDX limit (relocated word)

    shift = len(code) - CS
    hdr = bytearray(d[:CO])
    for off, v in ((0x30, len(code)), (0x60, len(code)), (0x6c, IMP + shift), (0x70, CREL + shift),
                   (0x7c, u32(0x7c) + shift)):
        struct.pack_into('<I', hdr, off, v)
    struct.pack_into('<I', hdr, 0x14, 0xc90fdaa2)
    struct.pack_into('<I', hdr, 0x14, crc32_symbian(hdr))
    return bytes(hdr) + bytes(code) + d[IMP:]


_cache = {}


def payload(stock, decompress, compress, restart=True, notes=()):
    """stock sysap.exe as stored in ROFS1 -> patched file to store there (the stock file when nothing is on)"""
    if md5(stock) != STOCK_MD5:
        raise ValueError('sysap.exe is not the one from the 111.040.1511 core')
    if not restart and not notes: return stock
    k = (restart, frozenset(notes))
    if k not in _cache:
        _cache[k] = compress(patch(decompress(stock), restart=restart, notes=sorted(notes)))
    return _cache[k]


_seen = {}


def state(cur, stock, decompress):
    """(restart, {pop-ups off}) of the stored file cur, None when something else changed it"""
    if md5(cur) == STOCK_MD5: return False, set()
    k = md5(cur)
    if k not in _seen:
        try:
            d = decompress(cur); r, n = detect(d)
            want, same = patch(decompress(stock), restart=r, notes=sorted(n)), lambda b: b[:0x14] + b[0x18:]
            _seen[k] = (r, n) if same(want) == same(d) else None     # 0x14: header CRC, set again by compress()
        except (AssertionError, ValueError, IndexError, struct.error):
            _seen[k] = None
    return _seen[k] and (_seen[k][0], set(_seen[k][1]))


if __name__ == '__main__':
    import sys
    open(sys.argv[2], 'wb').write(patch(open(sys.argv[1], 'rb').read()))
