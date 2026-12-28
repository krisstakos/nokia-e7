# sm64 for the Nokia E7

[sm64ex](https://github.com/sm64pc/sm64ex) (the PC port of the
n64decomp/sm64 decompilation, nightly `d7ca2c0`) running natively on the
Nokia E7 / Symbian^3 / Anna / Belle.

**You need your own ROM.** The repo has no game assets. The build extracts
textures, models, sound and music from `sm64ex/baserom.us.z64`
(SHA1 `9bef1128717f958171a4afac3ed78ee2bb4e86ce`). The ROM and everything
extracted from it are git-ignored; don't distribute the resulting `.sis`.

## Build

```sh
make sm64-image     # once: nokia-qt + Python 3.11 for the asset tools
make sm64           # ROM -> assets -> libsm64.a -> out/sm64.sis
```

## Layout

```
sm64.pro                    Qt frontend project (links libsm64.a)
qt/main.cpp                 GLES2 widget, 30 Hz loop, touch/keys, QAudioOutput
sm64ex/                     upstream (git submodule) with our changes applied
  src/pc/e7/e7_host.h       C ABI between the frontend and the game
  src/pc/e7/e7_backends.c   window-manager + audio backends
  src/pc/e7/e7_touch.c      multitouch stick/buttons + their GL overlay
upstream.delta, files/      our changes to it; applied by `make fetch APP=sm64`
```

`make sm64-lib` runs the stock sm64ex Makefile with `TARGET_SYMBIAN=1`. That
cross-compiles with `arm-none-symbianelf-gcc` for ARMv6 + VFPv2 (softfp) against
Open C, and archives everything except `main()` into `libsm64.a`.

## Controls

Slide the keyboard out and hold the phone with two thumbs: left thumb on
W A S D, right thumb on J K L.

| N64      | E7 keyboard          | Touch                          |
|----------|----------------------|--------------------------------|
| Stick    | W A S D              | drag anywhere on the left side |
| A (jump) | L                    | blue circle                    |
| B        | J (or ,)             | green circle                   |
| Z        | K                    | grey circle by A               |
| Start    | Space (or Enter)     | red dot, top centre            |
| R        | R (or Ctrl)          | grey circle top right          |
| L        | Shift                | —                              |
| C        | arrow keys           | yellow arrows                  |
| Camera   | arrow keys           | drag on the right side         |

A quick tap on a key always counts as a press, even if you let go before the
next frame.

The game's button prompts show your keys instead of the N64 buttons when you
use the keyboard. That is when you pressed a key last, when Touch Controls is
Disabled, or when it's on Auto and the keyboard is slid out. For example, a
sign says "Press L" instead of "Press [A]", "[C]^" becomes "Up", and the pause
screen says "SET CAMERA ANGLE WITH R". Each prompt shows the first key bound
to that button. Touch the screen and the N64 buttons come back.

The free camera (sm64ex "BETTERCAMERA") is built in and on by default, so
dragging on the right half of the screen turns and tilts the view. You can
turn it off in Options > Camera.

Menus are drawn larger and respond to taps. While a menu or dialog is open,
the touch buttons are hidden:
- **Title screen:** a tap presses Start.
- **File select:** tap a file or button.
- **Dialogs:** a tap moves the text on. For Yes/No questions, tap the answer.
- **Pause screen:** tap Continue or Exit Course, or tap "R Options" at the
  top right.
- **Options menu:**
  - Tap a row to change it. The `<` `>` sides step backwards and forwards.
  - On a key binding, tap a column to select it. Tap it again, then press
    the new key.
  - Tap the title to go back, and the scrollbar to page.

Options > Controls > **Touch Controls**:
- **Auto** (default): the touch buttons are hidden while the keyboard is
  slid out, after a key press (a touch brings them back), and while an HDMI
  cable is in. Hidden buttons still work where they are.
- **Enabled**: always shown.
- **Disabled**: never shown, and touches are ignored (keyboard only).

The pause screen has two big buttons on the left: **OPTIONS** and
**TOUCH LAYOUT**. Touch Layout (also in Options) opens a layout editor:
- Drag a button to move it, then tap **SIZE -/+** to resize it (50-200%).
- **HIDE** removes the selected button from play (in the editor it stays as
  a faint outline; select it and tap **SHOW** to bring it back). Start
  can't be hidden: it's the way back to this editor.
- **OPACITY -/+** fades or strengthens all the buttons (20-200%).
- **SWAP STICK** puts the stick on the right and the look area on the
  left; the buttons stay where they are and still win where they are.
- **SWAP BUTTONS** mirrors the buttons to the other side, independently.
- **RESET** restores positions, sizes, hidden buttons and opacity (not the
  side swaps). **DONE** saves to `sm64config.txt` (`touch_btn_*`,
  `touch_opacity`, `touch_swap_sides`, `touch_buttons_left`).

## HDMI (TV out)

Plug in a micro HDMI cable and the phone mirrors the game to the TV at 720p
(exactly 2x 640x360), with the sound there too. The game sees the cable and
hides the touch buttons so the TV picture is clean; the phone becomes the
controller (or slide out the keyboard). The screen is kept from timing out
while the cable is in.

**Options > Key Guide** lists what each key does, using your current bindings.

Every key can be rebound in **Options > Controls**:
- The rows are named after actions ("Jump - A").
- Tap a key slot to select it. Tap it again, then press the new key.
- Z clears a slot.

The touch camera drag follows Options > Camera > X/Y Sensitivity.

A new file is saved as soon as play starts, and unsaved progress is written
when the app closes. So a file you've started is never "NEW" again. Saves and `sm64config.txt` go
to the app's private folder.
