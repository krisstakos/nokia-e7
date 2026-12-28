"""Verified RM-626 ROFS1 catalog variants for the editor."""
from hashlib import sha256
import struct

CORE = '432c6a0eb64e6e4042942f0c371656c945add10b4261e67adb3ca6d7f7e09091'
TRIAL = '7eee7e32c75f7548b18422d933899222d75dcad98953c86fc3ca0d00e3e27e30'
INTERFACE = struct.pack('<I', 0x2000277b)
HID = 'bthidengplugin'


def records(data):
    pos = 32
    result = []
    while pos < len(data):
        n, size = struct.unpack_from('<II', data, pos)
        start = pos + 8
        end = (start + n + size + 3) & ~3
        if not n or not size or end > len(data):
            raise ValueError(f'Unexpected catalog entry at {pos}')
        result.append((data[start:start+n].decode('ascii'), data[pos:end]))
        pos = end
    return result


CATALOG = '18dd3df48ea989a164ca73350e1b772386c6678d9c358000595d03db70b96bb6'
REL = 'Private/10009d8f/ecom-0-0.spi'


# Plugins the editor can take out of the catalog: key -> (plugin name, record size, data that must be in the record)
DROPS = {
    'hid': (HID, 88, None),
    # WAP push handler for x-wap-application:mms.ua: without it no MMS notification reaches the MMS engine,
    # so nothing is fetched, decoded or shown. Other push (service messages, OTA settings) keeps its handlers.
    'mms': ('mmspushhandler', 228, b'x-wap-application:mms.ua'),
}


# The one plugin the editor can add: the duress PIN rows in Settings (lockscreen.py, wipe option)
ADD = 'duressgsplugin'


def split(current):
    """(catalog without our own plugin, the body of its record or None)"""
    entries = records(current)
    mine = [raw for n, raw in entries if n == ADD]
    if not mine:
        return current, None
    if len(mine) > 1:
        raise ValueError('Duplicate registration for ' + ADD)
    n, size = struct.unpack_from('<II', mine[0], 0)
    return current[:32] + b''.join(raw for name, raw in entries if name != ADD), mine[0][8 + n:8 + n + size]


def join(base, body):
    """base plus our plugin; a record's body is the plugin's compiled registry resource"""
    if body is None:
        return base
    rec = struct.pack('<II', len(ADD), len(body)) + ADD.encode('ascii') + body
    out = base + rec + bytes(-len(rec) % 4)
    if split(out) != (base, body):
        raise ValueError('Unexpected registry difference')
    return out


def catalog(original, keys):
    """the verified catalog with the plugins in keys (a subset of DROPS) removed"""
    keys = set(keys)
    if keys - set(DROPS):
        raise ValueError('Unknown plugin selection')
    if keys == {'hid'}:
        return trial_catalog(original)
    if sha256(original).hexdigest() != CATALOG:
        raise ValueError('Unrecognized E7 catalog')
    entries = records(original)
    names = {DROPS[k][0] for k in keys}
    for k in keys:
        name, size, needle = DROPS[k]
        hit = [raw for n, raw in entries if n == name]
        if len(hit) != 1 or len(hit[0]) != size or (needle and needle not in hit[0]):
            raise ValueError('Unexpected registration for ' + name)
    kept = [(n, raw) for n, raw in entries if n not in names]
    candidate = original[:32] + b''.join(raw for _, raw in kept)
    if len(kept) != len(entries) - len(keys) or records(candidate) != kept:
        raise ValueError('Unexpected registry difference')
    return candidate


def selection(current, original):
    """which DROPS keys current has removed from original, or None when it is not one of the known variants"""
    import itertools
    for n in range(len(DROPS) + 1):
        for keys in itertools.combinations(sorted(DROPS), n):
            if current == (catalog(original, keys) if keys else original):
                return set(keys)
    return None


def trial_catalog(original):
    if sha256(original).hexdigest() != CATALOG:
        raise ValueError('Unrecognized E7 catalog')
    entries = records(original)
    kept = [(name, raw) for name, raw in entries if name != HID]
    candidate = original[:32] + b''.join(raw for _, raw in kept)
    if (len(entries) != 1238 or len(kept) != 1237 or
            len(original) - len(candidate) != 88 or records(candidate) != kept or
            candidate.count(INTERFACE) != 3):
        raise ValueError('Unexpected registry difference')
    if sha256(candidate).hexdigest() != TRIAL:
        raise ValueError('Unrecognized trial catalog')
    return candidate


