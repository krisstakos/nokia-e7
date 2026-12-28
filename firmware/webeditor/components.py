"""ROFS2 'simple mode': group files of a language pack into tickable components.

detect(manifest) -> {'languages': {code: {name, files:[rel], default}}, 'extras': {...}}
plan(manifest, keep_langs, drop_extras) -> list of ROM paths to delete
Language files are recognised by name patterns (see LANG_RULES); anything not matched stays.
"""
import re

LANG_NAMES = {
    1: 'English', 2: 'French', 3: 'German', 4: 'Spanish', 5: 'Italian', 6: 'Swedish', 7: 'Danish',
    8: 'Norwegian', 9: 'Finnish', 10: 'English (US)', 13: 'Portuguese', 14: 'Turkish', 15: 'Icelandic',
    16: 'Russian', 17: 'Hungarian', 18: 'Dutch', 25: 'Czech', 26: 'Slovak', 27: 'Polish', 28: 'Slovenian',
    29: 'Chinese (Taiwan)', 30: 'Chinese (Hong Kong)', 31: 'Chinese (PRC)', 32: 'Japanese', 33: 'Thai',
    37: 'Arabic', 39: 'Tagalog', 42: 'Bulgarian', 44: 'Croatian', 49: 'Estonian', 50: 'Farsi',
    51: 'French (Canada)', 54: 'Greek', 57: 'Hebrew', 58: 'Hindi', 59: 'Indonesian', 67: 'Latvian',
    68: 'Lithuanian', 70: 'Malay', 76: 'Portuguese (Brazil)', 78: 'Romanian', 79: 'Serbian',
    83: 'Spanish (Latin America)', 93: 'Ukrainian', 94: 'Urdu', 96: 'Vietnamese', 102: 'Basque',
    103: 'Galician', 326: 'Malay (APAC)', 327: 'Indonesian (APAC)'}
ISO = {'en': 1, 'fr': 2, 'de': 3, 'es': 4, 'it': 5, 'sv': 6, 'da': 7, 'nb': 8, 'no': 8, 'fi': 9,
       'pt': 13, 'tr': 14, 'ru': 16, 'hu': 17, 'nl': 18, 'cs': 25, 'sk': 26, 'pl': 27, 'sl': 28,
       'el': 54, 'he': 57, 'ar': 37, 'ro': 78, 'uk': 93, 'bg': 42, 'hr': 44, 'et': 49, 'lv': 67, 'lt': 68}
XT9 = {'english': 1, 'french': 2, 'german': 3, 'spanish': 4, 'italian': 5, 'russian': 16,
       'romanian': 78, 'ukrainian': 93, 'turkish': 14, 'dutch': 18, 'portuguese': 13}
SCRIPT = {'cyrillic': {16, 93, 42, 79}, 'greek': {54}, 'arabic': {37}, 'farsi': {50}, 'urdu': {94},
          'hebrew': {57}, 'thai': {33}, 'devanagari': {58}, 'chn': {29, 30, 31}}

LANG_RULES = [
    re.compile(r'\.[ros]0*(\d{2,3})$', re.I),          # .r01 .o0001 ecom .s16
    re.compile(r'(?:^|/)elocl\.(\d{2,3})$', re.I),
    re.compile(r'_(\d{2,3})\.(?:rsc|cfg|r\d+)$', re.I),   # app_keywords_16.cfg
    re.compile(r'/(\d{2,3})/'),                          # xhtml/16/..., rsm/16/...
    re.compile(r'srsf_\w+?_(\d{2,3})\.bin$', re.I),
]
KEEP_ALWAYS = re.compile(r'/(languages|lang|langsw|fwid2)\.txt$', re.I)
EXTRAS = {
    'ms_fonts': ('Microsoft fonts (Arial, Times, Verdana...)',
                 re.compile(r'/fonts/(arial|calibri|cour|georgia|times|verdana)\w*\.ttf$', re.I)),
    'chinese_font': ('Chinese font S60SC_C', re.compile(r'/fonts/s60sc_c\.ttf$', re.I)),
    'unused_scripts': ('Keypad layouts for scripts no installed language uses', None),
}


def files_of(m):
    for d in m['dirs']:
        for f in d['files']:
            if not f.get('hidden'): yield d['path'] + f['name']


def lang_of(path, voices):
    if KEEP_ALWAYS.search(path): return None
    low = path.lower()
    for r in LANG_RULES:
        mm = r.search(path)
        if mm and int(mm.group(1)) in LANG_NAMES: return int(mm.group(1))
    mm = re.search(r'_([a-z]{2})\.qm$', low)
    if mm and mm.group(1) in ISO: return ISO[mm.group(1)]
    mm = re.search(r'xt9(\w+?)\.dll$', low) or re.search(r'/([a-z]+)[^/]*_stub\.sis$', low)
    if mm and mm.group(1) in XT9: return XT9[mm.group(1)]
    for v, c in voices.items():
        if v in low: return c
    return None


def script_langs(path):
    low = path.lower()
    for s, cs in SCRIPT.items():
        if re.search(r'_%s\w*\.rsc$' % s, low): return cs
    return None


def read_languages(txt):
    """languages.txt -> ([codes], default)"""
    codes, default = [], None
    for ln in txt.splitlines():
        p = ln.strip().split(',')
        if p[0].strip().isdigit():
            c = int(p[0]); codes.append(c)
            if len(p) > 1 and p[1].strip().lower() == 'd': default = c
    return codes, default


def write_languages(codes, default):
    return ''.join('%02d%s\r\n' % (c, ',d' if c == default else '') for c in codes).encode()


def detect(paths, languages_txt=''):
    paths = list(paths)
    voices = {}                           # rsm/<n>/speech/hdr/rsmobile_g2p_<voice>.hdr
    for p in paths:
        mm = re.search(r'/rsm/(\d+)/.*_g2p_([a-z]+)\.hdr$', p, re.I)
        if mm: voices[mm.group(2).lower()] = int(mm.group(1))
    listed, default = read_languages(languages_txt)
    langs = {c: {'name': LANG_NAMES.get(c, 'Language %d' % c), 'files': [], 'shared': [],
                 'listed': c in listed, 'default': c == default} for c in listed}
    extras = {k: {'label': lbl, 'files': []} for k, (lbl, _) in EXTRAS.items()}
    for p in paths:
        c = lang_of(p, voices)
        if c is not None:
            langs.setdefault(c, {'name': LANG_NAMES.get(c, '?'), 'files': [], 'shared': [],
                                 'listed': False, 'default': False})['files'].append(p)
            continue
        cs = script_langs(p)
        if cs:
            if cs & set(langs):
                for c in cs & set(langs): langs[c]['shared'].append(p)
            else:
                extras['unused_scripts']['files'].append(p)
            continue
        for k, (_, r) in EXTRAS.items():
            if r and r.search(p): extras[k]['files'].append(p)
    return {'languages': langs, 'extras': extras, 'default': default}


def plan(det, keep, drop_extras):
    """keep: set of language codes; -> sorted list of ROM paths to delete"""
    if not keep: raise ValueError('keep at least one language')
    out = set()
    for c, L in det['languages'].items():
        if c not in keep: out.update(L['files'])
    shared_needed = {p for c in keep for p in det['languages'].get(c, {}).get('shared', [])}
    for c, L in det['languages'].items():
        if c not in keep: out.update(p for p in L['shared'] if p not in shared_needed)
    for k in drop_extras: out.update(det['extras'][k]['files'])
    return sorted(out)


