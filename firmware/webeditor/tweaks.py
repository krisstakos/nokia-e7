"""Phone settings ("Tweaks" tab): firmware default values that can be changed by editing a file.

Only settings that the phone's own program files were seen to read are listed (checked by disassembly of the
RM-626 111.040.1511 binaries). Looked good in Nokia's public source but do nothing on this firmware, so left out:
animation CPU limit, effects complexity, resource cache, scroll mass/gravity/friction, scroll frame delay.

Three kinds:
  int    a whole number in a Central Repository text file (private/10202be9/<uid>.txt), shown as raw / scale
  field  one NAME=value inside the camera's preset strings, the same for all listed keys
  fx     length of the transition effects (resource/effects/*.fxml) in percent of the firmware's
"""
import re

CENREP = '/private/10202be9/%s.txt'
FX_DIR = '/resource/effects/'
# left alone: the looping "please wait" spinner, and rarely seen ones so that everything fits in ROFS3's 256 KB block
FX_SKIP = re.compile(r'app_start_long|photos_|musicplayer_|camera_|layoutswitch_videos|popup_disappear_screenshot|screensaver_|'
                     r'skinchange|toolbar_ext|errornote|warningnote|systemnotify')
FX_MIN = 0.05                               # shorter ones are left alone

GROUPS = [
    ('speed', 'Animation speed', 'How long the screen transitions take. Shorter feels snappier; the phone itself does not get faster.'),
    ('touch', 'Touch and scrolling', 'How lists react to your finger.'),
    ('vibra', 'Vibration', 'The short default buzz. It still follows your profile: if vibration is off there, nothing buzzes.'),
    ('wifi', 'Wi-Fi', 'Less waiting on the network, or less battery use.'),
    ('camera', 'Camera', 'Picture and video quality. Better quality means bigger files.'),
    ('logs', 'Call log', 'How much call and message history is kept. The phone copies these limits when it first creates its log, so they may only apply after *#7370# (erases C:).'),
]

WLAN, SCROLL, VIBRA, LOG, CAM = '101f8e44', '20021192', '10200c8b', '101f401d', '10282edc'


def _t(id, group, label, unit, info, trade, lo, hi, safe, max, **k):
    return dict(id=id, group=group, label=label, unit=unit, info=info, trade=trade, lo=lo, hi=hi, safe=safe, max=max, **k)


