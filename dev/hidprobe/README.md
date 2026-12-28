# E7 HID discovery probe 1.0.0

This experimental ECom plug-in tests driver discovery only. It registers implementation 0xe1a57049 for interface 0x10201d26. In the Bluetooth HID server (SID 0x2001e301) the factory appends a tick count to C:\Data\e7hid-probe.txt, up to 32 KiB. It records no controller data. In all processes it leaves with KErrNotSupported. The inspected RM-626 loader traps factory failure and continues at 0x81A3BD42. The installed ROM may differ.

The DLL declares the same capabilities as the inspected HID server (0x000bf030) so it can load there. They include sensitive device, user data and location permissions. The package is locally self-signed and a stock installer can reject it. It adds files on C: without replacing any Nokia component. It has no launcher icon.

1. With the pad off, install the probe and Pad Test 4.7.10. Disconnect USB mass storage. Open Pad Test and record the bottom line, then exit. A missing probe or registry error makes the test inconclusive. Restart the phone once if the registry has not updated.
2. With Bluetooth on, leave Pad Test closed, keep other HID devices disconnected, and press PS once. Cancel any PIN prompt. Wait ten seconds.
3. Reopen Pad Test and compare the server call count with the baseline. Exit to flush E:\padtest-log.txt. The app snapshots the count on startup only. A count of -1 indicates an existing unreadable trace.
4. Remove E7 HID discovery probe in Application Manager after testing. Reboot if the plug-in is still in use. The text log can be removed separately.

An increase supports reaching driver discovery. A zero delta can also indicate a loading or file error. The factory has no device identifier, so other HID devices can trigger it. This test does not establish authentication, DS3 initialization or input delivery.

Build with SYMBIAN_ROOT set to the local toolchain directory and absolute SIS_CERT and SIS_KEY paths, then run dev/hidprobe/build.sh from the repository root. Without explicit signing paths the script uses the SDK's legacy test certificate. See docs/E7-HID-investigation.md for the firmware analysis.