# ------------------------------------------------------------------ apps (hidden from the top ROFS layer)
# Each app is removed by writing *hidden entries* into ROFS3 for its files in the lower layers
# (ROFS1/ROFS2/core). ROFS1 and the core are never rebuilt, and ticking the app again deletes the
# entries. Only things nothing links against are hidden: the .exe, its menu registration, icons,
# install stub, and plugin/engine DLLs whose only importers are hidden too (checked at runtime).
APP_GROUPS = ['Firmware add-ons', 'Media', 'Tools', 'Voice', 'Messaging', 'Home-screen widgets']
APPS = [
    # key, name, group, stems, extra DLL/file name prefixes, note (shown as a warning when set)
    ('fmradio', 'FM Radio', 'Media', ['fmradio'], [], ''),
    ('recorder', 'Recorder', 'Media', ['voicerecorder'], ['gsvoicerecorderplugin'], ''),
    ('videos', 'Videos', 'Media', ['mpxvideoplayer'], [],
     'Other apps may use it to play video clips.'),
    ('videoshare', 'Video sharing (during calls)', 'Media', ['musui'], [], ''),
    ('rss', 'RSS feed viewer', 'Media', ['TFFeedViewer_0x2000C4D1'], [], ''),
    ('calculator', 'Calculator', 'Tools', ['calcsoft'], [], ''),
    ('notes', 'Notes', 'Tools', ['notepad'], [], ''),
    ('filemanager', 'File manager', 'Tools', ['filemanager'], [],
     'Useful for installing .sis files and moving files around.'),
    ('connmgr', 'Connection manager', 'Tools', ['connectionmonitorui'], [], ''),
    ('licences', 'Licences (DRM rights)', 'Tools', ['DRMRightsManager'], [], ''),
    ('speeddial', 'Speed dial', 'Tools', ['speeddial'], [], ''),
    ('search', 'Search (SmartSearch)', 'Firmware add-ons', ['SmartSearch_0x2002AE6C'], [], ''),
    # third-party apps some CFWs add (offered only when present; Delight adds these)
    ('cfw_settings', 'CFW settings app (Delight)', 'Firmware add-ons', ['DelightApp'], [],
     'Switches widget icon sets and other CFW options. Without it those can only be changed by hand.'),
    ('belletv', 'BelleTV', 'Firmware add-ons', ['BelleTV'], [], ''),
    ('changemac', 'ChangeMAC', 'Firmware add-ons', ['ChangeMAC'], [], ''),
    ('closemaps', 'CloseMaps', 'Firmware add-ons', ['CloseMaps'], [], ''),
    ('drawing', 'Drawing', 'Firmware add-ons', ['Drawing'], [], ''),
    ('memspy', 'MemSpy (memory inspector)', 'Firmware add-ons', ['MemSpyUI'], [], ''),
    ('mifeditor', 'MIF editor', 'Firmware add-ons', ['MIFEditor'], [], ''),
    ('numconvert', 'Number converter', 'Firmware add-ons', ['NumConvert'], [], ''),
    ('screengrabber', 'Screen grabber', 'Firmware add-ons', ['ScreenGrabber'], [], ''),
    ('smsthemer', 'SMS themer', 'Firmware add-ons', ['SMSThemer'], [], ''),
    ('switch', 'Switch (Nokia phone-to-phone transfer)', 'Firmware add-ons', ['Switch'], [], ''),
    ('dictionary', 'Dictionary', 'Firmware add-ons', ['MobileDictionary'], [], ''),
    ('about', 'About (Settings > About)', 'Tools', ['about'], [], ''),
    ('slidewizard', 'Slide-open keyboard wizard', 'Tools', ['slidewizard'], [], ''),
    ('voicecmd', 'Voice commands', 'Voice', ['vcommand', 'vcommandmanager', 'vuivoicerecognition', 'vcexecutorapp'], [],
     'Long-pressing the call key will no longer start voice dialling.'),
    ('msgreader', 'Message reader (reads SMS aloud)', 'Voice', ['messagereaderapplication'], [], ''),
    ('email', 'Mail (e-mail / Exchange client)', 'Messaging',
     ['freestyleemailui', 'emailwidgetsettings', 'MailboxCreator'], [],
     'Removes the built-in e-mail app; mail widgets and the mail-setup icon will stop working.'),
    # stock apps that only start when you tap them, and that nothing else needs
    ('onlinesupport', 'Online support (Nokia)', 'Tools', ['onlinesupport'], [], ''),
    ('flashplayer', 'Flash Lite player', 'Media', ['lwplayer'], [], '.swf files will no longer open.'),
    ('sync', 'Sync (SyncML contacts/calendar sync)', 'Tools', ['nsmldssync'], [],
     'Nokia\'s sync servers are gone, but some third-party SyncML servers still work with it.'),
]

# Every other menu registration found in the firmware is listed as "kept", with the reason.
# Removing these would break something, or what depends on them has not been checked.
SYSTEM_APPS = {
    'phoneui': 'Phone (calls).', 'phonebook2': 'Contacts.', 'pbk2serverapp': 'Contacts service.',
    'ccaapp': 'Contact cards.', 'newcontactlauncher': 'Contacts.', 'contactwidget_ccalauncher': 'Contacts widget.',
    'contactwidget_selectcontactapp': 'Contacts widget.', 'mce': 'Messaging.', 'unieditor': 'Message editor.',
    'smsviewer': 'Opens text messages.', 'mmsviewer': 'Opens multimedia messages.', 'notviewer': 'Opens MMS notifications.',
    'audiomessage': 'Messaging: audio messages.', 'pushviewer': 'Service messages, incl. settings sent by operators.',
    'bva': 'Opens business cards (vCards) received in messages.', 'cbsuiapp': 'Cell broadcast (operator/emergency alerts).',
    'vm': 'Voicemail.', 'ussd': 'USSD codes such as balance checks.', 'satui': 'SIM card menu.',
    'videotelui': 'Video calls: an incoming video call would fail.', 'homescreen': 'Home screen.',
    'hsbrowser': 'Home screen.', 'taskswitcher': 'Task switcher.', 'gsapp': 'Settings.', 'profileapp': 'Profiles.',
    'clock': 'Clock and alarms.', 'alarmeditorapp': 'Alarms.', 'calendar': 'Calendar: alarms and reminders use it.',
    'cameraapp': 'Camera: the camera key starts it.', 'glxivwr': 'Image viewer that other apps open pictures with.',
    'glx': 'Photos: other apps open pictures with it.', 'mpx': 'Music player: other apps play audio files with it.',
    'browserng': 'Web browser: other apps open links with it.', 'webappui': 'Runs web widgets (incl. the Store).',
    'widgetui': 'Runs web widgets.', 'javainstaller': 'Installs Java apps.', 'lcdui': 'Runs Java apps.',
    'eswt': 'Runs Java apps.', 'javaapparcserviceclientproxy': 'Runs Java apps.', 'qtappbooster': 'Starts Qt apps.',
    'applicationmanagement': 'Installs and removes apps.', 'peninputserver': 'On-screen keyboard.',
    'peninputsetting': 'On-screen keyboard settings.', 'peninputpredictivesetting': 'Predictive text settings.',
    'schemeapp': 'Opens tel:, sms: and similar links.', 'senduilauncher': '"Send" menus in other apps.',
    'senduiserviceresolver': '"Send" menus in other apps.', 'shareprogressui': '"Share" in other apps.',
    'locsettingsuiserver': 'Positioning settings.', 'wlansniffer': 'Wi-Fi network list used by connection dialogs.',
    'pnpprovisioning': 'Applies settings sent by operators.', 'roapapp': 'DRM licences for protected media.',
    'wmdrmdlaapp': 'DRM licences for protected media.', 'codviewer': 'Downloads (OMA download descriptors).',
    'ddviewer': 'Downloads (OMA download descriptors).', 'devencui': 'Settings > encryption.',
    'mediasettings': 'Media settings.', 'csc': 'Settings.', 'gwidimageselectorapp': 'Picture picker in other apps.',
    'fsmailserver': 'Mail background service (remove "Mail" above instead).',
    'exchangeengineservice': 'Mail background service (remove "Mail" above instead).',
    'vpnpolins': 'Installs VPN policies.', 'voipprovisioningapp': 'Internet-call settings.',
    'iaupdatebitmapcreator': 'Background helper, no icon.', 'bnsprovider': 'Background service, no icon.',
    'ttsmanager': 'Text-to-speech used by other apps.', 'adtupdater': 'Background helper, no icon.',
    'storebridge': 'Listed above under firmware add-ons.', 'settingwizard2': 'Listed above under firmware add-ons.',
}
NOT_CHECKED = 'Not checked: it is not known what else needs it, so it stays.'
# apps people look for that this firmware may not have at all
ABSENT_APPS = [
    ('Nokia Maps', ['maps', 'nokiamaps'],
     'Not in this firmware, so there is nothing to remove. If Maps is on your phone it was installed to C: or E:; '
     'remove it in Settings > Application manager. Its leftovers: the "Maps fix" boot step above, the offline maps '
     'server under Web addresses, and one settings file that does nothing without the app.'),
]