TWEAKS = [
    _t('fx_apps', 'speed', 'Opening and closing apps', '%', 'Apps, folders, dialler, keyboard and the task switcher.',
       'Very short transitions can look like a jump.', 25, 200, 70, 40, kind='fx',
       match=r'(app_|appshell_|taskswapper_|folder_|dialer_|touchinput_)'),
    _t('fx_menus', 'speed', 'Menus, pop-ups and views', '%', 'Options menus, notes, pop-ups, tabs and moving between views.',
       'Very short transitions can look like a jump.', 25, 200, 70, 40, kind='fx', match=None),
    _t('fx_home', 'speed', 'Home screen', '%', 'Swiping between home screens, edit mode, widgets and notifications.',
       'Very short transitions can look like a jump.', 25, 200, 70, 40, kind='fx',
       match=r'(activeidle_|notificationwidget_)'),

    _t('highlight', 'touch', 'Highlight delay', 'ms', 'Wait before a touched list item lights up. Lower reacts sooner.',
       'Too low: items flash while you scroll.', 5, 300, 35, 20, uid=SCROLL, keys=[0x5]),
    _t('drag', 'touch', 'Scroll start distance', 'px', 'How far your finger moves before a touch becomes a scroll. Lower starts scrolling sooner.',
       'Too low: some taps are taken as scrolls.', 4, 40, 12, 8, uid=SCROLL, keys=[0x6]),
    _t('bounce', 'touch', 'Bounce-back speed', '', 'How hard a list pulls back after you scroll past its end. Higher snaps back faster.',
       'Too high: the bounce looks abrupt.', 20, 200, 75, 110, uid=SCROLL, keys=[0x12]),

    _t('buzz_ms', 'vibra', 'Buzz length', 'ms', 'Length of the short default buzz. Longer is easier to feel.',
       'Longer feels less crisp when typing fast. Apps that set their own length are not affected.', 5, 100, 30, 50, uid=VIBRA, keys=[0x6]),
    _t('buzz_pct', 'vibra', 'Buzz strength', '%', 'Strength of the short default buzz. It is already at its maximum, so it can only be made softer.',
       'Very low values may not be felt at all.', 10, 100, 70, 40, names=['Softer', 'Softest'], uid=VIBRA, keys=[0x5]),

    _t('wl_awake', 'wifi', 'Stay awake after traffic', 'ms', 'How long Wi-Fi stays at full speed after the last data, before it starts to nap. Longer means less lag in games, streaming and browsing.',
       'Uses more battery while Wi-Fi is in use.', 50, 2000, 200, 500, uid=WLAN, keys=[0x20], scale=1000),
    _t('wl_deep', 'wifi', 'Delay before deep sleep', 'ms', 'How long Wi-Fi naps lightly before it sleeps deeply. Longer means quicker answers after a short pause.',
       'Uses more battery.', 200, 20000, 2000, 5000, uid=WLAN, keys=[0x24], scale=1000),
    _t('wl_wake', 'wifi', 'Packets needed to wake up', '', 'How many packets must arrive in a short time before Wi-Fi goes back to full speed. Fewer wakes it sooner.',
       'Uses more battery on busy networks.', 1, 20, 3, 2, uid=WLAN, keys=[0x23]),
    _t('wl_keep', 'wifi', 'Keep-alive interval', 's', 'How often an idle phone tells the router it is still there. Longer saves battery.',
       'Some routers disconnect a phone that stays quiet too long. Nokia\'s own default was 200 s.', 10, 600, 120, 200, uid=WLAN, keys=[0x17], scale=1000000),
    _t('wl_roam', 'wifi', 'Look for a better access point at', 'RCPI', 'Signal level below which the phone looks for a stronger access point of the same network. Higher switches sooner. 70 is about -75 dBm, 80 is -70, 90 is -65.',
       'Only matters with several access points. Too high: it keeps searching.', 40, 120, 80, 90, uid=WLAN, keys=[0x5]),
    _t('wl_roamt', 'wifi', 'Time between those searches', 's', 'How often it tries while the signal is below that level.',
       'More searching uses more battery and can cause short stutters.', 1, 60, 5, 3, uid=WLAN, keys=[0xB], scale=1000000),
    _t('wl_tries', 'wifi', 'Connection attempts', '', 'How many times the phone looks for the network before it gives up on connecting.',
       'A network that is really gone takes longer to fail.', 1, 30, 8, 12, uid=WLAN, keys=[0xE]),
    _t('wl_weak', 'wifi', 'Weakest usable network', 'RCPI', 'Networks weaker than this count as not available. Lower lets the phone use weaker ones. 50 is about -85 dBm, 40 is -90, 30 is -95.',
       'Very weak networks are slow and drop out.', 10, 100, 40, 30, uid=WLAN, keys=[0x19]),

    _t('jpeg', 'camera', 'Photo quality', '%', 'JPEG quality for every photo size. Higher keeps more fine detail.',
       'At 100 the files are much larger, for a difference you can hardly see.', 50, 100, 97, 100, kind='field', uid=CAM,
       keys=list(range(0x30001, 0x3001C)), field='CompressionQuality', cast='%d'),
    _t('hd_rate', 'camera', 'HD video (720p) data rate', 'Mbit/s', 'Higher shows fewer blocks in fast scenes. 14 is the official limit of the video format it uses, so the safe value is what you already have.',
       'Above 14 the recorder may refuse to start, or may drop frames.', 4, 25, 14, 18, kind='field', uid=CAM, keys=[0x1000B],
       field='VideoBitRate', cast='%d', scale=1000000, risky=14),
    _t('sd_rate', 'camera', 'Small video (640 wide) data rate', 'Mbit/s', 'The same, for the smaller video sizes. 4 is the official limit of their format.',
       'Above 4 some players may stutter, or recording may not start.', 1, 12, 4, 8, kind='field', uid=CAM, keys=[0x10007, 0x10008],
       field='VideoBitRate', cast='%d', scale=1000000, risky=4),
    _t('sd_audio', 'camera', 'Small video sound quality', 'kbit/s', 'Sound data rate of the smaller video sizes (one channel). HD video already records 288 in stereo.',
       'Slightly larger files.', 32, 256, 128, 192, kind='field', uid=CAM, keys=[0x10007, 0x10008],
       field='AudioBitrate', cast='%d', scale=1000),
    _t('night_fps', 'camera', 'Night video frame rate', 'fps', 'Frames per second in night mode. Higher is smoother.',
       'Higher makes the picture darker, because each frame gets less light.', 5, 30, 12, 15, kind='field', uid=CAM, keys=[0x20001],
       field='VideoNightFrameRate', cast='%.2f'),

    _t('log_n', 'logs', 'Events kept', '', 'Total number of calls, messages and connections kept in the log.',
       'A very long log opens more slowly.', 100, 20000, 2000, 5000, uid=LOG, keys=[0x1], fresh=True),
    _t('log_recent', 'logs', 'Recent calls per list', '', 'Length of each of the Missed, Received and Dialled lists.',
       'Longer lists open slightly more slowly.', 10, 250, 50, 100, uid=LOG, keys=[0x2], fresh=True),
    _t('log_days', 'logs', 'Days kept', 'days', 'Older entries are deleted. The phone\'s own "Log duration" setting can still change this.',
       'A very long log opens more slowly.', 1, 730, 90, 365, uid=LOG, keys=[0x3], scale=86400, fresh=True),
]
for _x in TWEAKS:
    _x.setdefault('kind', 'int'); _x.setdefault('scale', 1)
