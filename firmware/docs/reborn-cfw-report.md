# Nokia E7 Reborn CFW: Firmware Map

- **Analysed:** `Nokia_E7_Reborn_CFW_20260310.zip` (Reborn CFW by symbuzzer, released 2026-03-10)
- **Device:** Nokia E7-00 (RM-626), Nokia Belle Refresh **111.040.1511**, product code 059D2H9 (Turkey)
- **Date of analysis:** 2026-11-08

> **Limitation:** I didn't have the stock 111.040.1511 `core`/`rofs3` to compare against. The findings
> below come from clear markers instead: files that name Reborn or its author (symbuzzer), and
> program files whose build dates don't match the rest of the firmware.
> The code area of the core (the kernel and the system code that runs directly from flash) is
> **not** covered, because changes there can only be found by comparing with stock.

---

## 1. Folder layout

```
firmware/
├── REPORT.md                     this file
├── Nokia_E7_Reborn_CFW_20260310.zip
├── RM-626_…Turkey…rofs2.fpsx     full language pack (see §5)
├── RM-626_…Turkey…rofs2(1).fpsx  trimmed language pack (see §5)
├── tools/                        Python parsers (see §7)
├── analysis/                     security review output (§6b)
│   ├── decomp/                   decompressed EXE/DLLs
│   ├── widgets/                  unpacked Store/Updater widgets
│   └── symbuzzer.der             the SYMBUZZER certificate from CACerts.dat
├── maps/                         file lists: path, size, md5, first 12 bytes
│   ├── reborn_rofs1.tsv
│   ├── reborn_rofs3.tsv
│   ├── rofs2_turkey_full.tsv
│   ├── rofs2_turkey_trimmed.tsv
│   └── reborn_rofs1_nonstock_binaries.txt   binaries with unusual build date or build tools
└── extracted/
    ├── zip_RM-626/               the contents of the zip
    ├── reborn_rofs1/             ROFS1 (main system files, Z:) from core.fpsx
    ├── reborn_rofs3/             ROFS3 (operator/customer layer)
    ├── rofs2_turkey_full/
    └── rofs2_turkey_trimmed/
```

## 2. What's in the zip

| File | Partition | Contents |
|---|---|---|
| `RM-626_111.040.1511_79u_prd.core.fpsx` (139 MB, dated 2026-03-09) | **CORE** | Boot, modem and DSP parts, the system code area (`SOS+CORE`, about 24 MB at 0x013A0000) and **ROFS1** (`SOS+ROFS1`, 5,665 files, 102 MB at 0x02B80000). Rebuilt by Reborn. |
| `RM-626_111.040.1511_C00.01_79u_prd.rofs3.fpsx` | **ROFS3** | Nearly empty: the operator layer is wiped. 28 entries, 20 of them 0-byte files that hide the **FM transmitter app** (`fmtxapp.exe`, its plugins and widget). The rest are version labels: `customersw.txt` = "Reborn CFW by symbuzzer 2026-03-10", `reborn.txt` = `20260310`. |
| `RM-626_111.040.1511_U01.01_79u.uda.fpsx` | **UDA** | An **empty** FAT32 C: drive, so flashing it wipes C: clean. |
| `RM626_APE_ONLY_ENO_11w36_v0.037.fpsx` | ENO | Stock Nokia file (2012) |
| `RM626_059D2H9_111.040.1511_015.dcp/.vpl/_signature.bin` | Flash metadata | Stock Nokia files (2012) for product code 059D2H9. The `.vpl` expects `…07.01_Turkey_QW3_79u_prd.rofs2.fpsx`, which is not in the zip and has to be supplied separately. |

## 3. Modifications in ROFS1