def other_apps(lower_paths, offered_files):
    """menu registrations not offered for removal -> ([(name, reason)], [(absent app, note)])"""
    taken = set(p.lower() for p in offered_files)
    out = []
    for p in lower_paths:
        low = p.lower()
        if not (low.startswith('/private/10003a3f/import/apps/') and low.endswith('_reg.rsc')) or low in taken: continue
        stem = low.rsplit('/', 1)[1][:-8]
        out.append((p.rsplit('/', 1)[1][:-8], SYSTEM_APPS.get(stem, NOT_CHECKED)))
    regs = set(low.rsplit('/', 1)[1][:-8] for low in (p.lower() for p in lower_paths) if low.endswith('_reg.rsc'))
    absent = [(n, note) for n, stems, note in ABSENT_APPS if not regs & set(stems)]
    return sorted(out, key=lambda x: (x[1] == NOT_CHECKED, x[0].lower())), absent

# Reborn CFW's own additions (only offered when the files/script lines exist). 'paths' = regexes on lower-layer paths to hide (files of a menu icon need its
# _reg.rsc via 'stems'); 'edits' = (script path, line) removed from a copy of the script placed in ROFS3,
# which overrides the lower layer's script. A line starting with "if " is removed with its whole block.
SCRIPTS = '/Private/101F80BE/sc/'
EXTRAS_REBORN = [
    dict(key='rb_store_icon', name='Store icon (opens the Reborn Store)', stems=['storebridge'],
         paths=[r'^/private/101f80be/(cf|sc)/storebridge'],
         note='The Store icon in the menu. It opens the Reborn Store widget and installs it if missing.'),
    dict(key='rb_store_install', name='Install the Reborn Store widget on first boot',
         edits=[(SCRIPTS + 'install', 'install "z:\\data\\installs\\Reborn Store.wgz"')], note=''),
    dict(key='rb_updater_install', name='Install the Reborn Updater widget on first boot',
         edits=[(SCRIPTS + 'install', 'install "z:\\data\\installs\\Reborn Updater.wgz"')],
         note='The Updater checks symbuzzer.github.io for new Reborn versions.'),
    dict(key='rb_maps', name='Maps fix (offline map downloads via maploader.de)',
         edits=[(SCRIPTS + 'shadow', 'if c:\\private\\10202be9\\20029c4a.txt')],
         note='Copied to the phone only if missing, so an already-set-up phone keeps it until C: is wiped.'),
    dict(key='rb_mailsetup', name='Settings wizard icon (Reborn: opens mail setup)', stems=['settingwizard2'],
         paths=[r'^/private/101f80be/(cf|sc)/settingwizard2'], note=''),
    dict(key='rb_bookmarks', name='Default bookmarks', paths=[r'^/data/bookmarkimportsample\.txt$'], note=''),
    dict(key='rb_feeds', name='Default news feeds', paths=[r'^/private/1020728e/default_feeds\.xml$'],
         note=''),
    dict(key='rb_backup', name='Backup & Restore installer (in Z:\\data\\installs)',
         paths=[r'^/data/installs/backup&restore\.sis$'], note='Not installed automatically; only the installer file.'),
]



# home-screen widgets that belong to an app (folders under /private/200159c0/install/); hidden with the app
WIDGET_DIR = '/private/200159c0/install/'
# widgets that only work with their app: they are removed with it (and can be removed on their own)
APP_WIDGETS = {
    'fmradio': ['radio_2003482f'],
    'notes': ['noteswidget_2003df4e'],
    'email': ['emailwidget_2001e272', 'emailwidgetmini_2003de75'],
}
# widget templates (not offered on their own) that belong to an app
APP_TEMPLATES = {'rss': ['rsswidget3_2001f587']}
# home-screen widgets offered in the checklist: folder -> name, what it is
WIDGETS = {
    'analogclock_20034882': ('Analogue clock', ''),
    'biganalogueclock_2003de99': ('Big analogue clock', ''),
    'digitalclock_2003489e': ('Digital clock', ''),
    'flipclock_2003e247': ('Flip clock', ''),
    'mechanicclock_2003e246': ('Mechanical clock', ''),
    'bluetoothwidget_20034835': ('Bluetooth switch', ''),
    'cellulartoggle_2003e033': ('Mobile data switch', ''),
    'networkmode_20034833': ('Network mode switch', '2G/3G/dual mode.'),
    'offline_2003debd': ('Offline profile switch', ''),
    'silent_2003df5c': ('Silent profile switch', ''),
    'wlan_2003a682': ('WLAN (Wi-Fi) widget', 'Shows and searches Wi-Fi networks.'),
    'mobiledatatracker_2003df2c': ('Mobile data tracker', 'Counts mobile data use.'),
    'contact_2003485e': ('Contact', 'One contact.'),
    'contactfavorites_200348d6': ('Favourite contacts', ''),
    'gallery_2003e150': ('Photos', 'Slides through your photos.'),
    'musicwidget_10207c18': ('Music player', ''),
    'smallmusicwidget_2003DE89': ('Music player (small)', ''),
    'organizer_2001f481': ('Calendar', ''),
    'organizer_2001f48d': ('Calendar (large)', ''),
    'profileswidget_20034713': ('Profiles', ''),
    'vbsingle_20034720': ('Web bookmark', 'One web page shortcut.'),
    'noteswidget_2003df4e': ('Notes', ''),
    'radio_2003482f': ('FM Radio', ''),
    'emailwidget_2001e272': ('Mail', ''),
    'emailwidgetmini_2003de75': ('Mail (small)', ''),
}


