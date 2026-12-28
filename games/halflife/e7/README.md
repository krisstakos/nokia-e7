# Half-Life on the Nokia E7

Half-Life 1 for Symbian^3 / Anna / Belle. `games/halflife` holds Valve's HL1
SDK only. The port is made of three parts:

* the engine, Xash3D FWGS (`sources/xash3d-fwgs`);
* the game and client code, hlsdk-portable (`sources/hlsdk-portable`, with the
  freevgui submodule);
* the E7 glue in this folder: `platform/` (engine side) and `qt/main.cpp`
  (the Qt 4.7 frontend).

All of it is linked statically into one exe. Xash's `XASH_STATIC_LIBS` scheme
does this: every "library" (filesystem_stdio, ref_soft, server, client, menu)
becomes one relocatable object, and only its export table stays global.
`engine/platform/misc/lib_static.c` then finds the exports by name.

## Build

```
make cxx-image          # once: the nokia-cxx toolchain image
make halflife           # engine + game -> build/halflife-e7, then out/halflife.sis
```

`make halflife-lib` only builds `build/halflife-e7/libhalflife.a` and
`extras.pk3`. To rebuild from scratch, delete `build/halflife-e7`: the
Makefile tracks no header dependencies.

The package installs `halflife.exe` and `extras.pk3`. `extras.pk3` holds
Xash's own touch button images, fonts and menu art from
`3rdparty/extras/xash-extras`. The package contains no Valve data.

## Game data (your own copy)

