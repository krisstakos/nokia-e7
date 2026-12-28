# Nokia E7 Bluetooth HID investigation

## Phone observations

Pad Test 4.7.9 diagnostic output at 2149.152–2149.532 shows all 18 raw L2CAP bind attempts and both CBluetoothSocket binds returning -14. RFCOMM channel 20 bound and listened successfully. In the last session all five attempts saw bthidserver SID 0x2001E301 and bind failures on both 0x0011 and 0x1001. The first failed bind prevents a normal Listen attempt reaching 0x0013. The separate diagnostic tested 0x0013 directly.

A fixed comparison PSM such as 0x1001 may already be allocated. These results establish neither a blanket L2CAP restriction nor the identity of the owner of each PSM. No timing data for connected input is available from the failed attempts.

## Local firmware evidence

Analyzed reborn-mod-12-09 RM-626_111.040.1511_79u_prd.core.fpsx, SHA-256
`432c6a0eb64e6e4042942f0c371656c945add10b4261e67adb3ca6d7f7e09091`.
The installed build has not been independently matched to this image.

* ROFS1 Private/10009d8f/ecom-0-0.spi registers bthidengplugin.dll (0x2001E308), interface 0x2000277B, implementation 0x2001E309, name bthidsrv and data 1124. The decompressed btengsrv.exe contains both the interface and implementation IDs and CBTEngSrvPluginMgr.
* The plug-in calls bthidclient.dll export 7 from two sites (0x8195C09E and 0x8195C206 via 0x8195BF18). The client attempts a session with bthidserver and has a fallback startup path referencing bthidserver.exe before retrying. This explains how the server can return. The exact power event that triggered startup was not traced.
* bthidserver.exe includes CSocketListener, CBTHidConnection and ProcessInterruptData strings. Its import at 0x8194E4FC resolves to 0x81A3B9F5, generichid.dll ordinal 6. The matching SDK import library identifies this as CGenericHid::NewL(MTransportLayer*).
* generichid.dll contains CHidDriver, MDriverAccess, CDriverListItem and interface UID 0x10201D26. The ECom registry has three entries for that interface, keyboard, mouse and headset. No gamepad entry was found.

## Next engineering check

Investigate an additional HID driver under interface 0x10201D26. Verify the driver ABI, whether the loader enumerates third-party drivers, whether the server admits the DS3 before driver selection, and whether the transport permits the DS3 enable feature report. The local SDK contains generichid.dso but matching driver headers were not found in the SDK searched. A driver cannot fix rejection during pairing or before HID dispatch. Keep the existing server intact while investigating.

## Reproducing the read-only inspection

Use firmware/tools/fpsx.py blocks of type 0x54 starting at 0x013A0400 up to 0x02B80400. In the concatenation, the ROM header starts at 0xC00 and the page table at 0x3980. For the compressed code pages inspected, read little-endian offset and size (I,H) at table offset plus 8 times the page index relative to 0x80000000. Decode the size bytes at 0xC00 plus offset using e32decomp.bp_page and check for 4096 bytes per page. Use e32decomp.py directly for ROFS1 btengsrv.exe. These offsets are specific to this firmware.

## Driver selection and DS3 setup trace

The RM-626 image resolves the ECom calls at 0x81A3B798 and 0x81A3B8C0 to ordinals 4 and 14. The SDK names them ListImplementationsL(TUid, RPointerArray<CImplementationInformation>&) and CreateImplementationL(TUid, long, void*). The loader iterates results for 0x10201D26, constructs each driver with an MDriverAccess pointer and keeps successful matches. Device policy and DLL capability checks can still affect which entries ECom returns.

The server checks descriptor type 0x22 at 0x8194F646. It calls generic HID slot +12 at 0x8194F668. On one path it immediately calls +24 with state 0. Another path at 0x81950720 also passes state 0. Confirm the connection is writable at activation before attempting initialization.

### Observed CHidDriver calls

Offsets are bytes from the ARM virtual table address point, based on the mouse implementation at 0x819560C8. Method descriptions are inferred.

| Offset | Mouse code | Observed behavior |
| --- | --- | --- |
| +24 | 0x81955D66 | Stores the connection identifier before matching |
| +12 | 0x81955966 | Searches the parsed report tree. Zero accepts the driver |
| +44 | 0x81955D9E | Receives a shared object after a match |
| +40 | 0x81955D9A | Returns the number of matched fields |
| +28 / +32 | 0x81955D6A / 0x81955D86 | Activates / deactivates the driver |
| +16 | 0x81955D12 | Processes input of kind 0 when active, with a report descriptor buffer in r2 |
| +20 | 0x819559B6 | Called on removal with a zero argument |

The mouse finder checks IsApplication(), UsagePage() == 1 and Usage() == 2 before examining fields. The captured 148-byte DS3 descriptor begins 05 01 09 04 A1 01, page 1 usage 4 (joystick). Input ID 1 has 48 payload bytes plus the ID. A joystick match alone is insufficient to identify a DS3. Restrict any DS3-specific initialization to known devices and a matching report layout.

### Feature report path