def widget_app(folder):
    return next((k for k, ws in APP_WIDGETS.items() if folder in ws), None)


def is_widget_path(p):
    return p.lower().startswith(WIDGET_DIR)


def app_candidates(lower_paths):
    """-> {key: {'name','group','note','files':[path], 'dlls':{dllbase: path}, 'exes': set(basenames)}}"""
    out = {}
    for key, name, group, stems, extra, note in APPS:
        st = [s.lower() for s in stems]
        ex = [e.lower() for e in extra]
        files, dlls, exes = [], {}, set()
        for p in lower_paths:
            low = p.lower()
            d, _, base = low.rpartition('/')
            stem = base.rsplit('.', 1)[0]
            ext = base.rsplit('.', 1)[-1] if '.' in base else ''
            hit = False
            if d == '/private/10003a3f/import/apps': hit = any(base == s + '_reg.rsc' for s in st)
            elif d == '/sys/bin':
                if ext == 'exe' and stem in st: hit = True; exes.add(base)
                elif ext == 'dll' and (any(stem.startswith(s) for s in st) or stem in ex):
                    dlls[stem] = p; continue
            elif d == '/resource/apps': hit = any(stem.startswith(s) for s in st) and ext in ('mif', 'mbm', 'rsc') \
                    or any(stem == e for e in ex)
            elif d == '/system/install': hit = any(stem.startswith(s) for s in st) and base.endswith('_stub.sis')
            if hit: files.append(p)
        wl = [WIDGET_DIR + w.lower() + '/' for w in APP_TEMPLATES.get(key, [])]
        if wl: files += [p for p in lower_paths if any(p.lower().startswith(w) for w in wl)]
        if any(p.lower().startswith('/private/10003a3f/import/apps/') for p in files):
            out[key] = {'name': name, 'group': group, 'note': note, 'files': files, 'dlls': dlls, 'exes': exes, 'edits': []}
    for w, (name, info) in WIDGETS.items():
        mf = WIDGET_DIR + w.lower() + '/hsps/00/manifest.dat'
        files = [p for p in lower_paths if p.lower() == mf]
        if files:
            app = widget_app(w)
            out['w_' + w.lower()] = {'name': name, 'group': 'Home-screen widgets', 'note': '', 'files': files,
                                     'dlls': {}, 'exes': set(), 'edits': [], 'widget': True, 'app': app,
                                     'info': (info + ' ' if info else '') + 'Hiding it takes it out of the "Add widget" list.'}
    for e in EXTRAS_REBORN:
        files, exes = [], set()
        for st in e.get('stems', []):
            c = _stem_files(st, lower_paths)
            files += c[0]; exes |= c[1]
        for rx in e.get('paths', []):
            files += [p for p in lower_paths if re.search(rx, p, re.I) and p not in files]
        if not files and not e.get('edits'): continue
        if e.get('stems') and not any(p.lower().startswith('/private/10003a3f/import/apps/') for p in files): continue
        out[e['key']] = {'name': e['name'], 'group': 'Firmware add-ons', 'note': e['note'], 'files': files,
                         'dlls': {}, 'exes': exes, 'edits': list(e.get('edits', []))}
    return out


def _stem_files(stem, lower_paths):
    s = stem.lower(); files, exes = [], set()
    for p in lower_paths:
        d, _, base = p.lower().rpartition('/')
        st, ext = base.rsplit('.', 1) if '.' in base else (base, '')
        if (d == '/private/10003a3f/import/apps' and base == s + '_reg.rsc') or \
           (d == '/sys/bin' and ext == 'exe' and st == s) or \
           (d == '/resource/apps' and st.startswith(s) and ext in ('mif', 'mbm', 'rsc')) or \
           (d == '/system/install' and st.startswith(s) and base.endswith('_stub.sis')):
            files.append(p)
            if d == '/sys/bin': exes.add(base)
    return files, exes


def script_lines(text):
    return text.replace('\r\n', '\n').split('\n')


def edit_script(text, remove):
    """remove lines (matched stripped, case-insensitive); an 'if' line takes its block up to the matching endif"""
    rm = set(r.strip().lower() for r in remove)
    out, lines, i = [], script_lines(text), 0
    while i < len(lines):
        ln = lines[i]
        if ln.strip().lower() in rm:
            if ln.strip().lower().startswith('if '):
                depth = 0
                while i < len(lines):
                    t = lines[i].strip().lower()
                    if t.startswith('if '): depth += 1
                    elif t == 'endif':
                        depth -= 1
                        if depth == 0: break
                    i += 1
            i += 1; continue
        out.append(ln); i += 1
    return '\n'.join(out)


def has_line(text, line):
    return any(l.strip().lower() == line.strip().lower() for l in script_lines(text))


def app_targets(cand, imports):
    """imports: {dllbase: set(importer basenames)}. Adds a DLL only when every importer is hidden too.
    -> (paths to hide, [kept dll names])"""
    hidden = set(cand['exes'])
    dlls = dict(cand['dlls'])
    changed = True
    chosen = {}
    while changed:                      # DLLs used only by other DLLs of the same app
        changed = False
        for b, p in list(dlls.items()):
            if imports.get(b, set()) <= hidden:
                chosen[b] = p; hidden.add(b + '.dll'); del dlls[b]; changed = True
    paths = list(cand['files']) + list(chosen.values())
    paths += ['/resource/plugins/%s.rsc' % b for b in chosen]   # ECOM registration (often in the core)
    return paths, sorted(dlls)


# ------------------------------------------------------------------ web addresses set by the firmware author
# Any address whose host is not a stock/standard one counts as set by the firmware author. Stock hosts seen in
# the 111.040 ROFS1 of both Reborn and Delight: XML namespaces, Nokia test/operator values, search plugins.
STOCK_HOSTS = re.compile(r'(^|\.)(nokia\.com|nokia-boston\.com|ovi\.com|nokia\.net|w3\.org|eclipse\.org|'
                         r'symbianfoundation\.org|symbian\.(com|org)|openmobilealliance\.org|wapforum\.org|'
                         r'vodafone\.com|realnetworks\.com|mobilesearch\.com|nrsec\.com|censusdiggins\.com|'
                         r'baidu\.com|soso\.com|google\.com|yandex\.ru|xmlsoap\.org|apple\.com|'
                         r'jil\.org|apache\.org|ntt\.co\.jp|openssl\.org|microsoft\.com|'
                         r'example\.(com|org)|localhost|127\.0\.0\.1|10\.\d+\.\d+\.\d+|192\.168\.\d+\.\d+|'
                         r'172\.(1[6-9]|2\d|3[01])\.\d+\.\d+)$', re.I)
URL_RX = re.compile(r'https?://[^\s"\'<>\\,;\x00]+', re.I)
URL_FILES = re.compile(r'\.(txt|htm|html|xml|wgz)$', re.I)
URL_LABELS = [
    (r'/homepage/?$', 'Browser home page', ''),
    (r'/conntest/?$', 'Connection test', 'Opened to check that the internet connection works.'),
    (r'/uaprof/', 'Device profile sent to websites (UAProf)', 'Tells websites what the phone can display.'),
    (r'/dummy/?$', 'Stand-in for dead Nokia/Ovi services',
     'Old Nokia service addresses point here so they answer quickly instead of hanging.'),
    (r'/store/?$', 'Reborn Store (third-party app store)',
     'Opened by the Store widget. The page forwards to avalibeyaz.com, which serves the apps over plain HTTP.'),
    (r'/update/', 'Reborn Updater page', 'Checks for new Reborn versions.'),
    (r'maploader|/map5/?$', 'Offline maps server', 'Where Nokia Maps downloads offline maps (community mirror).'),
    (r'/tts/?$', 'Text-to-speech voices download page', ''),
    (r'/y/?$', 'YouTube alternative page', ''),
    (r'/rss/reborncfw$', 'News feed: Reborn CFW Telegram channel', 'Default feed in the browser\'s news reader.'),
    (r'/rss/symbiannews$', 'News feed: Symbian News Telegram channel', 'Default feed in the browser\'s news reader.'),
    (r'reborncfw/?$', 'Reborn CFW website (bookmark)', ''),
    (r'raw\.githubusercontent\.com', 'File fetched from GitHub', ''),
]


