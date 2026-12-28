# Quake III Arena for the Nokia E7

id's GPL Quake III Arena 1.32 source with a GLES2 renderer, running natively on
Symbian^3 / Anna / Belle. Single player against bots (the server runs in-process;
loopback net) and Wi-Fi multiplayer over UDP (two phones, the frontend's Qt
socket carries all game traffic). The GL1 renderer is translated to GLES2 by a shim (`code/e7/qgl_e7.c`)
that compiles Q3's immediate-mode + vertex-array drawing into one draw call per
batch, so the GPU does the rasterising.

## Build (from the nokia-e7 workspace)

    make q3          # -> out/Quake-III-Arena.sis   (needs the nokia-qt image)

`Makefile.symbian` builds `libquake3.a`. game (qagame), cgame and q3_ui are
compiled natively instead of as QVMs: each is linked into one relocatable object
whose symbols are made local except its entry points, renamed `<module>_dllEntry`
/ `<module>_vmMain`; `Sys_LoadDll` hands them to the engine from a static table.

## Game data (not included)

`data/baseq3/` holds the full retail set: `pak0-5.pk3` (the game), `pak6-8a.pk3`
(id's 1.3x patch paks + a community fix pak; their `vm/*.vmp` bytecode is unused,
the modules run natively) and `q3wpak0-4.pk3` (the Threewave CTF map pack). Copy
all of it to `E:\quake3\baseq3\` on the phone (also searched: `F:\quake3`,
`E:\data\quake3`, `C:\data\quake3`). The free demo's single pak0.pk3 works too,
but only with its own maps. Do not ship a pre-made q3config.cfg: without one the
frontend writes phone defaults on first start (com_hunkMegs 40, r_picmip 1,
r_texturebits 16, s_khz 22, ...); afterwards they are yours via Quake's own menus
and console.

## Multiplayer (Wi-Fi)

Two phones on the same Wi-Fi network (or any routable one):

- Host: Start Match, pick a map and start (no bots needed). The server runs in
  process and listens on UDP 27960 (`net_port` cvar; if taken it tries the next
  ten ports).
- Join: console `connect <ip>` (e.g. `connect 192.168.1.50`), or the server
  browser's LAN tab. Find the host's address with the `showip` console command
  on either phone. Host names work too, but the game waits for the lookup
  (up to 3 s; a failed one is retried after 10 s).
- The LAN tab uses UDP broadcast, which many access points drop; direct IP
  connect always works.
- A phone's server never shows up on the internet tab: Quake only reports
  dedicated servers to a master. That tab lists public servers from
  master.ioquake3.org (id's master is gone).
- Keep the host in the foreground: the game pauses in the background, the
  server with it, and the other phone times out.

The socket is opened at startup (id's design: one socket for all traffic); if
the bind fails the game still runs single player. Bind errors go to `net.txt`
next to q3config.cfg.

## Controls

Keyboard: W/A/S/D move, arrows turn/look, R/F look up/down, Ctrl fire, Space jump,
C crouch, Shift walk, Q/E weapon, Z zoom (sniper), Tab scores, U use, ` console,
Backspace or Esc game menu. Rebind in the GEAR menu > Key bindings (two slots per
action).

Touch: left side = floating move stick, right side = look drag, buttons for
FIRE/JUMP/CROUCH/WPN/ZOOM/TAB/ESC plus the GEAR options button. In Quake's menus
and at the console a tap moves the cursor and clicks it. GEAR menu > Touch
controls (off/auto/always), opacity, size, Move touch buttons (layout editor).

## GEAR menu

Resume / Quake III menu / touch controls + opacity + size + layout / On TV
(hide or show the buttons while an HDMI cable is in) / Key bindings / Show
keyboard controls / Touch look speed + invert / Texture detail (r_picmip, needs a
restart) / Lighting: vertex (fast) vs lightmaps (needs a restart) / Dynamic lights
/ Colours 16- or 32-bit (needs a restart) / Vibration + strength / Sound / Show FPS
(+ GL stats) / Quit game.

## HDMI (TV out)

Plug in an HDMI cable: the phone mirrors the game to the TV and sends the sound
there too. The frontend sees the cable (accessory monitor) and, by default, hides
the touch buttons on the picture; the stick, look area and buttons still work
where they are, so the phone becomes the controller. GEAR menu > On TV: hide or
show them.

## Layout

    code/e7/   platform layer: sys (Sys_*, Sys_LoadDll table), GL1->GLES2 shim,
               glimp, sound ring, net (loopback + UDP bridge to the Qt socket),
               q3_ui syscall bridge
    qt/        Qt frontend: c2c-style GameWidget (overlay, menu, settings), audio