MDriverAccess +32 (0x81A3BB34) forwards the low byte of r3 as report type and r2 as report ID into Bluetooth transport +24 (0x81950C0E). The transport calls 0x81951A74, which appends 0x50 + type, then the nonzero ID, and hands the data descriptor to the segmenter. Type 3, ID F4 and data 42 03 00 00 model the six bytes used by Pad Test. The nearby fixed type 1 call targets a different slot. No bytes were sent in this test.

The captured feature IDs are 01, 02, EE and EF. F4 is absent. The path examined does not consult the descriptor for F4, but acceptance on hardware is unknown. The wrapper also stores a completion target after dispatch. Confirm asynchronous completion and data lifetime before using it. Pairing may fail before any driver callback. A diagnostic driver should first log discovery, match and activation without issuing commands or claiming unrelated devices.

### Repeatable checks from the workspace root

```sh
python3 firmware/tools/check_e7_hid.py firmware/workspace/reborn-mod-12-09/src/RM-626/*core.fpsx '/media/you/Mass memory/padtest-log.txt'
g++ -std=c++98 -Iapps/common/e7pad dev/padtest/tests/ds3_capture.cpp common/e7pad/e7pad_hid.cpp -o /tmp/e7-ds3-replay
/tmp/e7-ds3-replay
```

The Python check also runs without arguments for firmware-only verification. It checks selected instruction sequences and compares the modeled packet to Pad Test. The C++ replay uses the real logged prefix plus simulated button and stick changes. Neither executes the Nokia driver.

## Pad Test 4.7.10 and probe 1.0.0

The phone listed E1A57049 and the three built-in drivers at both startup checks (77.551 and 127.770 seconds). The recorded server call count was zero both times. The link monitor saw the remembered controller connect at 80.854, disconnect at 82.860, reconnect at 84.895, disconnect at 88.907 and reconnect at 91.192. The log does not show how the final attempt ended. The user observed repeated passcode requests. Physical link events do not establish HID setup or authentication success.

The local firmware creates control and interrupt listeners with the same setup routine. SDK ordinals in bluetooth.dll confirm SetAuthentication(int) and SetEncryption(int). The listener requests authentication on both channels and encryption on the control channel. This happens before descriptor dispatch. The driver plug-in cannot change an earlier pairing request through its report callbacks. Registration in Pad Test alone cannot establish successful loading inside the server or successful file logging. A known working Bluetooth HID keyboard or mouse provides a positive control for those steps. Compare the count before and after a fresh HID connection, keeping other devices disconnected. No PIN should be guessed from this log.

## ROFS1 Bluetooth manager feature filter

In the unpacked Reborn image, Private/10202BE9/10204dac.txt key 5 defaults to 2.
btfeatures.dll ordinal 1 reads this integer (Central Repository ordinals 14 and 9).
In decompressed btengsrv.exe, file offset 0x1fa8 calls the filter at 0x1e34
before ECom creation. Mode 2 passes this filter. Mode 0 rejects every candidate
through this path. Mode 1 allows only 0x1020897B, 0x10208979 and 0x2001E309.
The earlier reading reversed this condition. A matching HID UID falls through
at 0x1e7c to return 1, so the caller proceeds to ECom creation at 0x1fb4.
This agrees with the 4.7.14 log. Mode 0 also triggers a call with zero at
0x4706 and the routine at 0x4608 rejects a nonzero request when the stored
mode is zero. Mode 0 may prevent Bluetooth power-on.
The ECom registry identifies the first as btaudioman and the last as bthidsrv.
Other filters may still apply. The mode is shared across profiles.

The read-only checker examines the unpacked ROFS1 files when present next to the
source tree. A file default does not establish the running phone's setting.
This trace covers one startup path only. It does not show that the HID channels
would become available or that other clients would never start the server.
Before considering a firmware experiment, measure live mode and server presence
across a normal Bluetooth restart and check audio behavior independently.

## Offline E7 HID trial

The editor project e7-hid-trial was created from the verified reborn-mod-12-09 ZIP.
To repeat under a new project name, run
`python3 firmware/webeditor/e7_hid_trial.py e7-hid-trial-repeat` from the workspace root.
The helper refuses a different source digest, catalog or existing project name.
It removes just the bthidengplugin record from Private/10009d8f/ecom-0-0.spi.
The other 1,237 records stay in order. All Bluetooth binaries and key 5 remain unchanged.
The resulting archive changes the core FPSX containing ROFS1 and the VPL checksum.
The source archive already lacks several VPL-listed files, including ROFS2 and eMMC.
The editor checks only the files supplied. This is not a verified recovery set.

Archive integrity does not establish phone compatibility. A damaged or rejected ECom
catalog could affect unrelated services or boot. Native Bluetooth keyboard and mouse
support could be lost. Preserve user data and verify an independent working recovery
path before any hardware test. No hardware test or flash was performed here.

For a hardware test use PadTest 4.7.13 alone, with Dante's host server inactive.
Record the manager PID, HID plug-in visibility and HID server PID after Bluetooth starts.
Use Diag and check both PSM 0011 and 0013 for successful bind and listen. If both work,
use Listen then press PS. Check input delay, a reconnect after power cycling Bluetooth,
and audio separately. If both still return -14, check for other running HID hosts.
The earlier control PSM 1001 also failed, so contention from Nokia HID is not proven.