FILE_LABELS = [   # fallback label from the file the address is in
    (r'bookmarkimportsample', 'Bookmark', 'One of the default browser bookmarks.'),
    (r'browser_trust_policy', 'Trusted site for web widgets', 'Widgets from this site get full device access.'),
    (r'factorydmprofiles', 'Device-management server', ''),
    (r'default_feeds', 'News feed', "Default feed in the browser's news reader."),
    (r'/private/10202be9/', 'Setting', 'A system setting (central repository).'),
    (r'2002ae6c', 'Search app setting', ''),
    (r'mobilesearch', 'Search provider', ''),
]


def url_label(u, files=()):
    for rx, label, hint in URL_LABELS:
        if re.search(rx, u, re.I): return label, hint
    for rx, label, hint in FILE_LABELS:
        if files and all(re.search(rx, f, re.I) for f in files): return '%s: %s' % (label, url_host(u)), hint
    return url_host(u) or u, ''


def url_host(u):
    m = re.match(r'https?://([^/:?#]+)', u, re.I)
    return m.group(1).lower() if m else ''


def urls_in(text):
    return [u for u in URL_RX.findall(text) if url_host(u) and not STOCK_HOSTS.search(url_host(u))]


def replace_urls(text, edits):
    return URL_RX.sub(lambda m: edits.get(m.group(0), m.group(0)), text)


def valid_url(u):
    return bool(re.fullmatch(r'https?://[^\s"\'<>\\,\x00]{1,400}', u or ''))


# ---------------------------------------------------------------- "Blank" / "Delete" safety policy
# Blank  = the setting keeps a well-formed address, but it points at the phone itself. Nothing is
#          listening there, so the request is refused at once and no data leaves the phone.
# Delete = the entry is removed from a list (a bookmark line, a news-feed entry).
# A row offers a mode only when we know the caller survives it. Settings are never emptied or
# removed: apps read them at start-up, and a missing or empty value takes them down paths
# (KErrNotFound, malformed address) that stock firmware never exercised.
BLANK_URL = 'http://127.0.0.1/'

# Central-repository file UID -> (group id, label, hint). The owners were found by searching the
# decompressed ROFS1 binaries for each UID, or read from the operator values in the same file.
_DEAD = ('The original Nokia/Ovi server for this is gone. Any address here only decides how fast '
         'the request fails.')
CENREP_SERVICES = {
    '10008d39': ('homepage', 'Browser home page', 'The page the browser opens first.'),
    '2000f8aa': ('homepage', 'Browser home page', 'The page the browser opens first.'),
    '10282ec7': ('conntest', 'Wi-Fi internet check',
                 'Opened after joining a Wi-Fi network to check that it reaches the internet. It must answer '
                 '"200 OK", or every network looks offline and hotspot-login pages may pop up.'),
    '101f8731': ('uaprof', 'Device profile sent to websites (UAProf)',
                 'Sent as a label in every browser request so sites can look up what the phone can display. '
                 'The phone never opens it; sites that fail to fetch it use the browser name instead.'),
    '101ffb51': ('cwm', 'Comes With Music (Nokia music subscription)', _DEAD),
    '101ffcdc': ('musicstore', 'Music player: operator music store link', _DEAD),
    '2000b111': ('email', 'Email: Nokia Messaging / Exchange services', _DEAD),
    '20012bfa': ('email', 'Email: Nokia Messaging / Exchange services', _DEAD),
    '20016c06': ('email', 'Email: Nokia Messaging / Exchange services', _DEAD),
    '20021367': ('email', 'Email: Nokia Messaging / Exchange services', _DEAD),
    '2001e321': ('account', 'Nokia account creation', _DEAD),
    '2002bc4c': ('dm', 'Device-management notifications', _DEAD),
    '2000e550': ('nokiasvc', 'Other Nokia service (owner unknown)', _DEAD),
    '2000e59a': ('operator', 'Operator-only settings (AT&T, T-Mobile)',
                 'Only used with those US operators\' SIM cards. ' + _DEAD),
    '2001fe02': ('operator', 'Operator-only settings (AT&T, T-Mobile)',
                 'Only used with those US operators\' SIM cards. ' + _DEAD),
    '2002dc8b': ('operator', 'Operator-only settings (AT&T, T-Mobile)',
                 'Only used with those US operators\' SIM cards. ' + _DEAD),
    '2003dea7': ('operator', 'Operator-only settings (AT&T, T-Mobile)',
                 'Only used with those US operators\' SIM cards. ' + _DEAD),
}
# a dead service only ever gets an error back (the stand-in page is HTML that no service can parse),
# so pointing it at the phone itself swaps one error for a faster one
_BLANK_DEAD = ('blank',)
_NO_EMPTY = 'Delete is not offered: apps read this setting when they start, and an empty one could stop them.'
SAFE_MODES = {   # group -> (modes besides keep/custom, why the others are not offered)
    'cwm': (_BLANK_DEAD, _NO_EMPTY), 'musicstore': (_BLANK_DEAD, _NO_EMPTY), 'email': (_BLANK_DEAD, _NO_EMPTY),
    'account': (_BLANK_DEAD, _NO_EMPTY), 'dm': (_BLANK_DEAD, _NO_EMPTY), 'nokiasvc': (_BLANK_DEAD, _NO_EMPTY),
    'operator': (_BLANK_DEAD, _NO_EMPTY),
    'uaprof': (('blank',), 'Delete is not offered: the browser reads this setting for every page.'),
    'conntest': ((), 'Blank and Delete are not offered: this check must get a real "200 OK" answer, or every '
                     'Wi-Fi network looks offline.'),
    'homepage': ((), 'Blank and Delete are not offered: the browser would open on an error page. '
                     'Type another address instead.'),
    'bookmark': (('delete',), 'Blank is not offered: a bookmark to nowhere is just a broken bookmark. '
                              'Delete removes it from the default list instead.'),
    'feed': (('delete',), 'Blank is not offered: the news reader would show a failing feed. '
                          'Delete removes it from the default feed list instead.'),
    'setting': ((), 'Blank and Delete are not offered: it is not known which program reads this setting.'),
    'page': ((), 'Blank and Delete are not offered: a page or widget that opens this address would stop '
                 'working. Remove the app above instead, or type another address.'),
}


def url_group(path):
    """-> (group id, label or None, hint) for one file holding a firmware-author URL"""
    p = path.lower()
    m = re.search(r'/private/10202be9/([0-9a-f]{8})\.txt$', p)
    if m:
        return CENREP_SERVICES.get(m.group(1), ('setting', None, ''))
    if p.endswith('/bookmarkimportsample.txt'): return 'bookmark', None, ''
    if p.endswith('/default_feeds.xml'): return 'feed', None, ''
    return 'page', None, ''