### 3.1 Modern HTTPS/TLS (the most important change)
| File | Built | Notes |
|---|---|---|
| `sys/bin/ssl.dll` (UID 0x10001842) | 2026-03-09 | Replaces the stock SSL library |
| `sys/bin/mbedtls.dll` (UID 0x20292B6B) | 2026-03-09 | New: the mbedTLS library |
| `sys/bin/javannssl.dll` (UID 0x20292B6A) | 2024-10-31 | New: TLS for Java apps |
| `data/shadow/c/cacert.pem` | | 148 root certificates, copied to `c:\resource\mbedtls\cacerts\` on first boot |

Without these, the stock browser and apps can't connect to any current HTTPS site.

### 3.2 Installing apps from outside Nokia's store
- `sys/bin/installserver.exe` was built **2011-04-15**, older than the rest of the firmware (2012-08).
  It is almost certainly the patched "installserver hack", which lets the phone install unsigned or self-signed apps.
- `sys/bin/SWInstCommonUI.exe` has a test-range UID (0xE9316941), so it's community-built.

### 3.3 Startup script system
These programs were built on 2012-04-03 with community build tools (2.01.576):
`starter.exe` (0xD1324321), `rebornstarter.exe` (0xE1324321), `storebridge.exe`, and
`settingwizard2.exe`, which **replaces** the stock UID 0x10281C96.
Their startup registrations are in `Private/101F80BE/cf/*.rsc` and the scripts in `Private/101F80BE/sc/`.

The scripts run in this chain:
```
starter        → run rebornstarter.exe
rebornstarter  → if z:\resource\versions\reborn.txt missing: note "ROFS3 ERROR !!!"
                 → shadow
shadow         → copy 20029c4a.txt (Maps fix) and cacert.pem to C: if missing
                 → clean
clean          → rm e:/f:\system\dmgr\10282822\contents\ and …\10008d39\contents\
                 → install
install        → only on first boot (no c:\system\data\reborninstalled):
                   install "Reborn Updater.wgz", "Reborn Store.wgz"
                   create c:\system\data\reborninstalled
settingwizard2 → run 0x2003B21E  (MailboxCreator.exe, 2013)
storebridge*   → helpers for the old Nokia Store data on C:/E:/F:
```

### 3.4 Bundled apps (`data/installs/`)
- `Reborn Store.wgz`: web widget that loads `https://symbuzzer.github.io/reborncfw/store/`
- `Reborn Updater.wgz` ("SW update" v3.0): loads `…/reborncfw/update/e7/index.htm?version=20260310`
- `Backup&Restore.sis`
- Also added: `SmartSearch_0x2002AE6C.exe`. The 4 database files in `Private/2002AE6C/` are 0-byte placeholders.

### 3.5 Dead Nokia services redirected (central-repository settings files, `Private/10202BE9/*.txt`)
| Settings file | Key(s) | New value |
|---|---|---|
| 10008d39, 2000f8aa | homepage | `https://symbuzzer.github.io/reborncfw/homepage/` |
| 10282ec7 | 0x1 | `…/reborncfw/conntest/` (connection test) |
| 101f8731 | 0x8 | the device profile the browser reports to websites → `raw.githubusercontent.com/symbuzzer/reborncfw/…/uaprof/NE7-00r310.xml` |
| 101ffb51, 101ffcdc, 2000b111, 2000e550, 2000e59a, 20012BFA, 20016c06, 2001e321, 2001fe02, 20021367, 2002bc4c, 2002dc8b, 2003dea7 | various | `…/reborncfw/dummy/`: old Nokia/Ovi service URLs get a quick reply instead of hanging until a timeout |

### 3.6 Other changes
- **Maps fix:** `data/shadow/c/20029c4a.txt` is copied to C: and points offline map downloads to `http://www.maploader.de/map5/` (a community mirror).
- Help pages that point to Reborn's site: `data/update/index.htm`, `data/tts/download.html` (text-to-speech voices) and `data/video/index.html` (`…/reborncfw/y/`).
- `data/BookmarkImportSample.txt`: Reborn bookmarks.
- 0-byte placeholders: `resource/java/midpodclist` and `resource/java/security/trustroots/midprootslist`.

### 3.7 Unclear (need the stock files to decide)
- `dataconnectionlogger.exe`: built with community tools (2.01.15) and has no valid build date.
- `menurenderer.dll` (2011) and `wmdrmpd.dll` (2010): probably components Nokia shipped pre-built, but not verified.

## 4. Build-date check
Program files contain the date they were built (the times below are corrected for Symbian's year-0 date origin).
- 2,375 binaries were built **2012-08** with Nokia's build tools (2.04.0). This is the stock baseline.
- The outliers are the files in §3. The full list is in `maps/reborn_rofs1_nonstock_binaries.txt`.

## 5. The two Turkey ROFS2 files
| File | Files | Languages (Symbian language codes) |
|---|---|---|
| `…rofs2.fpsx` | 4,569 | 01 English, 16 Russian, 78 Romanian, 93 Ukrainian. Looks like the full stock language pack. |
| `…rofs2(1).fpsx` | 1,755 | 01 English only, plus handwriting/predictive input files for 02 French, 03 German, 18 Dutch and 78 Romanian. A **trimmed** language pack. |

The fonts are the same in both (20 files, 7.3 MB).

## 6. Where to start with your own changes
- **Easy:**
  - edit the startup scripts in `Private/101F80BE/sc/`;
  - edit the settings files (homepage, URLs, defaults);
  - change the bundled installers in `data/installs/`.
- **Easy:** ROFS3 is nearly empty, so it's a free place for your own apps, themes and settings.
- **Easy to copy into another build:**
  - the TLS files (`ssl.dll`, `mbedtls.dll`, `javannssl.dll`, `cacert.pem`);
  - the patched `installserver.exe`.

  All of them must match the firmware version (111.040.1511).
- **Hard:** anything in the system code area of the core (fixed addresses, signing).

## 6b. Security review (deep pass, 2026-11-08)

Method:
- I decompressed the changed binaries with `tools/e32decomp.py`. The output is in `analysis/decomp/`.
- I mapped their imported functions to names using the upstream `.def` files.
- I compared that against the public source code:
  - [shinovon/symbian-tls](https://github.com/shinovon/symbian-tls) (`ssl.dll`)
  - [shinovon/mbedtls-symbian](https://github.com/shinovon/mbedtls-symbian) (`mbedtls.dll`)
  - [shinovon/javahttps](https://github.com/shinovon/javahttps) (`javannssl.dll`)
- I read the policy and configuration files, and fetched the online services the firmware points to.

Still not covered: the system code area of the core (the kernel and the code that runs directly from flash). It's stored in a compressed, paged format and was not unpacked. No stock firmware was available to compare against.

### Summary

| # | Finding | Severity |
|---|---|---|
| 1 | `swipolicy.ini` lets the user grant **every capability, including TCB, AllFiles and DRM**, to unsigned apps (`AllowUnsigned = true`) | **High** (by design) |
| 2 | The app store and OTA downloads use **plain HTTP** on a third-party server (`avalibeyaz.com`) | **High** together with #1 |
| 3 | `javannssl.dll` (HTTPS for Java apps) is built **without certificate verification** | **Medium** |
| 4 | `ssl.dll` + `mbedtls.dll` (system TLS) verify certificates correctly | OK |
| 5 | A self-signed "SYMBUZZER" certificate is in the system CA store, but with **no trusted applications** | Low / informational |
| 6 | Boot script engine (4 programs, ALL-TCB capabilities): scripts and configs are read only from Z: (ROM) | OK |
| 7 | The Store and Updater widgets only open URLs. `Backup&Restore.sis` is unsigned and asks for modest capabilities | Low |
| 8 | `installserver.exe` is a 2011 build that replaces the 2012 stock one. It's probably patched, but that's unverified | Unknown |

### Details

**1. Installer policy.** `Z:\system\data\swipolicy.ini` contains:
```
AllowUnsigned = true
UserCapabilities = TCB CommDD PowerMgmt MultimediaDD ReadDeviceData WriteDeviceData DRM TrustedUI
                   ProtServ DiskAdmin NetworkControl Allfiles SwEvent NetworkServices LocalServices
                   ReadUserData WriteUserData Location SurroundingsDD UserEnviroments
AllowRunOnInstallUninstall = true
```
Stock Symbian lets the user grant only about six "user" capabilities, such as NetworkServices and ReadUserData. With this policy, any unsigned `.sis` can ask for TCB or AllFiles, and one tap on the install prompt gives it full control of the device: read and write every file, other apps' private data, and the system binaries. This is the actual "hack" that makes the phone open.

**2. Download channel.**
- The Store widget opens `symbuzzer.github.io/reborncfw/store/`, which forwards to `https://avalibeyaz.com/s3/apps/index.php?for=reborn`.
- The app catalogue links (`apps.php`, `download.php?f=…`) are **http://** links.
- The OTA "module update" page offers `http://avalibeyaz.com/s3/otaupdates/Backup&Restore.sis`.
- Some packages are labelled `_modded`.

On an untrusted network, an attacker can swap a package during download. Combined with #1, that's a full device takeover if you accept the install prompt.

**3. Java TLS without verification.**
- The shipped `javannssl.dll` (built 2024-10-31) imports only the basic TLS functions.
- It lacks `mbedtls_x509_crt_parse_path`, `mbedtls_ssl_conf_ca_chain` and `mbedtls_ssl_get_verify_result`, and the CA path string isn't in the binary.
- So it's either a `NO_VERIFY` build or a version from before verification was added. Java apps' HTTPS is encrypted but accepts **any** certificate, so it can be intercepted.

**4. System TLS is OK.**
- `ssl.dll` is shinovon's "newtls" (`CMbedContext`, `CTlsConnection`).
- It imports `x509_crt_parse_path`, `conf_ca_chain`, `conf_authmode`, `set_hostname` and `get_verify_result`, and contains `C:/resource/mbedtls/cacerts/`. That matches a build with verification enabled.
- It does not import `mbedtls_ssl_conf_verify`, so no callback overrides failed checks.
- Behaviour, from the source:
  - mbedTLS runs in `VERIFY_OPTIONAL` mode.
  - A failed check shows the standard Symbian "untrusted server certificate" prompt, or fails outright when no prompt is possible.
  - The hostname is checked.
- Caveat: if `C:\resource\mbedtls\cacerts\` is missing or unreadable, verification **silently turns off** (`VERIFY_NONE`). Reborn's `shadow` boot script re-copies `cacert.pem` (148 roots) at every boot, which reduces that risk.
- `mbedtls.dll` is mbedTLS 3.x with TLS 1.3, ChaCha20-Poly1305 and X25519.

**5. SYMBUZZER certificate.**
- Self-signed, DSA/SHA-1, valid 2025-04-15 to 2125-03-22, SHA-256 `EC:CD:80:C8:…:1E:19` (file: `analysis/symbuzzer.der`).
- In `Private/101F72A6/CACerts.dat` it is stored with owner type 2, **0 applications** and trusted = 0.
- So it is **not** trusted for TLS, software install or Java. It looks like the author's `makekeys` package-signing certificate, stored for reference.

**6. Boot script engine.**
- `starter.exe`, `rebornstarter.exe`, `settingwizard2.exe` and `storebridge.exe` are one interpreter with ALL-TCB capabilities. It can copy, delete, run, kill, install and send keys.
- It doesn't import any networking library.
- All four configs (`Private/101F80BE/cf/*.rsc`) say `Drive=Z` and point to scripts in ROM, so the scripts can't be replaced from C: or the memory card.

**7. Widgets and backup app.**
- The widgets just show a spinner and open a URL. They use no device APIs.
- `Backup&Restore.sis` ("Symbian Community (symbuzzer, Delight CFW, Nuru D.)", UID 0xE636F7FA) is unsigned and installs to E:.
- The capabilities found: one EXE with PowerMgmt+WriteDeviceData (reboot helper), and one with the basic user capabilities. It runs PyS60 scripts.

**8. installserver.exe.**
- Built 2011-04-15 with tools 2.02.5. The stock version would be built 2012-08 with tools 2.04.0.
- Its capabilities (TCB, ReadDeviceData, WriteDeviceData, TrustedUI, ProtServ, AllFiles, ReadUserData) look like the stock set.
- Whether its code is patched can't be proven without the stock binary. Finding #1 already explains the open install behaviour.

### Verdict
Fine as a daily phone for **calls, SMS, browsing, media and maps**. The system HTTPS stack is a real improvement over stock.

The weak point is **installing apps**: the phone will grant full system access to anything you approve, and Reborn's own store delivers packages over plain HTTP.

Recommendations:
1. Install apps only over a trusted network (home Wi-Fi or mobile data), never on public Wi-Fi.
2. Prefer packages you've downloaded over HTTPS on a PC and checked yourself.
3. Read the capability list in every install prompt. A game asking for TCB/AllFiles/DRM is a red flag.
4. Treat Java (J2ME) apps' HTTPS as not secure (finding #3).
5. Optional hardening, if you build your own variant:
   - cut `UserCapabilities` back to the stock user set (or e.g. drop TCB/DRM/AllFiles);
   - use the current `javannssl.dll` from shinovon/javahttps with verification enabled;
   - change the store links to HTTPS.

## 7. Tools (`tools/`, Python 3, no dependencies)

| Script | Purpose |
|---|---|
| `fpsx.py` | Reads Nokia `.fpsx` flash files. Run it on its own to print the signed partitions and the address ranges they cover. |
| `dump.py` | Writes an `.fpsx` out as a flat image at the real flash addresses. The output is sparse, about 200 MB nominal. |
| `rofs.py` | Lists or extracts a Symbian ROFS image. Writes a TSV with path, size, md5 and the first 12 bytes. |
| `e32times.py` | Reads the build date, UID and build-tool version of every Symbian program file in a folder, and lists the outliers. |
| `e32decomp.py` | Decompresses a Symbian EXE/DLL (Symbian deflate or byte-pair). The deflate part is ported from EKA2L1's `flate.cpp`. |
| `e32imports.py` | Lists an uncompressed EXE/DLL's imports by DLL and ordinal. Pass `name=file.def` to show function names. |
| `sisinfo.py` | Basic SIS v9 inspector: package UID, strings, signing certificates. |
| `rofstool.py` | **ROFS repacker.** `unpack` writes an image out as `files/` plus `manifest.json`, which keeps the exact layout. `pack` rebuilds the image. `add-scan` syncs the manifest with files you added or deleted. `hide` adds deletion entries that mask files in lower layers. See §8. |
| `fpsxpack.py` | **FPSX rebuilder.** `extract` gets the ROFS image out of an `.fpsx`. `replace` puts a new image into a template `.fpsx` and recomputes the block checksums. `verify` checks every data block. See §8. |

Example workflow:
```bash
python3 tools/fpsx.py some.fpsx                      # show partitions and address ranges
python3 tools/dump.py some.core.fpsx /tmp/core.bin   # write out the flat image
# the ROFS image starts 0x1000 after the partition's address; find it with:
LC_ALL=C grep -abo ROFS /tmp/core.bin | awk -F: '$1%4096==0'
python3 tools/rofs.py /tmp/core.bin 0x2b81000 maps/x.tsv extracted/x   # list and extract
python3 tools/e32times.py extracted/x                # find binaries that don't match
```
To diff against stock: extract both versions with `rofs.py`, then
`diff <(cut -f1,3 stock.tsv) <(cut -f1,3 reborn.tsv)`.

### How the `.fpsx` format is laid out (reverse-engineered from these files)
- Byte 0 is `0xB2`, followed by a big-endian u32 header length, then a series of blocks.
- **Block `0x54`** (data): the header is 19 bytes: `54 01 17 0e 00 03 00 | u16 checksum | 01 | u32 len | u32 addr | u8 hdrsum`. All values are big-endian.
  - `checksum` is the XOR of the data taken as big-endian 16-bit words. An odd last byte goes in the high half.
  - `hdrsum` is `~sum(hdr[1:18]) & 0xff`.
  - Both checksums verified on all 794 blocks in every file here.
- **Block `0x5d`** (signature/certificate): the header is 50 bytes. It contains a 20-byte key hash and the partition name (e.g. `SOS+ROFS1`), followed by 1 KB of certificate data. Each signed partition has 7 of these.
- `0xFF` bytes are padding between blocks.

ROFS headers are little-endian. The header is `ROFS`, header size 0x30, then the directory tree offset/size and the file-entry offset/size. Entries are padded to 4 bytes, and names are stored as UTF-16.

The FPSX header (TLV `0xf4`) also holds a 4-byte value that looks like a checksum, next to the string `Elf2flash 12.05.000`. I couldn't identify its algorithm. I tried crc32, adler32, CRC-32/MPEG-2 and 32-bit sums/XORs over the body, the header and the block data, and none matched. `fpsxpack.py` copies it from the template unchanged.

**Not built yet:** a reader for the system code area of the core.

## 8. Repacking ROFS3 (round-trip tested 2026-11-08)

**Web editor:** `cd webeditor && docker compose up -d --build`, then open http://127.0.0.1:8626. Drop in the firmware zip; it hands back a flashable zip and updates the `.vpl` CRCs.

**`.vpl` CRCs:**
- `<Crc>` in the `.vpl` is a plain CRC32 of the whole file.
- Reborn updated it for its modified core, rofs3 and uda. The values match those files, although the `.vpl` timestamp still says 2012.
- As a result, the Nokia RSA signature in `*_signature.bin`, which covers the `.vpl`, no longer matches in Reborn's own release. People flash it anyway, so the flash tools apparently check the CRCs but not this signature.
- The `.vpl` also lists 12 files that are not in the Reborn zip (rofs2, emmc, data_block, …). They come from the stock product folder. See `webeditor/README.md`.

```bash
F=extracted/zip_RM-626/RM-626_111.040.1511_C00.01_79u_prd.rofs3.fpsx
python3 tools/fpsxpack.py extract $F work/rofs3.img
python3 tools/rofstool.py unpack work/rofs3.img work/rofs3      # -> work/rofs3/files/, manifest.json
# ... add/replace/delete files under work/rofs3/files/ ...
python3 tools/rofstool.py add-scan work/rofs3                   # sync manifest with files/
python3 tools/rofstool.py hide work/rofs3 /sys/bin/Foo.exe      # optional: mask a ROFS1/2 file
python3 tools/rofstool.py pack work/rofs3 work/rofs3.new.img
python3 tools/fpsxpack.py replace $F work/rofs3.new.img my.rofs3.fpsx
python3 tools/fpsxpack.py verify my.rofs3.fpsx
```

**Round-trip results.** Each image was unpacked and packed again with no changes.

| Image | Size | Files | Result |
|---|---|---|---|
| Reborn ROFS3 | 4 KB | 28 entries, 25 of them hidden | byte-identical image |
| Reborn ROFS3, full `.fpsx` (extract, unpack, pack, replace) | 284 KB | | byte-identical `.fpsx` (same md5) |
| Stock Turkey ROFS2 | 34.9 MB | 4569 | byte-identical image |
| Stock Turkey ROFS2, full `.fpsx` | 134 data blocks | | byte-identical `.fpsx` |
| Trimmed Turkey ROFS2 | 24.8 MB | 1755 | byte-identical image |
| Reborn ROFS1 | 107 MB | 5665 | byte-identical image |

**Modification test.**
- Steps:
  - added `/resource/test/Hello.txt` (in a new folder) and a 70 KB `/sys/bin/Dummy.bin`;
  - deleted `fwid3.txt`;
  - added two hidden entries;
  - rebuilt the image and the `.fpsx`.
- Results:
  - all block checksums verify;
  - the image extracted back out is identical to the one that went in;
  - the file tree re-extracted from it is identical (`diff -r`);
  - every sort table is complete and in case-insensitive order (checked independently, and also on the 502-folder ROFS1);
  - the older reader `rofs.py` lists the new files correctly.

**ROFS layout rules found while doing this:**
- Directory structures come first, in the order the folders were created (not breadth-first or depth-first), then file blocks in the same order, then file data in the same order. Each piece is 4-aligned.
- Each entry's stored size is `align4(30 + 2·namelen)`. The size of a folder structure or file block counts its last entry unpadded.
- The sort table sits right after the folder structure, at `structSize`. The builder still reserves an aligned structure, so the next folder starts at `align4(align4(ss) + table)`.
- All gaps and padding are `0xFF`.
- Empty files share their address with the next file's data and come before it.
- Images built with Nokia Cooker round `imageSize` up to 4. Stock images don't. The manifest records which one applies.
- Hidden entries: size 0, address `0xFFFFFFFF`, UIDs zero. A file entry's UIDs field is the first 16 bytes of the file, padded with `0xFF`.

**Limits and risks before flashing:**
1. **The FPSX header checksum is unknown.** It's copied from the template, so it's stale once the contents change. **BEST ignores it:** on 2026-12-09 a web-editor ROFS3 (Notes hidden) was flashed on its own with BEST (PPM2 only, UDA/CNT1 unticked); it was accepted and the phone booted normally. Phoenix/JAF not tried. ROFS3 is still the least risky partition to test with.
2. **The `SOS+ROFS3` certificate blocks are copied unchanged.** I haven't decoded what they cover. Custom-firmware builders, Reborn included, ship modified ROFS2/ROFS3 that look like they still carry the vendor certificate blocks, so the phone probably doesn't check those against the contents. That's inferred, not verified. Modifying ROFS1/core is a different and riskier case.
3. **Size.** Reborn's ROFS3 data block is 256 KB (0x40000), and the partition goes up to 0x0bc7ffff (512 KB). For anything bigger, use `replace ... --grow-to 0x0bc80000` to add another block. Untested on a phone.
4. **The image tool only checks structure, not content.** EXEs/DLLs added to `/sys/bin` must be built for this firmware and carry capabilities the loader accepts. A higher ROFS layer replaces or hides a lower layer's file with the same path; Reborn hides ROFS2 files from ROFS3 this way. I haven't tested this on a device with my own images.

## 9. Porting from the N8 Reborn build (Nokia_N8_Reborn_CFW_20261129, checked 2026-12-09)

Same 111.040.1511 base; QtCore/QtGui/QtWebKit, libssl/libcrypto and javannssl are byte-identical to the E7 build.

| Part | Result |
|---|---|
| `ssl.dll` (built 2026-10-21: TLS session cache in `C:\system\data\mbedtls_sessions.dat`, stub certificate for the security dialogs) | **Works on the E7.** Imported into ROFS3 with the web editor (Import → n8-check → "Modern HTTPS"), flashed on PPM2; HTTPS pages load and `mbedtls_sessions.dat` is created. Same 3 exports, runs with the E7's own `mbedtls.dll` (same 1,101 exports). |
| `mbedtls.dll` | Same strings as the E7's, a rebuild only; on the N8 it lives in `data/shadow` and is copied to C:. Not worth porting. |
| `qtnetwork.dll` (Qt 4.8.1 with OpenSSL 1.0.2u inside: TLS 1.2 for Qt apps) | ABI-compatible (1,274 exports, needs libdl/dfpaeabi which the E7 has), but ~980 KB: does not fit in ROFS3. Copying it to `C:\sys\bin` at boot needs TCB, which `rebornstarter.exe` lacks (caps 0xffffe); the N8 build does it after its kernel patcher. |
| `rebornpatcher.exe/.ldd` + `data/patches/*.di2` | Patches are encrypted and made for the N8's binaries: not ported. |
| OTA script, Reborn Updater | Fetch updates from the CFW author's server: not ported (owner's choice). |
| Stage, DLNA, camera/sound/sensor tuning | N8 hardware or too big. |
