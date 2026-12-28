# Bluetooth pads on the E7: strategy

Goal: a layer for Bluetooth pads, with real analog joysticks for the games
that benefit from them. System-wide support is preferred; a per-game
library is fine where system-wide is not possible. A rooted phone is fine.

Related: `games/sm64/BLUETOOTH_GAMEPAD_PLAN.md` (the original plan),
<https://github.com/Dante-Leoncini/bthid-s60> (MIT, the existing driver).

## The one constraint

Symbian has no system joystick API. A system-wide service can turn pad
buttons into key presses for every app with no code changes, but key
presses cannot carry analog stick positions. So a game that wants analog
input always has to call something. The aim is for that something to be one
small API (`e7pad`) that stays the same whatever handles Bluetooth underneath.

## Recommended setup

1. **System-wide service: start from bthid-s60.** Its background service
   already does what we would otherwise build: starts at boot, stays
   listening, reconnects, handles up to 4 pads, has a manager app, and
   remembers devices.
   - Keyboard mode: pad buttons become key presses for every app and the
     phone UI (`RWsSession::SimulateRawEvent`). Digital only: the left stick
     becomes 4 arrow keys, the triggers become plain buttons.
   - `RBtHidManager::PadState(pad, state)`: full analog state for apps that
     ask for it. Sticks from 0 to 255, buttons, how hard each button is
     pressed, and rumble.
   - Needs `SwEvent` and `WriteDeviceData`, so on Symbian^3 it needs the
     ROMPatcher+ install-server patch. Delight / a rooted phone handles that.

2. **Add our generic HID parser to their service.** Non-Sony pads are their
   weakest point: anything that is not a DS3 or a Wiimote is decoded as a
   DS4, so generic Android pads come out wrong. Use `e7pad_hid.cpp`'s
   descriptor parser and quirk table for those pads, and map them onto their
   PlayStation-style button layout using the standard Android order
   (A, B, X, Y, L1, R1, ...). This could go back to them as a contribution.

3. **`e7pad` becomes the game-side API.** At startup it checks whether their
   service is installed, loading `bthidhost.dll` dynamically (`RLibrary`, no
   hard dependency).
   - Service installed: `e7pad_poll` / `e7pad_rumble` go through the service.
   - Not installed: `e7pad` uses its own built-in Bluetooth code, as now.
   - Games keep calling the same `e7pad_*` functions. padtest works in both
     modes.

4. **Root as the fallback for the open question.** If the E7's own HID
   service blocks the two HID channels (PSM 0x11/0x13, `KErrInUse`), root
   lets us stop or patch that service.

Result:

| Game | What it gets |
|---|---|
| Any game, unchanged | Pad input as keys (digital) through the service's keyboard mode |
| Games that want analog (sm64, ...) | One `e7pad_poll` call per frame: sticks, triggers, rumble |
| Any `e7pad` game, service not installed | Still works on its own through the built-in transport |

Do not run both Bluetooth hosts for the same pad: a pad holds one
connection, so with the service running `e7pad` must use it as its backend,
not connect on its own.

## Next step before building

Install `bthid_0.12.sisx` on the E7 and try a pad. If it connects, the
biggest open question (can a third-party HID host use those channels on the
E7?) is answered and the plan stands. If it does not, find out why before
writing more code. Step 3 does not depend on this test and can start
anytime.

## Our e7pad vs bthid-s60

| | e7pad (ours) | bthid-s60 (theirs) |
|---|---|---|
| Unknown / generic pads | **Better.** Reads each pad's own report layout (HID descriptor over SDP), plus a quirk table | Assumes anything that is not a DS3 is a DS4. Generic pads very likely decode wrong |
| Sony pads | Generic parsing, plus their wake-up and output messages. **Not tested on real pads** | **Better.** Fixed layouts that are tested, plus battery level |
| Installing | **Better.** Self-signed, `LocalServices` only | System permissions; ROMPatcher+ on Symbian^3 |
| Field testing | None yet | 12 releases with real users |
| Reconnecting | Simple: retry every 3 s, backing off to 20 s, one pad, listens only on request | **Better.** Timing per pad type, one call at a time so the radio stays free, always listening |
| Several pads / apps | One pad, one app, connection held inside the game | Up to 4 pads, one service shared by all apps |
| What breaks on failure | Only the game | A crashed service affects every app using it |
| Size | About 1.7k lines | About 8k lines, Wiimote included |
| Diagnosing problems | **Better.** padtest shows every field live | Log file only |

**Which is more robust?** It depends on the pad:

- **Sony pads, today:** theirs. It has been tested on real phones.
- **Any other pad:** ours.
- **Getting it onto the E7:** ours, no patched firmware and no extra permissions.

## What e7pad has now (uncommitted at the time of writing)

Taken from bthid-s60's experience, built, not yet tested with a real pad:

- DS3 start command (`53 F4 42 03 00 00`) sent to every pad on connect.
- DS4 wake-up (GET_REPORT feature 0x02) 1 s later, unless the pad already
  sends DS3-sized reports. DS4 full reports (0x11) are decoded through the
  0x01 layout.
- Outgoing connections ask for authentication and encryption (a DS4 that
  reconnects without encryption drops with -6305).
- Incoming connections give up after 5 s if the data channel never follows
  the control channel.
- Rumble and player light for DS3/DS4: `e7pad_can_rumble`, `e7pad_rumble`,
  `e7pad_set_player`. Other pads ignore it; use `e7vibra` for those.
  padtest: LT/RT drive the motors, pad buttons 1-4 pick the light.

Pad support as it stands:

- **Generic HID pads** (iPega, 8BitDo D-input, most Android pads): most
  likely to work. Unusual layouts need a quirk entry; padtest shows the fields.
- **DualShock 4:** should work (Z/Rz right stick, Rx/Ry triggers fit the
  default mapping). Wake-up, 0x11 decoding and encryption come from
  bthid-s60, not from our testing.
- **DualShock 3:** partly. Pairing needs the E7's address written to the pad
  over USB (bthid-s60's `tools/ds3pair.py`), then Listen + PS. Listening may
  be blocked by the system HID service. Once connected, the D-pad probably
  arrives as buttons 5-8 and L2/R2 have no analog values: a quirk can fix that.
- **Not supported:** Wiimote, Xbox (BLE, which the E7 does not have),
  Switch Pro.

Known weak spots of e7pad on its own:

1. No hardware testing yet.
2. Basic reconnect: the 20 s backoff can miss a DS4's short window after
   pressing PS (bthid-s60 retries every 4 s for that reason). Listening only
   happens when asked.
3. The system HID service may own PSM 0x11/0x13, which would block
   incoming pads (DS3 entirely).