def url_modes(group):
    extra, why = SAFE_MODES.get(group, ((), ''))
    return ['keep', 'custom'] + list(extra), why


def delete_url(text, url, group):
    """remove the list entry holding url; None if the file does not look as expected"""
    if group == 'bookmark':           # CSV: Item,<name>,,<url>,...  (match the whole field: urls share prefixes)
        lines = text.split('\n')
        keep = [ln for ln in lines if ',%s,' % url not in ln]
        return '\n'.join(keep) if len(keep) < len(lines) else None
    if group == 'feed':
        rx = re.compile(r'[ \t]*<(?:\w+:)?outline\b[^<>]*?["\']' + re.escape(url) + r'["\'][^<>]*/>[ \t]*\n?')
        out, n = rx.subn('', text)
        return out if n else None
    return None


# hover explanations: what it is / what unticking does
APP_INFO = {
    'fmradio': 'FM Radio app (needs headphones as antenna). Unticked: the app, its widget data and its Settings entry are hidden.',
    'recorder': 'Voice Recorder app for memos and call recording. Unticked: app and its Settings page are hidden.',
    'videos': 'Videos app (video library + player). Unticked: the app icon goes away; Gallery may lose in-app video playback.',
    'videoshare': 'Live video sharing during a call (needs 3G + operator support, effectively dead). Safe to remove.',
    'rss': 'Viewer that opens RSS feed items from the browser\'s news reader. Unticked: feed items cannot be opened in it.',
    'calculator': 'Calculator app. Unticked: the icon and app are hidden.',
    'notes': 'Notes app (plain text notes). Unticked: icon and app hidden; existing notes stay on C: but cannot be opened.',
    'filemanager': 'File manager for browsing C:/E:/F:, installing .sis files and moving files. Most people keep it.',
    'connmgr': 'Connection manager: shows and closes active data connections. Unticked: icon hidden.',
    'licences': 'Licences: manages DRM rights for purchased music/videos. Rarely needed today.',
    'speeddial': 'Speed dial setup (assign contacts to number keys) and its Settings page.',
    'search': 'SmartSearch: third-party search app the CFW adds (searches the phone and the web).',
    'cfw_settings': 'The CFW\'s own settings app (Delight: switches widget icon sets between Delight, FP2 and original, and other tweaks). Unticked: the icon is hidden.',
    'belletv': 'Third-party TV streaming app added by the CFW. Unticked: the icon and app are hidden.',
    'changemac': 'Tool that changes the Wi-Fi MAC address. Unticked: hidden.',
    'closemaps': 'Small tool that closes Nokia Maps completely (frees memory). Unticked: hidden.',
    'drawing': 'Simple drawing app. Unticked: hidden.',
    'memspy': 'MemSpy: Nokia developer tool showing memory, threads and heaps. Unticked: the app is hidden.',
    'mifeditor': 'Editor for .mif icon files. Unticked: hidden.',
    'numconvert': 'Converter between number systems (dec/hex/bin). Unticked: hidden.',
    'screengrabber': 'Screen grabber: takes screenshots with a key press. Unticked: hidden.',
    'smsthemer': 'Changes the look of the messaging app. Unticked: hidden.',
    'switch': 'Nokia Switch: copies contacts and data from another phone. Unticked: hidden.',
    'dictionary': 'Offline dictionary app. Unticked: hidden.',
    'voicecmd': 'Voice commands and voice dialling (long press of the call key).',
    'msgreader': 'Message reader: reads incoming text messages aloud.',
    'email': 'Built-in Mail app (Exchange/IMAP/POP), its widget settings and the mailbox setup wizard.',
    'rb_store_icon': 'The "Store" menu icon. Reborn replaced Nokia\'s store launcher with a script that opens the Reborn Store widget (a third-party store at avalibeyaz.com). Unticked: icon and script are hidden.',
    'rb_store_install': 'On the first boot after flashing, Reborn installs the Reborn Store widget. Unticked: that line is removed from the boot script (z:\\private\\101f80be\\sc\\install), the widget is not installed.',
    'rb_updater_install': 'On the first boot, Reborn installs the Reborn Updater widget, which checks symbuzzer.github.io for new firmware. Unticked: not installed.',
    'rb_maps': 'Boot script copies a settings file to C: that makes Nokia Maps download offline maps from maploader.de (Nokia\'s server is gone). Unticked: the copy step is removed; Maps offline downloads will not work. The address itself can be changed under Web addresses.',
    'rb_mailsetup': 'Reborn turned the old "Settings wizard" icon into a shortcut that starts the mailbox setup (MailboxCreator). Unticked: the icon is hidden.',
    'rb_bookmarks': 'Bookmarks file (Z:\\data\\BookmarkImportSample.txt) the browser imports on first use; the CFW author filled it with their own links (see Web addresses). Unticked: the browser starts with no default bookmarks.',
    'rb_feeds': 'Default feeds in the browser\'s news reader (Private\\1020728E\\default_feeds.xml), chosen by the CFW author (see Web addresses). Unticked: no default feeds.',
    'rb_backup': 'Installer file Backup&Restore.sis kept in Z:\\data\\installs so you can install it yourself. It is not installed automatically. Unticked: the file is hidden.',
    'onlinesupport': 'Nokia Online Support: opened Nokia\'s support site, which is gone. Unticked: icon and app hidden.',
    'flashplayer': 'Flash Lite player for .swf files and Flash games. Unticked: icon hidden and .swf files no longer open.',
    'sync': 'Sync: synchronises contacts, calendar and notes with a SyncML server. Unticked: icon and app hidden.',
    'about': 'About: shows software/legal info (Settings > About phone). Unticked: app and its Settings page hidden.',
    'slidewizard': 'Wizard that asks what to do when the keyboard slides open (e.g. unlock, open an app). Unticked: no prompt.',
    '_orig': 'Hidden by the firmware author in ROFS3. Ticked = bring it back (removes the author\'s hide markers).',
}


# ------------------------------------------------------------------ CFW identity and built-in (not optional) mods
def cfw_name(top_paths, all_paths, customersw=''):
    low = {p.lower() for p in all_paths}
    if any(p.lower() == '/resource/versions/reborn.txt' for p in top_paths) or '/sys/bin/rebornstarter.exe' in low:
        return 'Reborn CFW'
    if '/sys/bin/delight.exe' in low or '/sys/bin/delightapp.exe' in low:
        return 'Delight'
    first = re.split(r'\\n|\n', customersw or '')[0].strip()
    if first and not re.match(r'(created with )?nokiacooker', first, re.I):
        return re.sub(r'\s+by\s+.*$', '', first)[:40]
    return ''


