# ROFS Editor (web)

Drop in a firmware **.zip** (for example the Reborn or Delight CFW zip). Every ROFS partition inside is unpacked: ROFS3, plus ROFS1 inside `core.fpsx`. Edit the files in your browser and press **Build**. You get back a zip with the same layout as the input:
- partitions you changed are repacked and checked;
- unchanged files are copied as-is;
- the `<Crc>` of each rebuilt file is updated in the `.vpl`. Reborn did the same in its release; flashers check this CRC when `EnableCRCVerification` is set.

A single `.fpsx` works too. It uses only the Python 3 standard library and reuses `tools/rofstool.py` and `tools/fpsxpack.py`.

```bash
cd webeditor
docker compose up -d --build        # then open http://127.0.0.1:8626
docker compose down                 # stop
```
- `../workspace/` holds the projects: unpacked files, manifest and builds. You own these files.
- `..` (the `firmware/` folder) is mounted read-only. Every `.zip`/`.fpsx` in it is offered under **New project**. You can also just drop a file onto the page.
- **Rootless Docker** (this machine) is the default. With classic rootful Docker, run `ROFS_USER=1000:1000 docker compose up -d`.
- **Access:** the editor has no login and listens on 127.0.0.1 only. Only `localhost` / `127.0.0.1` are accepted as the Host header; to allow other names, set `ALLOWED_HOSTS`. Write requests also need an `X-ROFS` header, which stops other websites from sending forged requests to it.
- **Without Docker:** `python3 webeditor/server.py` serves on 127.0.0.1:8626 and uses `../workspace`.

## What you can do
- Browse the tree. Files you added are marked NEW, changed files MOD, and hidden entries HIDE.
- Add files or whole folders, by drag & drop or the file picker.
- Replace, rename, delete or download files. Create and delete folders.
- **↺ Restore original** for a single change: on each row of the changes list, and on a changed file's page. A modified or deleted file gets its original bytes back, an added file or hidden entry is removed (along with any folders that are left empty and weren't in the original), and a hidden entry the original had is put back. **Reset this partition** still undoes everything at once.
- Edit text files in place. Encoding (UTF-8 or UTF-16, with or without BOM) and CRLF/LF line endings are kept as they were.
- See EXE/DLL details: UIDs, SID/VID, capabilities, compression, build date.
- **Delete + hide** / **Hide a lower-layer file**: writes a deletion entry. The same path in a lower layer (ROFS2/ROFS1) then disappears on the phone. Reborn removes the FM transmitter this way.
- **Build** creates the `.fpsx` and checks it:
  - every data block checksum;
  - the image read back from the `.fpsx` matches what was packed;
  - header, certificates and other partitions are byte-identical to the original;
  - the directory sort tables are valid;
  - a full re-unpack matches the workspace file by file.
- **Zip checks:** zip integrity, the same entry list as the original, and `.vpl` CRCs that match every file in the zip.
- **Speed:** the 145 MB Reborn zip unpacks in about 2 s. A ROFS3-only build takes about 6 s; with ROFS1 it takes about 15 s.
- **File names:** the rebuilt `.fpsx` files keep their original names.
- **Individual files:** after a build, "Individual files" lists every rebuilt `.fpsx` and the patched `.vpl` with size, md5 and CRC32. Download each one on its own, or tick several and download them as a small zip that keeps the `RM-626/` folder. The `.fpsx` and `.vpl` must come from the same build: the `.vpl` holds the `.fpsx` CRC.

## Simple mode: choose languages (ROFS2)
A partition that contains `/resource/Bootdata/languages.txt` (the ROFS2 language pack) opens with a checklist
instead of the file tree: one row per language, a "phone starts in" picker, and optional extras (Microsoft
fonts, the Chinese font, keypad layouts for scripts no language uses). **Apply** deletes the files of unticked
languages, restores ticked ones from the original image, and rewrites `languages.txt` (UTF-16, CRLF, `,d` on the
default). You must keep at least one language, and the default must be one you keep. Then press **Build**.

Language files are recognised by name (`components.py`): `.rNN`/`.oNNNN`/`.sNN` extensions, `elocl.NN`,
`_NN.rsc/.cfg` suffixes, folders named after the code (`xhtml/16/`, `rsm/16/`), `srsf_*_NN.bin`, `*_xx.qm`,
`xt9<language>.dll`, `<language>*_stub.sis`, voice data, and script keypads (Cyrillic is shared by Russian and
Ukrainian and stays while either is kept). Anything unmatched stays.

