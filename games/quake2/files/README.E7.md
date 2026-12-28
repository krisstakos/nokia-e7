# Quake II for the Nokia E7

id's GPL Quake II 3.21 source with the software renderer, running natively on
Symbian^3 / Anna / Belle. Single player only.

## Build (from the nokia-e7 workspace)

    make q2          # -> out/quake2.sis   (needs the nokia-qt image)

`Makefile.symbian` builds `libquake2.a`; the game and the renderer are each
linked into one object with only their entry point exported, so their private
copies of q_shared.c etc. don't clash with the engine's.

## Game data (not included)

Copy `baseq2/pak0.pak` to `E:\quake2\baseq2\` (also searched: `F:`, `C:\data\quake2`).
The free demo's pak0.pak works. config.cfg and saves are written next to it.

## Controls

Keyboard: W/A/S/D move, arrows look, Ctrl fire, Space jump, C crouch, Shift run,
Q/E weapon, F or Tab inventory, Backspace menu. Rebind in Options > Customize
Controls (Enter on a row, then the key; Backspace backs out of menus, so a
binding is replaced rather than cleared). Options > Key Guide (or `H`) lists the
current bindings.

Touch: left side = floating move stick, right side = look drag, buttons for
FIRE/JUMP/DUCK/PREV/NEXT/USE/INV/MENU. Menus take taps. Options > touch controls
(off/auto/always) and touch look speed.

A key or touch button pressed and released between two frames is not lost: its
release is held back until the frame after the press was sent (in_e7.c,
IN_Commands), so quick taps on FIRE / JUMP / DUCK and quick key presses count.

Layout: Options > touch layout / tilt > move / resize touch buttons. The game
pauses; drag a button to move it, tap it to select, then use the toolbar for
size -/+, opacity -/+, reset and done. Saved in config.cfg (e7_layout, e7_opacity).

Tilt: Options > Tilt Controls (off / steer / steer + pitch, speed, direction,
calibrate).

## HDMI (TV out)

Plug in an HDMI cable (micro HDMI port): the phone mirrors
the game to the TV at 720p (an exact 2x of 640x360) and sends the sound there
too. The game sees the cable (accessory monitor) and, by default, draws only the
MENU button on the picture; the stick, look area and buttons still work where
they are, so the phone becomes the controller. The screen is kept from timing
out while the cable is in. Options > touch layout / tilt > HDMI buttons: only
MENU / all (cvar e7_tvhide; e7_hdmi shows the cable state).

## Layout

    e7/   platform layer: sys, video (ref_soft output), sound ring, input, loopback net
    qt/   Qt frontend: GLES2 blit, overlay, QAudioOutput, accelerometer
    client/menu.c, qmenu.c   touch hit-testing, Key Guide, Tilt menu