# (name, text, required path regexes on all lower+top paths, optional (path, substring) that must be in that file)
BUILTIN = [
    ('Installing unsigned apps',
     'The installer policy (Z:\\system\\data\\swipolicy.ini) lets any app install without a Nokia signature and be granted every capability, including TCB, AllFiles and DRM, with a patched installserver.exe. This is the main point of a CFW; it also means a malicious .sis can do anything, so only install apps you trust.',
     [r'^/system/data/swipolicy\.ini$'], ('/system/data/swipolicy.ini', 'allowunsigned = true')),
    ('Modern HTTPS',
     'New ssl.dll + mbedtls.dll (system TLS) and javannssl.dll (Java), plus root certificates (cacert.pem) copied to C: on first boot. Without them the browser and apps cannot open today\'s HTTPS sites.',
     [r'^/sys/bin/mbedtls\.dll$'], None),
    ('Boot script engine',
     'starter.exe / rebornstarter.exe run the scripts in Z:\\private\\101f80be\\sc at every boot (copy certificates and the maps setting, clean old store data, first-boot installs). The options above edit or skip parts of those scripts.',
     [r'^/private/101f80be/sc/'], None),
    ('Nokia services redirected',
     'Settings files point dead Nokia/Ovi addresses to the CFW\'s pages so they fail fast instead of hanging. You can change the addresses under Web addresses.',
     [r'^/private/10202be9/.*\.txt$', r'^/private/101f80be/sc/'], None),
    ('Version labels in ROFS3',
     'reborn.txt, customersw.txt and fwid3.txt. The boot script shows "ROFS3 ERROR !!!" if reborn.txt is missing, so they are kept.',
     [r'^/resource/versions/reborn\.txt$'], None),
    ('RomPatcher+ patches at boot',
     'RomPatcher+ with {patches} patches in Z:\\data\\Patches (0RPAutoStart.exe / RPPAuto.exe apply the ones switched on at every boot): unlocked FM transmitter time, louder speaker, CPU and memory display, Open4All, install-server patches and more. Turn single patches on or off in the RomPatcher+ app on the phone.',
     [r'^/sys/bin/0rpautostart\.exe$'], None),
    ('Widget icon sets',
     'Three sets of home-screen widget icons (Z:\\data\\delight, \\FP2, \\original), picked in the CFW settings app.',
     [r'^/data/delight/'], None),
    ('Backup / restore scripts',
     'BackCMD.exe / RestCMD.exe run BackCmd.txt / RestCmd.txt (based on the xCape scripts) to back up and restore settings to the memory card.',
     [r'^/sys/bin/backcmd\.exe$'], None),
]


def builtin_mods(paths, read):
    """paths: every lower+top path; read(path) -> text or None. -> [(name, text)] for the mods present."""
    out = []
    for name, text, req, contains in BUILTIN:
        if not all(any(re.search(rx, p, re.I) for p in paths) for rx in req): continue
        if contains:
            t = read(contains[0]) or ''
            if contains[1] not in re.sub(r'[ \t]+', ' ', t.lower()): continue
        n = sum(1 for p in paths if re.match(r'^/data/patches/.*\.rmp$', p, re.I))
        out.append((name, text.replace('{patches}', str(n))))
    return out


# ------------------------------------------------------------------ menu layout (matrix menu default content)
# The menu shows every <menu:application> in this layout, even for an app that is gone. A removed app's
# entry is therefore also taken out of an edited copy of the layout in the top layer. The phone reads the
# layout only when its own copy on C: is reset (*#7780# restore factory settings, or a full flash).
MENU_XML = '/private/200113dd/content/matrixmenudata.xml'
_MENU_APP = re.compile(r'(?:[ \t]*<!--[^\n]*-->[ \t]*\r?\n)?[ \t]*<menu:application\s+uid="(0x[0-9a-fA-F]+)"[^>]*/>[ \t]*\r?\n')


def menu_uids(text):
    return set(int(u, 16) for u in re.findall(r'<menu:application\s+uid="(0x[0-9a-fA-F]+)"', text))


def menu_remove(text, uids):
    """drop the <menu:application> entries (and the comment line naming each) for these app UIDs"""
    return _MENU_APP.sub(lambda mo: '' if int(mo.group(1), 16) in uids else mo.group(0), text)


# ------------------------------------------------------------------ one-time app-list refresh (Reborn boot scripts)
# Adds a block to an edited copy of Reborn's 'clean' boot script: on the first boot after flashing it deletes
# the phone's saved app list (AppArc cache) and leaves a marker on C: so it never runs again. A new marker name
# makes it run once more on the next flash.
APPLIST_SCRIPT = SCRIPTS + 'clean'
APPLIST_MARKER_DIR = '/data/shadow/c/'
_APPLIST_IF = re.compile(r'^if c:\\system\\data\\(applistreset\w*)\s*$', re.I | re.M)


def applist_marker(text):
    mo = _APPLIST_IF.search(text or '')
    return mo.group(1) if mo else None


def widget_c_dir(manifest_text):
    """the folder the home screen installs a ROM widget into on C: (themes\\<interface>\\<provider>\\<config>\\<version>\\)"""
    g = lambda k: (re.search(r'<%s>\s*([^<]*?)\s*</%s>' % (k, k), manifest_text) or [None, ''])[1]
    try:
        i, p, c = (int(g(k), 16) for k in ('interfaceuid', 'provideruid', 'configurationuid'))
    except ValueError:
        return None
    v = g('version')
    if not re.fullmatch(r'[0-9][0-9.]*', v): return None
    return 'c:\\private\\200159c0\\themes\\%d\\%d\\%d\\%s\\' % (i, p, c, v)


def applist_add(text, marker, rm_dirs=()):
    nl = '\r\n' if '\r\n' in text else '\n'
    block = nl.join(['if c:\\system\\data\\' + marker, 'else',
                     ' rm c:\\private\\10003a3f\\AppsListCache\\AppsList.bin',
                     ' rm c:\\private\\10003a3f\\AppsListCache\\AppsList_Backup.bin'] +
                    [' rm ' + d for d in rm_dirs] + [
                     ' cp z:\\data\\shadow\\c\\' + marker + ' c:\\system\\data\\', 'endif']) + nl
    lines = text.split(nl)
    for i, ln in enumerate(lines):          # before the hand-over to the next script, so it always runs
        if ln.strip().lower().startswith('cmd '):
            return nl.join(lines[:i]) + nl + block + nl.join(lines[i:])
    return text + ('' if text.endswith(nl) else nl) + block


# Network tuning: TCP buffer sizes in an edited copy of the TCP/IP stack's settings file (read at boot)
TCPIP_INI = '/private/101f7989/esock/tcpip.ini'
TCP_TUNE = {   # key -> (ini name, tuned value, label)
    'send': ('tcp_send_buf', 65536, 'Upload buffer 64 KB (stock 32 KB): faster uploads (photos, files, sending)'),
    'recv': ('tcp_recv_buf', 262144, 'Download buffer 256 KB (stock 128 KB): helps only for far-away servers and slow mobile links'),
}


def tcp_values(text):
    """{ini name: int} of the [tcp] section"""
    out, sec = {}, None
    for ln in text.splitlines():
        s = ln.strip()
        if s.startswith('['): sec = s.strip('[]').strip().lower(); continue
        if sec == 'tcp' and '=' in s and not s.startswith('//'):
            k, v = s.split('=', 1)
            try: out[k.strip().lower()] = int(v.strip())
            except ValueError: pass
    return out


def tcp_set(text, vals):
    """text with the [tcp] values in vals ({ini name: int}) set, added at the end of [tcp] when missing"""
    lines = text.splitlines()
    sec, left, end = None, dict(vals), None
    for i, ln in enumerate(lines):
        s = ln.strip()
        if s.startswith('['):
            if sec == 'tcp': end = i
            sec = s.strip('[]').strip().lower(); continue
        if sec == 'tcp' and '=' in s and not s.startswith('//'):
            k = s.split('=', 1)[0].strip().lower()
            if k in left: lines[i] = '%s= %d' % (k, left.pop(k))
    if sec == 'tcp' and end is None: end = len(lines)
    while end and end > 0 and not lines[end - 1].strip(): end -= 1
    if left:
        if end is None: lines += ['', '[tcp]']; end = len(lines)
        lines[end:end] = ['%s= %d' % kv for kv in left.items()]
    return '\n'.join(lines) + '\n'


