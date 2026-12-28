# Bluetooth gamepad support for the Nokia E7 games

Status: plan, nothing implemented. Written 2026-11-11.

Goal: play sm64 (then Quake II and SpaghettiKart) with a Bluetooth gamepad on
a stock, self-signed E7, with a real analog stick where the pad has one.

Target pad: iPega PG-9129 "Demon Z". Its Bluetooth modes and what it presents
itself as are **unconfirmed** (see Phase 0).

## What we know

- Symbian^3 / Anna / Belle ship the Bluetooth HID profile for keyboards and
  mice only. Gamepad input (axes, sticks) is not passed to apps.
- The E7 has Bluetooth 3.0, **no Low Energy**. A pad mode that only
  advertises over Low Energy can never be seen by the phone. That ends the
  project for that mode, whatever we write.
- The PG-9129 is listed as Bluetooth 4.0 with several pairing modes (the
  Czech/Slovak manuals mention A+HOME "Android/iOS V3 direct play" and X+HOME
  "standard Android"). Nothing found confirms a standard HID gamepad mode.
- The Symbian SDK has `bluetooth`, `btdevice`, `btmanclient`, `btsdp` and
  `bt_sock.h` (RSocket, L2CAP, SDP). The Generic HID plugin headers are not in
  the public SDK.

## Two designs, one chosen

**A. Driver inside our apps (chosen).** Our code does the HID host work: it
talks L2CAP to the pad, reads its report descriptor, decodes input reports.
Works on a stock phone, cannot break system Bluetooth, supports analog.

**B. System-wide plugin for Symbian's Bluetooth HID service (rejected).**
Plugin headers are missing from the SDK, it needs system-level permissions
(only possible on the custom firmware), a bug breaks Bluetooth for the whole
phone, and apps would mostly receive key presses anyway (analog lost).

## The one big unknown for A

HID uses two fixed L2CAP channels (PSM 0x11 control, 0x13 interrupt). If the
phone's own Bluetooth HID service already listens on them, our app can't bind
them. Planned workaround: bond the pad at the Bluetooth level only, then have
the app **connect out** to the pad. That needs the pad to accept a connection
started by the phone; many pads only connect on their own when powered on.
Phase 1 tells us which way it goes before we build the full driver.

## Phase 0: no code, on the phone (decides everything)

Pair the PG-9129 in each mode (A+HOME, X+HOME, other Home combos) from the
phone's Bluetooth settings and record, per mode:

1. Is it visible and does it pair? No in a mode -> that mode is Low Energy
   only, drop it.
2. Once paired, open a text field or Messaging and press buttons and the
   D-pad. Letters or arrows appear -> it already works as a keyboard in sm64
   through the existing key bindings (digital only). Add any missing keys to
   `scancodeFor` in `qt/main.cpp`. Possibly done here.
3. Paired but nothing typed -> it is a real gamepad (or iCade-style). Go on.

Outcome table:

| Result | Next |
|---|---|
| Never visible in any mode | Stop. Pad is Low Energy only. |
| Works as a keyboard | Stop, or just extend the key table. |
| iCade style (letter on press, other letter on release) | Small translation layer in the frontend, no driver. |
| Real HID gamepad | Phases 1 to 5. |

## Phase 1: connection spike (one throwaway app, on the phone)

Smallest app that proves we can talk to the pad:

- Bond via the standard Bluetooth device picker (`btextnotifiers`).
- Open L2CAP to the pad on PSM 0x11 and 0x13 (`RSocket`, `bt_sock.h`);
  see if the connect succeeds or the PSM is already taken.
- Also try the reverse: listen on 0x11/0x13 and have the pad connect.
- Log SDP query results (HID descriptor, vendor/product IDs) to a file in the
  app's private folder.
- Dump raw input reports as hex on screen and to a file while pressing every
  control.

Exit criteria: we see raw reports in at least one connection direction. If
both fail, stop and report; do not build the rest.

## Phase 2: shared library `common/btpad`

Built only after Phase 1 succeeds. C++ with a small C ABI, so the game
frontends (Qt/C++) and engines (C) can both use it.

- **Connection manager:** pick device (remember it), connect, reconnect on
  power-up, handle sleep/disconnect, clear error states. Runs on the Qt
  event loop through the active scheduler, no polling in the frame loop.
- **HID report descriptor parser:** generic. Pulls out axes (X/Y/Z/Rz,
  hat switch) and buttons with their report offsets, sizes, ranges, so it
  isn't a per-pad table. Handles a report ID byte.
- **Normaliser:** axis -> -1..1 with dead zone and centre calibration; hat ->
  D-pad; buttons -> bitmask.
- **Device quirks table:** keyed by vendor/product ID for pads whose
  descriptor lies (the PG-9129 may need an entry). DualShock 4 / Switch Pro /
  Wiimote would be separate modules later, not part of the first version.
- **Debug view:** raw report hex + parsed axes/buttons, for field debugging
  on the phone.

## Phase 3: sm64 integration

- New ABI in `e7_host.h`: `e7_pad_state(float lx, float ly, float rx,
  float ry, uint32_t buttons, uint8_t dpad)` called by the frontend each
  frame the state changes.
- `e7_touch.c` / a new `e7_pad.c` controller backend: left stick -> N64 stick
  (with the existing `STICK_MAX` scaling, no deadzone double-up), right stick
  -> camera (`mouse_x`/`mouse_y` like the touch drag, using the camera
  sensitivity options), D-pad -> stick as digital fallback, buttons -> N64
  buttons.
- Options > Controls: "Gamepad" section with button mapping (rebind like the
  keys), dead zone, invert Y, "Gamepad connected" status line, pick device.
- Auto-hide touch buttons while the pad has been used, same as the keyboard
  (Touch Controls = Auto), and bring them back on touch.

## Phase 4: other games

Wire `btpad` into Quake II (look + move + fire/jump) and SpaghettiKart
(steer, accelerate, brake, item). The library is shared; only the mapping
layer differs.

## Phase 5: polish

- Rumble is out of scope (needs output reports and a per-pad format).
- Battery/pairing UX messages, reconnect robustness, README docs.

## Risks and fallbacks

- **Low Energy only:** cannot be fixed in software. Report and stop.
- **PSM already owned by the system HID service:** try connect-out; if the
  pad refuses, last resort is a custom firmware change (not stock-friendly)
  or give up analog and use the keyboard route.
- **Emulator can't test Bluetooth:** all validation is on the phone. Expect
  several rounds, driven by the Phase 1 debug dump. Keep a simulated pad
  (a fake `e7_pad_state` source) so the game-side mapping can be tested in
  the emulator.
- **Descriptor quirks:** cheap pads often get descriptors wrong. The quirks
  table plus the debug view are how we handle that per pad.
- **Self-signed limits:** Bluetooth sockets need no special capabilities that
  a self-signed app can't hold (to be confirmed in Phase 1; `LocalServices`
  and `NetworkServices` are the likely ones).

## Open questions (need the phone)

1. Which PG-9129 mode(s) pair on the E7 at all?
2. Does any mode type as a keyboard?
3. Do the two HID PSMs accept our app, and which direction connects?
4. What does the PG-9129 report descriptor look like?

## Decision after Phase 0

Pick one: stop, extend key table, iCade layer, or proceed to Phase 1.