Copy the `valve` folder of your Half-Life install (Steam:
`Half-Life/valve`) to `E:\halflife\valve` on mass memory. `F:\halflife` and
`C:\data\halflife` also work. The game is found by `valve\liblist.gam` or
`valve\gameinfo.txt`. On start the app copies `extras.pk3` into `valve\`.
Configs, saves and screenshots go to the same folder. Fatal errors are
appended to `E:\halflife\fatal.txt`.

## Controls

* **Touch.** This is Xash's own touch layer, drawn by the engine: the left
  half moves, the right half looks, and there are buttons for fire, jump,
  duck, use, reload and weapons. You can edit it in Options > Touch.
  Multitouch works; in the emulator a single mouse pointer stands in for it.
* **Bigger menu.** The `ui_zoom` cvar (default 1.35 on the E7, archived in
  config.cfg) zooms the menu for the touch screen. `ui_zoom 1` gives the stock
  size back.
* **Keyboard.** Keys go to the engine as normal PC keys, so Options >
  Controls can bind them. Esc, Menu or the left soft key opens the menu.
* **Vibration.** On damage, the client's mobility API calls
  `Platform_Vibrate`, which reaches `common/e7vibra`.
* **HDMI.** Symbian mirrors the screen to the TV. While the cable is in, the
  frontend keeps the screen awake.

## Status

* Runs on the phone with real data. With the GPU renderer: 45-51 fps in calm areas, 18-30 fps in busy
  ones (December 2026). Without Valve data it stops at "couldn't load gfx.wad", as expected.
* Renderer (qt/main.cpp `chooseRenderer`): ref_soft by default, at 480x270
  (resolution.txt overrides), stretched; 11-25 fps in c0a0 on the phone.
  ref_gles3compat with "gl" in `E:\halflife\renderer.txt`: on the phone
  it ran the menu at 30 fps, but c0a0 failed 698 texture uploads with
  GL_OUT_OF_MEMORY and ran at ~1 fps. Making it fit needs 16-bit textures,
  smaller lightmap pages and/or downscaled textures. The 25th-anniversary HD
  menu background (~25 MB) is skipped on Symbian (mainui BackgroundBitmap.cpp).
* Speed log: `E:\data\GameStartup\HalfLife.txt`, one line per 5 s.
* Loading a map needs 256-512 KB of stack (qemu, c0a0) but Symbian caps the
  main thread at 80 KB: the frontend runs every engine call on a 2 MB heap
  block (`e7_on_stack` in qt/main.cpp switches sp), still on the GUI thread.
* Keys go through `common/e7input` (the E7 reports Fn-layer symbols in
  `QKeyEvent::key()`).
* Renderer: ref_soft, 640x360 RGB565, uploaded each frame through GLES2. A
  GLES2 ref_gl (gl-wes-v2 or nanogl) is the next step for speed.
* Music: mp3 through the built-in libmpg123. Opus and voice chat are stubbed.

## Profiling (estimated E7 speed)

Same method as the other ports (PaperBoat/SpaghettiKart `e7/prof`): the engine
and game are built with the phone's flags (`Makefile.symbian E7PROF=1`, ARMv6 +
VFP, `__SYMBIAN32__`) as a static Linux binary around `prof/prof_host.c`, run
under `qemu-arm -cpu arm1136` with the instruction/cache counting plugin, and
priced with the ARM11 @ 680 MHz cost model.

    docker run --rm -e HLPROF_TAG=play -v $PWD:/work nokia-skprof \
        sh /work/games/halflife/e7/prof/run.sh 120          # maps: c1a0 c1a1 c1a2 c2a5 c3a2
    python3 games/halflife/e7/prof/analyze.py build/hlprof/run-play
    python3 sources/PaperBoat/e7/prof/hot.py    build/hlprof/run-play

It reads your data from `game-data/valve` through a scratch folder in
`build/hlprof` (nothing is written to the data). Results 2026-11-12, ref_soft
640x360, CPU ms per frame (low..high model):

| map  | server | world | 2D (HUD+touch) | present | total | fps |
|------|--------|-------|----------------|---------|-------|-----|
| menu | -      | -     | 34..53         | 2..4    | 36..57 | 17..28 |
| c1a0 | 2..4   | 23..37 | 10..16        | 2..4    | 40..65 | 15..25 |
| c1a1 | 3..5   | 16..24 | 10..15        | 2..4    | 32..51 | 20..32 |
| c1a2 | 8..14  | 25..40 | 10..16        | 2..4    | 48..79 | 13..21 |
| c2a5 | 3..5   | 22..35 | 10..16        | 2..4    | 40..64 | 16..25 |
| c3a2 | 2..3   | 18..28 | 10..15        | 2..4    | 33..54 | 19..30 |

Hotspots (level frames): D_DrawSpans16 25%, R_BlitScreen 15% (64K-entry
palette LUT, misses the 16 KB D-cache), R_DrawStretchPic 13% (HUD + touch
overlay, per-pixel state branches), D_DrawZSpans 7%, memcpy 6%. Sound mixing
is ~0.3%.

After moving the colour conversion to the GPU (ref_soft "raw" blit: it draws
into the platform buffer, the frontend shader converts via a 256x256 lookup
texture) and specialising R_DrawStretchPic per draw mode:

| map  | 2D (HUD+touch) | total | fps |
|------|----------------|-------|-----|
| menu | 17..28         | 20..32 | 32..51 |
| c1a0 | 4..6           | 33..55 | 18..30 |
| c1a1 | 3..5           | 25..41 | 25..40 |
| c1a2 | 4..6           | 41..69 | 15..24 |
| c2a5 | 4..5           | 33..54 | 19..30 |
| c3a2 | 3..5           | 27..43 | 23..37 |

The 3D world (ref_soft spans) is now ~64% of the CPU.

## Patches outside this folder

* xash3d-fwgs:
  * `build.h` and `buildenums.h` (in `3rdparty/library_suffix`) detect
    `__SYMBIAN32__` as `XASH_SYMBIAN`, a mobile platform.
  * `common/backends.h` and `defaults.h` add the E7 video, sound, input and
    message-box backends, and set the touch defaults.
  * `engine/platform/platform.h` adds the Symbian guards.
  * `engine/common/host.c`: on Symbian, `Host_Main` returns after init and
    `Host_E7Frame()` runs one frame. The Qt timer drives it on the GUI thread.
  * `library_suffix.c` adds the "symbian" OS name.
  * The mainui SDK's `build.h` gets the same detection as the engine.
  * mainui `ui_zoom` (`BaseMenu.cpp/.h`, `controls/BaseItem.cpp`,
    `controls/Framework.cpp`) draws the 1024x768 layouts bigger. To keep
    them on screen it packs item positions vertically and crops the empty
    strip above the banners.
* hlsdk-portable:
  * `public/build.h` gets the same detection.
  * `freevgui/vgui.cpp` adds malloc/free wrappers, because elf2e32 rejects
    data pointers to imported functions.