# Newer Wi-Fi chip driver: Nokia's January 2013 "WLAN Utilities" fix (v10.01(3), Belle Refresh: C6-01, C7, E7, N8,
# X7, E6, Oro), firmware Rev 6.1.1.116 instead of 6.1.0.100. Nokia installed it on C:; a copy in ROFS3 overrides the core one.
WLAN_PDD = '/sys/bin/wlanpdd.pdd'
WLAN_ASSET = 'wlanpdd_6.1.1.116.pdd'
WLAN_MD5 = '0ef68dbc5444337832d0181789c39a96'
WLAN_INFO = ('Nokia\'s 2013 Wi-Fi bug fix (WLAN Utilities v10.01(3) for Belle Refresh): Wi-Fi chip software Rev 6.1.1.116 '
             'instead of the firmware\'s 6.1.0.100. It fixed connection problems with some access points.')


# Memory settings from Delight: the out-of-memory monitors free memory earlier and keep more of it free
MEM_OPTS = {   # key -> (rom path, asset, md5, label, info)
    'goom': ('/private/10207218/goomconfig.xml', 'goomconfig_delight.xml', 'b941c3cfe429b8c0504c0d8396603cec',
             'Graphics memory: keep 20 MB free (firmware: 10 MB)',
             'Delight\'s graphics out-of-memory settings: start freeing graphics memory below 4 MB and free up to 20 MB '
             '(firmware: 3.6 MB / 10 MB; camera, music player, Photos and Flash get more too). Fewer white screens and '
             '"out of memory" errors in the browser, camera and Photos; background apps that use graphics are closed sooner.'),
    'oom': ('/private/10207218/oomconfig.xml', 'oomconfig_delight.xml', '904474facbe6884837cba6aa38589f7a',
            'RAM: keep 16 MB free (firmware: 4.9 MB)',
            'Delight\'s out-of-memory settings: close background apps when free RAM drops below 4 MB, until 16 MB is free '
            '(firmware: 3.6 MB / 4.9 MB); the browser, Photos and games ask for 16-24 MB. The app in front stays smoother; '
            'apps left in the background are closed sooner.'),
}


# MMS off (ROFS3 only). Two independent levers, each an edited copy of a lower-layer file:
#  - MMS engine settings (cenrep 0x100058DB, KCRUidMMSEngine): receiving mode in the home network (key 0x15,
#    KMmsEngineReceivingModeHome) and abroad (0x14, ...Foreign) set to 4 = Reject (1 automatic, 2 manual,
#    3 postpone; TMmsReceivingMode in mmsconst.h, keys from mmsengine_100058DB.crml). The firmware has 1 / 2.
#  - Feature manager flag KFeatureIdMMS (uid 0xF4, s60features.xml) cleared in a copy of features.dat: apps that ask
#    the feature manager at run time stop offering MMS (sending, MMS settings, "send via" MMS).
MMS_CENREP = '/private/10202be9/100058db.txt'
MMS_RECV_KEYS = {0x15: 'home', 0x14: 'abroad'}
MMS_REJECT = 4
FEATURES_DAT = '/private/10205054/features.dat'
KFEATURE_MMS = 0xF4
MMS_INFO = {
    'reject': 'Sets "Multimedia retrieval" to Off, at home and abroad (firmware: automatic at home, manual abroad), in an '
              'edited copy of the MMS engine settings Z:\\private\\10202be9\\100058db.txt in ROFS3. Incoming MMS are '
              'refused instead of downloaded over mobile data. This is the default: it applies to a phone whose MMS '
              'settings were never saved on C:, i.e. after a full flash or *#7370#. You can still turn retrieval back on '
              'in Messaging > Settings > Multimedia message.',
    'feature': 'Clears the MMS feature flag (KFeatureIdMMS, 0xF4) in a copy of the feature list Z:\\private\\10205054\\'
               'features.dat in ROFS3. Messaging and the "Send" menus that check this flag stop offering MMS, so a message '
               'with a picture, or a long one, is not silently turned into an MMS. Parts built with MMS compiled in may '
               'still show it. WARNING: a phone flashed with this and the other two MMS options (2026-12-15) did not boot; '
               'this one is the main suspect (the feature manager reads features.dat at boot). Leave it off.',
}


def mms_cenrep_set(text, value_for):
    """text of a cenrep .txt with each key in value_for ({key: int}) set; None when a key is missing"""
    lines, left = text.split('\n'), dict(value_for)
    for i, ln in enumerate(lines):
        p = ln.split()
        if len(p) >= 3 and p[1] == 'int':
            try: k = int(p[0], 16)
            except ValueError: continue
            if k in left:
                p[2] = str(left.pop(k))
                lines[i] = ' '.join(p)
    return None if left else '\n'.join(lines)


def mms_cenrep_values(text):
    """{key: int} of the MMS_RECV_KEYS in a cenrep .txt"""
    out = {}
    for ln in text.split('\n'):
        p = ln.split()
        if len(p) >= 3 and p[1] == 'int':
            try: k, v = int(p[0], 16), int(p[2])
            except ValueError: continue
            if k in MMS_RECV_KEYS: out[k] = v
    return out


def features_parse(b):
    """features.dat -> (entries [(uid, status, data)], default ranges [(lo, hi)]); ValueError on anything unexpected"""
    import struct
    if len(b) < 16 or b[:4] != b'feat' or struct.unpack_from('<H', b, 4)[0] != 1:
        raise ValueError('not a version 1 features.dat')
    n, nd = struct.unpack_from('<II', b, 8)
    if len(b) != 16 + 12 * n + 8 * nd:
        raise ValueError('features.dat size does not match its counts')
    ents = [struct.unpack_from('<III', b, 16 + 12 * i) for i in range(n)]
    dsr = [struct.unpack_from('<II', b, 16 + 12 * n + 8 * i) for i in range(nd)]
    if [e[0] for e in ents] != sorted({e[0] for e in ents}):
        raise ValueError('features.dat entries are not sorted and unique')
    return ents, dsr


def features_build(b, flags, keep_ranges=False):
    """features.dat with the status bit 0 (supported) of each uid in flags ({uid: bool}) set; the other bits, the
    data and every other entry unchanged. Default ranges are dropped unless keep_ranges: ROFS2's copy in the
    language packs carries none, and ROFS1's stays in force under it."""
    import struct
    ents, dsr = features_parse(b)
    have = {e[0] for e in ents}
    if set(flags) - have: raise ValueError('features.dat has no entry for 0x%x' % min(set(flags) - have))
    out = [(u, (s | 1) if flags[u] else (s & ~1), d) if u in flags else (u, s, d) for u, s, d in ents]
    dsr = dsr if keep_ranges else []
    hdr = b[:8] + struct.pack('<II', len(out), len(dsr))
    data = hdr + b''.join(struct.pack('<III', *e) for e in out) + b''.join(struct.pack('<II', *r) for r in dsr)
    features_parse(data)
    return data


def feature_on(b, uid):
    for u, s, _ in features_parse(b)[0]:
        if u == uid: return bool(s & 1)
    return None
