# Firmware tools

> [!CAUTION]
> A bad flash can leave the phone unable to start. Keep the original firmware and a tested way to flash it. Change one thing at a time.

No firmware is included. Bring the official files for your phone (E7: RM-626) or a custom firmware you downloaded yourself.

| | |
|---|---|
| [`webeditor/`](webeditor/README.md) | The editor. Drop in a firmware zip, change files, apps, languages, phone settings and pop-ups in the browser, press Build, get a flashable zip. Start it with `make rofs-editor` |
| `lockscreen/` | A restyled lock-code screen (own wallpaper, clock, number pad), compiled with `make secuistyle` and switched on in the editor |
| `tools/` | The same work from the command line |
| `docs/` | What we learned |

## Command line tools

| Tool | |
|---|---|
| `fpsxpack.py`, `fpsx.py` | take the ROFS image out of a `.fpsx` and put it back |
| `rofstool.py`, `rofs.py` | unpack and pack a ROFS image, keeping its layout |
| `e32decomp.py`, `e32imports.py`, `e32times.py` | unpack a Symbian exe or DLL; list its imports; compare build dates |
| `sisinfo.py` | what is inside a `.sis`, and its capabilities |
| `check_e7_hid.py`, `check_e7_registry.py` | read-only checks of the RM-626 Bluetooth HID driver |

## Notes

- [What Reborn CFW changes, and how Belle firmware is put together](docs/reborn-cfw-report.md)
- [The dormant Bluetooth HID driver](docs/bluetooth-hid.md)
- [RomPatcher+ patches](docs/rompatcher-patches.md)
- [Submitting the lock code without OK](docs/lock-code-auto-accept/README.md) (untested)

What was tried on a real E7 and what was not:

| Change | On the phone |
|---|---|
| ROFS3 rebuilt by the editor, flashed with BEST | works |
| "Restart" in the power key menu (`sysaprestart.py`) | works |
| MMS switched off in place in ROFS1 | works |
| MMS switched off with a copy of `features.dat` in ROFS3 | **the phone did not start**; the editor refuses it |
| Preinstalled `.sis` packages | not tried yet |
