# Shared modules

Include one with `include(../../common/<name>/<name>.pri)` in your `.pro`; those without a `.pri` are a single header.

| Module | For |
|---|---|
| `e7pad` | Bluetooth gamepads (DualShock 3 and standard HID pads) over plain L2CAP sockets, with a settings screen. [How and why](e7pad/STRATEGY.md) |
| `e7input` | reliable key codes from the slide-out keyboard, several keys at once |
| `e7brightness`, `foregroundbrightness`, `nativelight` | fixed screen brightness while the app is in front (Qt, plain, and DLL versions) |
| `e7vibra` | vibration |
| `gamevolume` | volume keys |
| `gamestartup` | start-up helper for the games |
| `e7diag` | log of memory, stack and crashes, for problems that only show on the phone |
| `smoothview` | antialiased, GPU-drawn Qt Quick views; also a test driver for the Simulator |
| `homewidget` | home-screen widgets from a QML item |

Pairing a DualShock 3 with the phone needs one step on a PC with a USB cable: `tools/ds3pair.py` from
[bthid-s60](https://github.com/Dante-Leoncini/bthid-s60). Get it with `make fetch APP=e7pad`; it lands in `third_party/bthid-s60`.