BY_ID = {t['id']: t for t in TWEAKS}


# Pop-ups that a firmware setting turns off: on = hidden. uid/key read by sysap.exe, checked by disassembly.
#   bit: only that bit of the value is cleared; else the value becomes 0
# The other pop-ups of the page are patches of sysap.exe: sysaprestart.NOTES.
POPUPS = [
    dict(id='unplug', label='"Unplug charger from power supply to save energy"', info='Shown when you pull the cable out of the phone.',
         trade='The message at full charge also becomes a plain "Battery full".', uid='101f8764', key=0x1, bit=10),
    dict(id='psm_ask', label='"Battery low. Activate power saving mode?"', info='The question at low battery.',
         trade='You get the normal "Battery low" message instead. Same as Settings > Power saving > Power saving query > Not shown; '
               'if you already changed that on the phone, the phone\'s own value is used.', uid='2002120b', key=0x1, bit=None),
]


# Pop-ups shown by other ROFS1 programs: same idea as sysaprestart.NOTES, one small file each, patched in place.
# base = address of the file's first code byte; patch = [(address, stock bytes, new bytes)]
POPUP_BINS = [
    # 0xc012 (runs when the note's timer is done) -> 0xbdcc picks title and reason from the error code, then
    # CAknDiscreetPopup::ShowGlobalPopupL. bne -> b 0xc088: no note, the request is still completed.
    dict(id='connfail', label='"Connection failed"', info='Shown when the phone cannot go online. The second line is the reason, like "No SIM card".',
         trade='Hides every reason, also "Check password" for a wrong Wi-Fi password. "Connecting" still shows.',
         path='/sys/bin/connuiutilsnotif.dll', md5='39d4963a4025f616babf27fb65f77449', base=0x8000, codeoff=0x9c,
         patch=[(0xc020, '32 d1', '32 e0')]),
]


def bin_patch(data, p):
    """uncompressed stock file -> the same with the pop-up skipped"""
    d = bytearray(data)
    for a, old, new in p['patch']:
        old, new, o = bytes.fromhex(old), bytes.fromhex(new), p['codeoff'] + a - p['base']
        if d[o:o + len(old)] != old: raise ValueError('%s: unexpected code at %#x' % (p['path'], a))
        d[o:o + len(new)] = new
    return bytes(d)


def popup_hidden(text, p):
    v = get(text, dict(kind='int', keys=[p['key']], scale=1))
    return None if v is None else not (v >> p['bit'] & 1 if p['bit'] is not None else v)


def popup_put(text, p, stock_text, hide):
    """text with the pop-up hidden, or with the firmware's own value again"""
    t = dict(kind='int', keys=[p['key']], scale=1, label=p['label'], uid=p['uid'])
    v = get(text, t)
    if p['bit'] is None: v = 0 if hide else get(stock_text, t)
    else: v = v & ~(1 << p['bit']) if hide else v | 1 << p['bit']
    return put(text, t, v)


def cenrep_path(t): return CENREP % t['uid']