Checked on the Turkey rofs2 (English, Russian, Romanian, Ukrainian): "English only" removes 2882 files. Building
passes all checks, and ticking everything again gives zero changes. The trimmed `rofs2(1).fpsx` someone made
differs only by its own extra choices (kept Romanian input files, removed `reborn.txt` and two apps' English text).
Version strings in `lang.txt`/`langsw.txt`/`fwid2.txt` are left unchanged.

## Firmware version
"Use the build date as the firmware version" (Build box, on by default) replaces the date in
`/resource/versions/customersw.txt` with the date and time of the build, in the image only. The phone shows it under
*#0000# and About. *Firmware name* (40 characters, kept in the project) replaces the text before the date. `reborn.txt` keeps the date of the Reborn release: the boot script only checks that it exists.

## Before flashing
- Keep the original `.fpsx` so you can flash it back.
- Start with ROFS3. If it's broken, the phone still boots from ROFS1/2.
- The Nokia RSA signature in `signature.bin` covers the `.vpl`, so it stops matching once a CRC is changed. That's also true of the Reborn release itself.
- The `.fpsx` header has a 4-byte checksum whose algorithm is unknown, and the signature blocks are also copied unchanged. **Flash-tested 2026-12-09:** a Reborn ROFS3 with Notes hidden (4 hide entries), built here, was flashed alone with BEST (only PPM2 = ROFS3 ticked; MCU, PPM1 and CNT1/UDA unticked). BEST accepted it, the phone booted and C: was kept. So BEST ignores the stale header checksum. Pick **Set Normal** in BEST, otherwise the phone stays in "Local mode" after flashing. Modified ROFS1/core is still not flash-tested. See `REPORT.md` §8.

## Simple mode: customise the firmware (firmware zip, ROFS3 tab)
For a project with ROFS3 plus a lower layer (a CFW zip: ROFS3 + ROFS1-in-core), the ROFS3 tab opens with a
"Customise this firmware" page. The **Checklist | Files** switch at the top of the left pane goes back and forth
between it and the file tree. Every item has a hover explanation (ⓘ). Everything is done through ROFS3 only:
ROFS1 and the core are never rebuilt, and the output zip's `core.fpsx` is byte-identical to the input.

The same page also opens on the ROFS1 tab, because that's where these files live. Choices are still saved in
ROFS3, which is why ROFS1 shows no changes. Click an item's "N files" to see every path it hides or edits and
which layer it is in (ROFS1, or the core when the path isn't in any ROFS). Click a path to open it in the
file browser.

The page names the CFW it finds: Reborn CFW (`reborn.txt`/`rebornstarter.exe`), Delight (`Delight.exe`), or the
first line of `customersw.txt`. Only items whose files or script lines exist are shown, so each firmware gets its
own list.

**Apps and add-ons** (untick to remove, tick to bring back):
- *Added by <CFW>:*
  - Reborn: Store icon (a script that opens the third-party Reborn Store), first-boot install of the Store and
    Updater widgets, Maps fix, Settings-wizard icon (now opens mail setup), Backup & Restore installer
  - Delight: its settings app, BelleTV, ChangeMAC, CloseMaps, Drawing, MemSpy, MIF editor, number converter, screen
    grabber, SMS themer, Switch, Dictionary
  - both: SmartSearch, default bookmarks, default news feeds
- *Apps:* FM Radio, Recorder, Videos, Video sharing, RSS viewer, Calculator, Notes, File manager, Connection
  manager, Licences, Speed dial, About, Slide wizard, Voice commands, Message reader, Mail.
- *Removed by the CFW:* the FM transmitter (both CFWs hide the same 25 entries). Tick it to bring it back.

How:
- **Menu layout**: removing an app also takes its `<menu:application>` entry out of an edited copy of `/private/200113dd/content/matrixmenudata.xml` in ROFS3 (UID read from the app's `_reg.rsc`); ticking it again puts it back, and the copy is dropped when no app needs it. The phone reads the layout only after `*#7780#` or a full flash.
- **Refresh the app list once** (checkbox under the checklist, Reborn only): adds a block to an edited copy of `sc/clean` that deletes `C:\private\10003a3f\AppsListCache\AppsList*.bin` on the first boot, plus a marker `/data/shadow/c/applistreset_<time>` copied to C: so it runs once. "Run once more after the next flash" makes a new marker. The same block deletes the C: install folders (`c:\private\200159c0\themes\<interface>\<provider>\<config>\<version>\`, from each hidden widget's `manifest.dat`) of hidden widgets: the home screen installs ROM widgets onto C: once and lists them from there, so hiding the ROM file alone leaves them in "Add widget". Untested on a phone.
- **Home-screen widgets** are their own checklist group (`WIDGETS` in `components.py`, one item per widget package under `/private/200159c0/install/`; hiding its `hsps/00/manifest.dat` takes it out of "Add widget"). Widgets that need an app (`APP_WIDGETS`: FM Radio, Notes, Mail) are removed with it and locked while it is removed. RSS's widget template stays part of the RSS app. Widgets already placed on the home screen go after `*#7780#`.
- **Apps and files** are hidden with hide markers in ROFS3, the same way Reborn removed the FM transmitter.
  Only things nothing else links against are hidden: the `.exe`, its `*_reg.rsc`, icons, the install stub,
  and DLLs whose only importers are hidden too. That is checked through the import table of every ROFS1 binary
  (about 20 s the first time, then cached).
- **Delete for real (experimental)**: a checkbox under Apply, with a warning and a confirmation dialog.
  The removed apps' files are deleted from the lower ROFS (ROFS1) instead of hidden, so Build rebuilds ROFS1
  inside `core.fpsx` and patches its `.vpl` CRC. Files only in the compressed core are still hidden.
  Ticking an app again restores its files from the original image. Tested: delete → restore gives zero ROFS1
  changes, and a build with deletions passes every check. **Not flash-tested yet**: test a hide-only build first.
- **Boot-script features** are switched off by putting an edited copy of the script in ROFS3, which overrides
  ROFS1's copy. An `if` line is removed together with its block.

**Web addresses:** every address in the `.txt/.htm/.xml/.wgz` files whose host is not a stock or standard one
(`STOCK_HOSTS`: Nokia, XML namespaces, licence texts, search plugins, private IPs). Reborn: 12 addresses in 25 files
(home page, connection test, UAProf, the stand-in for dead Nokia services, Store/Updater pages, maps server, TTS,
YouTube alternative, two news feeds, website). Delight: 15 (ovi.h1n.ru maps/feed/device-management, trusted widget
sites, bookmarks). Delight's own settings in `.cre` (binary cenrep) files are not scanned.

Each address gets one row per service (`url_rows`), so Reborn's single "dummy" address shows up as Email,
Comes With Music, operator settings and so on. A row offers only the modes known to be safe for it
(`components.SAFE_MODES`; the server refuses any other mode):
- **Original / Custom:** always offered.
- **Blank:** `http://127.0.0.1/`. The setting stays well-formed, but the request is refused at once and no data
  leaves the phone. Offered for dead Nokia services (they only ever get an error back anyway) and for UAProf.
  *Not* offered for the Wi-Fi internet check (it needs a real 200 OK), the home page, or pages and widgets.
- **Delete:** removes a list entry: a bookmark line or a news-feed `<outline>`. Settings are never emptied:
  apps read them at start-up.

Edits are saved in `parts/<top>/url_edits.json` as `{"<url>#<group>": {"mode", "value"}}`. The old
`{url: new url}` format is still read.

**Other apps:** every other menu registration is listed as "kept" with the reason (`SYSTEM_APPS`, or
"not checked"). `ABSENT_APPS` explains apps people look for that the firmware doesn't have. Reborn has no
Nokia Maps app in any partition: it was installed to C: on stock phones, and Reborn's UDA is empty.

Edit one, and every file that uses that exact address gets an edited copy in ROFS3, including inside the Store
widget's `.wgz`. "Original" + Save undoes it. The stock Nokia values aren't available, so addresses can be changed
but not restored to stock. Values already copied to C: change only after a full flash (the zip wipes C:).

**Built in, listed but not offered for removal** (shown only when found):
- unsigned app install (`swipolicy.ini` grants every capability, plus the patched installer) — both
- Reborn: modern HTTPS (mbedtls), the boot script engine, the service redirects, the version labels the boot script checks
- Delight: RomPatcher+ with 44 patches applied at boot, three widget icon sets, backup/restore scripts

System apps (phone, messaging, contacts, camera, settings, installer, browser, Java) aren't offered. The lists are
`APPS`, `EXTRAS_REBORN`, `APP_INFO`, `URL_LABELS`/`FILE_LABELS`, `STOCK_HOSTS` and `BUILTIN` in `components.py`.

**Network** (own Apply button, below the apps):
- *Upload buffer 64 KB* / *Download buffer 256 KB*: an edited copy of `/private/101f7989/esock/tcpip.ini` goes into
  ROFS3 with `tcp_send_buf` / `tcp_recv_buf` changed (firmware: 32 KB / 128 KB, the same in Reborn, Delight and the N8
  build). The file keeps CR-LF line ends. With both unticked the copy is removed. The stack also knows `tcp_winscale`,
  `tcp_recv_max_wnd`, `tcp_sack`, `tcp_initial_cwnd` etc., but their defaults are unknown, so they are not offered.
- *Newer Wi-Fi driver*: `assets/wlanpdd_6.1.1.116.pdd`, the driver from Nokia's January 2013 "WLAN Utilities"
  v10.01(3) package for Belle Refresh (Wi-Fi chip software Rev 6.1.1.116; the E7 firmware has 6.1.0.100 in the core).
  It is 252 KB, so it does not fit in Reborn's ROFS3 (387 KB needed, 253 KB available) and is shown disabled there.
  Install the package on the phone instead: its ROM stub `wirelessaccstub.sis` (uid 0x2003473d) makes it an upgrade.

- *Memory (settings from Delight)*: Delight's `/private/10207218/goomconfig.xml` (graphics memory: free below 4 MB
  up to 20 MB, firmware 3.6 / 10 MB) and `oomconfig.xml` (RAM: close background apps below 4 MB until 16 MB is free,
  firmware 3.6 / 4.9 MB), stored in `assets/`. Each checkbox copies the file into ROFS3; unticking removes it.
  Delight's files differ from Reborn's only in these threshold values.

## Import apps from another firmware (⇩ Import)
Load both firmwares as projects (for example Reborn and Delight). Then use one of these:
- **In the target:** the **⇩ Import** button next to **Checklist | Files** (ROFS3 or ROFS1 tab), or **Import into
  this…** on the side card "Move apps & features between firmwares". Pick the source under **Take from**.
- **In the source:** **Copy from this to…** on the same side card, or **Copy to another firmware…** on any file
  or folder in the file browser. Pick the target project; its import page opens with that file or folder already
  analysed.

The import page has three sections:
- **Features**: known add-ons that aren't apps. Delight: backup/restore scripts, RomPatcher+ with its patches,
  widget icon sets. Reborn: modern HTTPS, Maps fix, widget installers. Both: default bookmarks and news feeds.
  `FEATURES` in `importer.py`.
- **Apps**: every app the source has (a menu registration in `private/10003a3f/import/apps`) and this firmware lacks.
- **Pick files or folders**: any paths, one per line (`z:\...` works). A folder is taken whole. An `.exe` that has a
  registration brings the whole app along.

Each item shows its full dependency tree, a risk rating and its size. Ticked items are copied into ROFS3; ROFS1 and
the core stay untouched. `importer.py` does the analysis.

**What it follows** for each app:
- the registration, the program it names, and its localised resource. A resource that exists only as `.r01`/`.rNN`
  is stored as `.rsc` so every phone language finds it.
- icons and resources with the program's name, plus plugin DLLs with the same prefix
- the program's private folder (`/private/<SID>/`)
- every DLL in the E32 import tables, recursively. A DLL this firmware lacks is brought along.
- files the binaries name, such as `z:\resource\...` paths, `foo.exe`/`foo.dll`, and drivers (`.ldd`/`.pdd`) by
  bare name
- ECOM registrations (`/resource/plugins/<dll>.rsc`), start-up entries (`/private/101f875a/import`), and QML modules
  the app's `.qml` files import

**Libraries this firmware already has** are checked. Major version different → probably won't load. Minor version
older, or fewer exported functions than the highest ordinal used → won't load. Libraries in the core image are found
by name in the raw `core.fpsx` (about 9,000 names, cached in `core_names.json`); their version can't be read.

**Ratings:**
- *Low:* only new files, all libraries present and compatible.
- *Medium:* programs with system capabilities (DLL capabilities are ignored; DLLs carry broad ones by design), ECOM
  plugins, or libraries the source firmware replaced in a way that can't be checked.
- *High:* kernel drivers, start at boot, replacing an existing file, or a probable version mismatch.
- *Won't work:* missing library, older library, app UID already used (Delight's SettingWizard vs Reborn's
  settingwizard2), or too big for the free space. These can't be ticked.

**Size:** the selection is packed for real (on a hard-linked copy) to get the exact image size against the ROFS3
blocks (253 KB on Reborn). Reborn's ROFS3 data ends at 0x0BC40400, so under the 0x0BC80000 limit noted in
`REPORT.md` there is no room for another block. Anything bigger is refused.

**Removing:** "Imported into this firmware" lists each import with **Remove**, which deletes exactly the files it
added. Files another import still uses are kept, hide markers the original ROFS3 had come back, and empty folders
are removed. Records are kept in `parts/<part>/imports.json`; resetting the partition clears them.

ROFS3 is small. RomPatcher+ (348 KB), the icon sets (1.4 MB) and Reborn's HTTPS (427 KB) don't fit and are shown as
*Won't work*.

Checked with Delight → Reborn: 34 apps found (12 low, 8 medium, 3 high, 11 won't work). Importing BelleTV +
ScreenGrabber adds 9 files and the build passes every check. Removing both gives zero changes, with the folder list
identical to the original. The ratings come from the files; nothing was run on a phone.

## Phone settings (⚙ tab)

24 firmware default values the phone's own menus do not offer, in six groups: animation speed, touch and scrolling,
vibration, Wi-Fi, camera, call log. Each has **Current** (what the firmware ships with), **Safe**, **Max** and a box for
your own value. The table is in `tweaks.py`; edited copies go into ROFS3 and are removed again when everything in a file
is back at the firmware's value. Other edits in the same files are kept.

Only settings that the RM-626 111.040.1511 binaries read are listed. Found to do nothing there, so left out: animation
CPU limit (the function is empty), effects complexity, resource cache, scroll mass/gravity/friction and frame delay.
The Safe and Max values themselves are suggestions, not yet tried on a phone. Test: `test_tweaks.py`.

**Pop-ups** (same tab): ticks that hide a message, all off by default. Two are firmware settings saved in ROFS3: the "unplug
charger" reminder (bit 10 of `101f8764` key 1) and the power saving question at low battery (`2002120b` key 1). Six are
patches of ROFS1 `sysap.exe` (`sysaprestart.NOTES`): Charging, Battery full, keys unlocked, Activated profile, Insert SIM
card, and the "Remove memory" advice. Each skips one call in place, so any mix works, with or without "Restart".
"Connection failed" (the note with the reason when going online fails) is one byte in ROFS1 `connuiutilsnotif.dll`
(`tweaks.POPUP_BINS`, for pop-ups of programs other than SysAp). Applying
them changes the core image, so flash the new `core.fpsx` too. Not tried on a phone (EKA2L1 cannot run SysAp).
Test: `test_tweaks.py`.

## Preinstalled packages (📦 tab)
Pick .sis files that the phone installs by itself at the first start after flashing. Offered when the firmware has
Reborn's start-up scripts (`rebornstarter.exe` and `/private/101F80BE/sc/`) and they still reach the `install` script.

- The packages are kept in `<project>/preinstall/`. Each build adds them to a throw-away copy of the partition tree
  (`pre_overlay`), with the script lines that install them, so the workspace and the change counts stay as they are.
- They go to ROFS3 when all fit there (then only ROFS3 has to be flashed), else to ROFS1 too. If needed the build leaves
  app files out of ROFS1 that ROFS3 hides anyway, biggest first (`pre_freeable`; never libraries or data files).
- *From mass memory*: for packages that do not fit. Copy the file to `E:\Preinstall\` under the name the page shows.
- The script (`preinstall.block`) installs each package once and then copies a marker to `C:\system\data\`. The marker's
  name comes from the file's contents, so a new version is installed after the next flash. After 3 failed starts it
  shows a notice and stops. The script commands were read from `rebornstarter.exe`: `install -e` installs to E:,
  `if -e` means the previous command failed.
- *Newer system files* (`preinstall.SWAPS`): files taken out of .sis packages, put into ROFS1 in place of the firmware's
  by the build: Nokia's 2013 Wi-Fi driver, the TLS 1.3 build of mbedTLS 1.4.5 (its TLS 1.2 build for this phone is the
  file Reborn already has, apart from the date stamp) and the November 2026 certificate list (a script block replaces
  the older copy on C: once). Offered only when the file in the firmware is the known one (md5). A copy installed on C:
  from the packages wins over these.
- `test_preinstall.py` runs the script in a small model of that engine and reads a finished build back. The second part needs
  a firmware project, four built packages and the files listed in `assets/README.md`; without them it is skipped.
- Not tested on a phone yet.

## Messaging and Bluetooth (checklist section)
Below "Network and memory" on the Customise page. Items marked ROFS1 edit the ECom plugin catalog
`Private/10009d8f/ecom-0-0.spi` inside `core.fpsx`; they are offered only when the core and the original catalog match
the verified RM-626 111.040.1511 versions (`e7hid.py`), are saved at once (no Apply), and can be combined. Clearing one
rebuilds the catalog from the original without that plugin's record, so the other choice is kept.

**MMS** (the goal is that no MMS is ever downloaded, parsed or rendered):
- *Block MMS completely* (ROFS1): removes the `mmspushhandler` record (WAP push application `x-wap-application:mms.ua`,
  228 bytes). An MMS notification arrives as WAP push over SMS; with no handler it never reaches the MMS engine, so no
  MMS PDU is decoded, fetched or shown, whatever the settings on C: say. Other push handlers (service messages, OTA
  settings, SUPL) stay. `mmswatcher` (MMS engine housekeeping) is left in place.
- *Refuse incoming MMS* (ROFS3): edited copy of the MMS engine settings `private/10202be9/100058db.txt`
  (KCRUidMMSEngine) with `KMmsEngineReceivingModeHome` (0x15) and `...Foreign` (0x14) set to 4 = Reject (firmware: 1
  automatic / 2 manual). Only a default: it applies when C: holds no saved MMS settings (full flash or `*#7370#`), and
  the user can turn retrieval back on in Messaging settings.
- *Switch the MMS feature off* (ROFS3): copy of `private/10205054/features.dat` with `KFeatureIdMMS` (0xF4) cleared, so
  apps that check it at run time stop offering MMS. The copy has no default-supported ranges, like the ROFS2 language
  pack's own `features.dat`. Untested on a phone.

**Bluetooth:** *Stop the native Bluetooth HID service (E7 trial)* (ROFS1): removes the `bthidengplugin` record. It can
affect Bluetooth keyboards and mice.

None of the ROFS1 items are flash-tested. After flashing, check that SMS and service messages still arrive. Undo by
clearing the item and rebuilding, or by flashing the original core. `test_e7hid.py` checks every combination of the
ROFS1 items against the original catalog.

## Power key menu (checklist section)
*Duress PIN, wrong code limit and remote wipe* (ROFS1, saved at once, under "Lock screen"): adds three rows to the
Phone and SIM card page of Settings. Patches `gssimsecplugin.dll` (the rows) and `RLock.exe` (stock remote phone locking;
it now also looks for the remote wipe message, 8 to 20 characters, any sender) with `firmware/lockscreen/patch_wipe.py`.
By default a dry run: a trigger only shows a notice. The separate tick *Erase for real* makes a trigger start
`duresswipe.exe`, which asks for the same deep reset as `*#7370#` (E: formatted, C: cleared, phone starts as new).
Not flash-tested. If ROFS3 hides `musuitoolbaricons.mif`, it is taken out of ROFS1 to make room.

*Add "Restart" to the power key menu* (ROFS1, saved at once, below "Lock screen"): replaces `/sys/bin/sysap.exe` in
`core.fpsx` with a patched copy (`sysaprestart.py`). Offered only for the RM-626 111.040.1511 core with the stock
file (md5 checked). The patch never runs on anything else: every patched instruction is compared with the expected
bytes first. The short-press menu then shows "Restart" (English only) right under "Switch off". The patch adds it to
SysAp's own item list, so every item below shifts by one, cover-display phones excepted. The E7 has no cover display.
Choosing "Restart" calls SysAp's own shutdown path with *reset* set and reason 104 (`EUnknownReset`), the same reason
`RestartSys::RestartSystem()` in the core passes: a plain restart, with no settings reset and no language switch. It
is not offered while drive encryption is running, the same as "Switch off". The new code is appended to the code
section, and the exception index table is extended to cover it.

**Flash-tested 2026-12-15** on an E7 (111.040.1511): "Restart" appears under "Switch off" and restarts the phone.
It does not run in the emulator (EKA2L1 does not start SysAp). To undo, clear the item and rebuild, or flash the original core.
Clearing the item puts the stock `sysap.exe` back. Byte-pair compression uses `firmware/lockscreen/e32bytepair.py` (the
lock-screen mount).