def check(t, v):
    """number as given by the page -> number, or ValueError"""
    if isinstance(v, bool) or not isinstance(v, (int, float)) or v != v:
        raise ValueError('%s: not a number' % t['label'])
    if not t['lo'] <= v <= t['hi']:
        raise ValueError('%s must be between %s and %s' % (t['label'], t['lo'], t['hi']))
    if t['kind'] == 'fx' or t['scale'] == 1:
        if v != int(v): raise ValueError('%s must be a whole number' % t['label'])
        v = int(v)
    return v


def _num(x):
    x = round(x, 4)
    return int(x) if x == int(x) else x


_LINE = re.compile(r'^(\s*(0x[0-9a-fA-F]+)\s+)(int|string)(\s+)(.*)$')


def _lines(text):
    for i, ln in enumerate(text.split('\n')):
        m = _LINE.match(ln)
        if m: yield i, int(m[2], 16), m


def _field_re(t): return re.compile(r'((?:^"?|,)%s=)([0-9.]+)' % re.escape(t['field']))


def get(text, t):
    """value of an int/field tweak in a cenrep text; None when a key is missing or the keys disagree"""
    got = {}
    for _, k, m in _lines(text):
        if k not in t['keys']: continue
        if t['kind'] == 'int' and m[3] == 'int':
            v = re.match(r'(-?\d+)(?=\s|$)', m[5])
        elif t['kind'] == 'field' and m[3] == 'string':
            f = _field_re(t).search(m[5]); v = re.match(r'(.*)', f[2]) if f else None
        else: v = None
        if v: got[k] = float(v[1])
    if set(got) != set(t['keys']) or len(set(got.values())) != 1: return None
    return _num(got[t['keys'][0]] / t['scale'])


def put(text, t, value):
    """text with the tweak set; all other bytes of the file stay as they are"""
    lines, done = text.split('\n'), set()
    raw = value * t['scale']
    for i, k, m in list(_lines(text)):
        if k not in t['keys']: continue
        if t['kind'] == 'int' and m[3] == 'int':
            new, n = re.subn(r'^-?\d+(?=\s|$)', str(int(round(raw))), m[5])
        elif t['kind'] == 'field' and m[3] == 'string':
            s = t['cast'] % (round(raw) if t['cast'] == '%d' else raw)
            new, n = _field_re(t).subn(lambda f: f[1] + s, m[5], count=1)
        else: n = 0
        if n:
            lines[i] = m[1] + m[3] + m[4] + new; done.add(k)
    if done != set(t['keys']): raise ValueError('%s: setting not found in %s.txt' % (t['label'], t['uid']))
    return '\n'.join(lines)


# ---- transition effects
_DUR = re.compile(rb'(<duration>\s*)([0-9]*\.?[0-9]+)(\s*</duration>)')


def fx_owner(name):
    """id of the fx tweak that covers this effect file, or None"""
    n = name.lower()
    if not n.endswith('.fxml') or FX_SKIP.match(n): return None
    rest = None
    for t in TWEAKS:
        if t['kind'] != 'fx': continue
        if t['match'] is None: rest = t['id']
        elif re.match(t['match'], n): return t['id']
    return rest


def fx_trim(raw):
    """without comments, indentation and blank lines (saves about 15 %; many stock files have no comments either)"""
    raw = re.sub(rb'<!--.*?-->|<comment>.*?</comment>', b'', raw, flags=re.S)
    return re.sub(rb'[ \t]*[\r\n]+[ \t\r\n]*', b'\n', raw)


def fx_scale(raw, pct):
    if pct == 100: return raw
    def f(m):
        v = float(m[2])
        if v < FX_MIN: return m[0]
        return m[1] + (b'%.3f' % (v * pct / 100)) + m[3]
    return _DUR.sub(f, fx_trim(raw))


def fx_has(raw): return any(float(m[2]) >= FX_MIN for m in _DUR.finditer(raw))


def fx_percent(stock, cur):
    """percent that turns stock into cur, None when cur was changed in another way"""
    if cur is None or cur == stock: return 100
    a = [float(m[2]) for m in _DUR.finditer(fx_trim(stock))]
    b = [float(m[2]) for m in _DUR.finditer(cur)]
    s = [(x, y) for x, y in zip(a, b) if x >= FX_MIN]
    if len(a) != len(b) or not s: return None
    p = round(100 * sum(y for _, y in s) / sum(x for x, _ in s))
    for q in (p, p - 1, p + 1):
        if fx_scale(stock, q) == cur: return q
    return None
